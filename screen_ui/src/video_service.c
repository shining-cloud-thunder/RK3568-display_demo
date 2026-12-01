/**
 * @file video_service.c
 * @brief 视频服务实现：目录扫描、元信息探测、缩略图抽帧、gst-launch 进程管理
 */

#include "../include/video_service.h"
#include "../include/music_service.h"   /* 复用 PulseAudio sink / Playback Path 配置 */
#include "lv_drivers/display/fbdev.h"   /* fbdevsink 需要按当前 framebuffer 尺寸缩放 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define THUMB_W 216
#define THUMB_H 122
/* 抽帧临时目录：multifilesink 会连续写很多帧，取到首帧后立刻清掉 */
#define THUMB_TMP_DIR VIDEO_THUMB_DIR "/tmp"

/* ------------------------------ 内部状态 ------------------------------ */

typedef struct {
    char name[VIDEO_NAME_MAX];
} name_ent_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static video_item_t s_items[VIDEO_MAX_ITEMS];
static int s_count = 0;
static int s_list_version = 0;
static int s_meta_version = 0;
static bool s_scanning = false;
static bool s_inited = false;
static unsigned s_generation = 0;

static pthread_t s_worker;
static bool s_worker_valid = false;     /* 扫描线程是否还在跑 */
static bool s_worker_started = false;   /* 是否有线程等待 join，避免反复扫描泄漏线程资源 */
static volatile int s_cancel = 0;

/* gst-inspect 能力探测结果：-1 未探测，0 不支持，1 支持 */
static int s_restore_crtc = -1;
static int s_force_modeset = -1;
static int s_pngenc_ok = -1;
static int s_fbdevsink_ok = -1;

/*
 * 播放后端尝试顺序：
 *   fbdevsink 最安全；没有它就依次尝试"不切模式"的 kmssink，
 *   最后才允许 kmssink 切模式（切模式会把 fbdev 重建，退出后需要重新 mmap）。
 */
#define ATTEMPT_FBDEV          0
#define ATTEMPT_KMS_NOMODE     1
#define ATTEMPT_KMS_NOMODE_CV  2

/* 播放进程 */
static pid_t s_child = -1;
static bool s_playing = false;
static int s_attempt = ATTEMPT_FBDEV;
static bool s_stop_requested = false;
static int s_stop_stage = 0;
static uint32_t s_stop_ms = 0;
static char s_current_uri[VIDEO_PATH_MAX * 3 + 32];
static char s_error[160];

/* 播放进度：按开始播放后的单调时钟估算，用于底部进度条 */
static uint32_t s_play_start_ms;
static int s_play_duration_sec;

/* 扫描/抽帧命令比较长，放在静态区，只有 worker 线程使用 */
static char s_cmd[VIDEO_PATH_MAX * 8 + 256];
static char s_qsrc[VIDEO_PATH_MAX * 4 + 8];
static char s_qdst[VIDEO_PATH_MAX * 4 + 8];

/* ------------------------------ 小工具 ------------------------------ */

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void set_error(const char *msg)
{
    pthread_mutex_lock(&s_lock);
    snprintf(s_error, sizeof(s_error), "%s", (msg != NULL) ? msg : "");
    pthread_mutex_unlock(&s_lock);
}

/* 单引号包裹，内部单引号转义成 '\'' */
static void shell_quote(const char *src, char *dst, size_t size)
{
    size_t o = 0;

    if(size < 4) {
        if(size > 0) {
            dst[0] = '\0';
        }
        return;
    }

    dst[o++] = '\'';
    for(const char *p = src; *p != '\0' && o + 6 < size; p++) {
        if(*p == '\'') {
            memcpy(dst + o, "'\\''", 4);
            o += 4;
        }
        else {
            dst[o++] = *p;
        }
    }
    dst[o++] = '\'';
    dst[o] = '\0';
}

/*
 * 执行 shell 命令，带超时与取消检查。
 * 返回退出码；超时/取消/异常都返回 -1。
 */
static int run_cmd(const char *cmd, int timeout_sec)
{
    pid_t pid = fork();
    if(pid < 0) {
        return -1;
    }

    if(pid == 0) {
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    int status = 0;
    int slices = timeout_sec * 10;

    for(int i = 0; i < slices; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if(r == pid) {
            return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        if(s_cancel) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
        usleep(100000);
    }

    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return -1;
}

static bool video_is_supported(const char *name)
{
    static const char *exts[] = {
        "mp4", "m4v", "mkv", "avi", "mov", "flv", "webm", "ts", "mpg", "mpeg", "3gp", "wmv"
    };

    const char *dot = strrchr(name, '.');
    if(dot == NULL || dot[1] == '\0') {
        return false;
    }

    for(size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        if(strcasecmp(dot + 1, exts[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* 把相对/绝对路径转成 file:// URI，空格等字符做百分号编码 */
static bool path_to_uri(const char *path, char *out, size_t size)
{
    char abs_path[VIDEO_PATH_MAX];

    if(path[0] == '/') {
        snprintf(abs_path, sizeof(abs_path), "%s", path);
    }
    else {
        char cwd[VIDEO_PATH_MAX];
        if(getcwd(cwd, sizeof(cwd)) == NULL) {
            return false;
        }
        snprintf(abs_path, sizeof(abs_path), "%s/%s", cwd, path);
    }

    static const char hex[] = "0123456789ABCDEF";
    const char *prefix = "file://";
    size_t o = strlen(prefix);

    if(o + 1 > size) {
        return false;
    }
    memcpy(out, prefix, o);

    for(const unsigned char *p = (const unsigned char *)abs_path; *p != '\0'; p++) {
        unsigned char c = *p;
        bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' ||
                     c == '.' || c == '~';

        if(plain) {
            if(o + 2 > size) {
                return false;
            }
            out[o++] = (char)c;
        }
        else {
            if(o + 4 > size) {
                return false;
            }
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 0x0F];
        }
    }

    if(o + 1 > size) {
        return false;
    }
    out[o] = '\0';
    return true;
}

/* ------------------------------ 能力探测 ------------------------------ */

static bool element_exists(const char *name)
{
    snprintf(s_cmd, sizeof(s_cmd), "gst-inspect-1.0 %s >/dev/null 2>&1", name);
    return run_cmd(s_cmd, 5) == 0;
}

/*
 * kmssink 的 restore-crtc 属性不是所有版本都有，先探测再决定是否拼进命令行，
 * 避免属性不存在导致整条管道直接启动失败。
 */
static bool kmssink_has_restore_crtc(void)
{
    if(s_restore_crtc >= 0) {
        return s_restore_crtc != 0;
    }

    s_restore_crtc = 0;

    FILE *fp = popen("gst-inspect-1.0 kmssink 2>/dev/null", "r");
    if(fp == NULL) {
        return false;
    }

    char line[256];
    while(fgets(line, sizeof(line), fp) != NULL) {
        if(strstr(line, "restore-crtc") != NULL) {
            s_restore_crtc = 1;
            break;
        }
    }
    pclose(fp);

    return s_restore_crtc != 0;
}

/*
 * force-modesetting=false 能沿用当前 CRTC 模式，避免 kmssink 切模式导致
 * fbdev 被内核重建（重建后 mmap 会失败）。同样先探测再拼参数。
 */
static bool kmssink_has_force_modeset(void)
{
    if(s_force_modeset >= 0) {
        return s_force_modeset != 0;
    }

    s_force_modeset = 0;

    FILE *fp = popen("gst-inspect-1.0 kmssink 2>/dev/null", "r");
    if(fp == NULL) {
        return false;
    }

    char line[256];
    while(fgets(line, sizeof(line), fp) != NULL) {
        if(strstr(line, "force-modesetting") != NULL) {
            s_force_modeset = 1;
            break;
        }
    }
    pclose(fp);

    return s_force_modeset != 0;
}

/* ------------------------------ 元信息 / 缩略图 ------------------------------ */

/*
 * mplayer -identify 只读文件头，-frames 0 不解码，
 * 一次就能拿到时长和分辨率，和音乐扫描用的是同一套路。
 */
static void probe_meta(const char *path, int *duration, int *width, int *height)
{
    *duration = 0;
    *width = 0;
    *height = 0;

    shell_quote(path, s_qsrc, sizeof(s_qsrc));
    snprintf(s_cmd, sizeof(s_cmd),
             "mplayer -identify -frames 0 -vo null -ao null -quiet %s 2>/dev/null",
             s_qsrc);

    FILE *fp = popen(s_cmd, "r");
    if(fp == NULL) {
        return;
    }

    char line[256];
    while(fgets(line, sizeof(line), fp) != NULL) {
        if(strncmp(line, "ID_LENGTH=", 10) == 0) {
            double value = atof(line + 10);
            if(value > 0) {
                *duration = (int)(value + 0.5);
            }
        }
        else if(strncmp(line, "ID_VIDEO_WIDTH=", 15) == 0) {
            *width = atoi(line + 15);
        }
        else if(strncmp(line, "ID_VIDEO_HEIGHT=", 16) == 0) {
            *height = atoi(line + 16);
        }
    }

    pclose(fp);
}

static void mark_thumb(int idx, unsigned gen, bool ready)
{
    pthread_mutex_lock(&s_lock);
    if(gen == s_generation && idx >= 0 && idx < s_count) {
        s_items[idx].thumb_ready = ready;
        s_meta_version++;
    }
    pthread_mutex_unlock(&s_lock);
}

/* 清空抽帧临时目录 */
static void thumb_tmp_clear(void)
{
    DIR *dir = opendir(THUMB_TMP_DIR);
    if(dir == NULL) {
        return;
    }

    struct dirent *ent;
    char path[VIDEO_PATH_MAX];
    while((ent = readdir(dir)) != NULL) {
        if(ent->d_name[0] == '.') {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", THUMB_TMP_DIR, ent->d_name);
        unlink(path);
    }
    closedir(dir);
}

/* 校验 PNG 头尾，避免把强杀时写了一半的文件拿去解码 */
static bool png_is_valid(const char *path)
{
    static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

    FILE *fp = fopen(path, "rb");
    if(fp == NULL) {
        return false;
    }

    unsigned char head[8];
    if(fread(head, 1, sizeof(head), fp) != sizeof(head) ||
       memcmp(head, sig, sizeof(sig)) != 0) {
        fclose(fp);
        return false;
    }

    unsigned char tail[12];
    if(fseek(fp, -12, SEEK_END) != 0 ||
       fread(tail, 1, sizeof(tail), fp) != sizeof(tail)) {
        fclose(fp);
        return false;
    }
    fclose(fp);

    return memcmp(tail + 4, "IEND", 4) == 0;
}

/* 从临时目录里挑出最早一张完整的帧，重命名成正式缩略图 */
static bool thumb_take_first(const char *dst)
{
    char path[VIDEO_PATH_MAX];

    for(int i = 0; i < 8; i++) {
        snprintf(path, sizeof(path), "%s/f_%05d.png", THUMB_TMP_DIR, i);
        if(png_is_valid(path) && rename(path, dst) == 0) {
            return true;
        }
    }
    return false;
}

/*
 * 只取首帧，不再整片解码（100MB 的长视频也不会拖住后台扫描）。
 * multifilesink 每帧写一个新文件，2 秒后强制结束，取最早一帧完整的 PNG；
 * 个别环境没有 multifilesink 时退回 filesink，再校验一次完整性。
 */
static void build_thumb(int idx, unsigned gen, const char *path)
{
    char thumb[VIDEO_PATH_MAX];

    pthread_mutex_lock(&s_lock);
    if(gen != s_generation || idx < 0 || idx >= s_count) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    snprintf(thumb, sizeof(thumb), "%s", s_items[idx].thumb);
    pthread_mutex_unlock(&s_lock);

    if(thumb[0] == '\0') {
        return;
    }

    struct stat vs;
    struct stat ts;
    if(stat(path, &vs) != 0) {
        return;
    }

    /* 缩略图比视频新，直接复用 */
    if(stat(thumb, &ts) == 0 && ts.st_mtime >= vs.st_mtime) {
        mark_thumb(idx, gen, true);
        return;
    }

    if(s_pngenc_ok != 1) {
        return;
    }

    shell_quote(path, s_qsrc, sizeof(s_qsrc));

    bool ok = false;

    thumb_tmp_clear();
    snprintf(s_cmd, sizeof(s_cmd),
             "gst-launch-1.0 -q filesrc location=%s ! decodebin ! videoconvert ! "
             "videoscale add-borders=true ! video/x-raw,width=%d,height=%d "
             "! pngenc ! multifilesink location=%s/f_%%05d.png >/dev/null 2>/dev/null",
             s_qsrc, THUMB_W, THUMB_H, THUMB_TMP_DIR);
    (void)run_cmd(s_cmd, 2);
    ok = thumb_take_first(thumb);
    thumb_tmp_clear();

    if(!ok && !s_cancel) {
        char tmp[VIDEO_PATH_MAX + 8];
        snprintf(tmp, sizeof(tmp), "%s.tmp", thumb);
        shell_quote(tmp, s_qdst, sizeof(s_qdst));

        snprintf(s_cmd, sizeof(s_cmd),
                 "gst-launch-1.0 -q filesrc location=%s ! decodebin ! videoconvert ! "
                 "videoscale add-borders=true ! video/x-raw,width=%d,height=%d "
                 "! pngenc ! filesink location=%s >/dev/null 2>/dev/null",
                 s_qsrc, THUMB_W, THUMB_H, s_qdst);
        (void)run_cmd(s_cmd, 2);

        if(!s_cancel && png_is_valid(tmp)) {
            ok = (rename(tmp, thumb) == 0);
        }
        unlink(tmp);
    }

    if(ok) {
        mark_thumb(idx, gen, true);
    }
}

/* ------------------------------ 扫描线程 ------------------------------ */

static int name_cmp(const void *a, const void *b)
{
    const name_ent_t *na = (const name_ent_t *)a;
    const name_ent_t *nb = (const name_ent_t *)b;
    return strcasecmp(na->name, nb->name);
}

static void *scan_worker(void *arg)
{
    unsigned gen = (unsigned)(uintptr_t)arg;

    /* 首次扫描时探测一次板子的能力，结果缓存 */
    if(s_pngenc_ok < 0) {
        s_pngenc_ok = element_exists("pngenc") ? 1 : 0;
    }
    if(s_restore_crtc < 0) {
        (void)kmssink_has_restore_crtc();
    }
    if(s_force_modeset < 0) {
        (void)kmssink_has_force_modeset();
    }
    if(s_fbdevsink_ok < 0) {
        s_fbdevsink_ok = element_exists("fbdevsink") ? 1 : 0;
    }

    name_ent_t *names = (name_ent_t *)calloc(VIDEO_MAX_ITEMS, sizeof(name_ent_t));
    int n = 0;

    if(names != NULL) {
        DIR *dir = opendir(VIDEO_DIR);
        if(dir != NULL) {
            struct dirent *ent;
            while((ent = readdir(dir)) != NULL && n < VIDEO_MAX_ITEMS) {
                if(s_cancel) {
                    break;
                }
                if(ent->d_name[0] == '.') {
                    continue;   /* 跳过隐藏文件和 .thumb 目录 */
                }
                if(!video_is_supported(ent->d_name)) {
                    continue;
                }

                char path[VIDEO_PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", VIDEO_DIR, ent->d_name);

                struct stat st;
                if(stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
                    continue;
                }

                snprintf(names[n].name, VIDEO_NAME_MAX, "%s", ent->d_name);
                n++;
            }
            closedir(dir);
        }
    }

    if(names != NULL && n > 1) {
        qsort(names, (size_t)n, sizeof(name_ent_t), name_cmp);
    }

    /* 先把文件名一次性发布，界面立刻有卡片 */
    pthread_mutex_lock(&s_lock);
    if(gen != s_generation || s_cancel) {
        pthread_mutex_unlock(&s_lock);
        free(names);
        return NULL;
    }

    memset(s_items, 0, sizeof(s_items));
    s_count = n;
    for(int i = 0; i < n; i++) {
        snprintf(s_items[i].path, VIDEO_PATH_MAX, "%s/%s", VIDEO_DIR, names[i].name);
        snprintf(s_items[i].name, VIDEO_NAME_MAX, "%s", names[i].name);
        snprintf(s_items[i].thumb, VIDEO_PATH_MAX, "%s/%s.png", VIDEO_THUMB_DIR, names[i].name);
    }
    s_list_version++;
    s_meta_version++;
    pthread_mutex_unlock(&s_lock);

    free(names);

    /* 再逐个补时长、分辨率和缩略图 */
    for(int i = 0; i < n; i++) {
        if(s_cancel || gen != s_generation) {
            break;
        }

        char path[VIDEO_PATH_MAX];
        pthread_mutex_lock(&s_lock);
        if(i >= s_count) {
            pthread_mutex_unlock(&s_lock);
            break;
        }
        snprintf(path, sizeof(path), "%s", s_items[i].path);
        pthread_mutex_unlock(&s_lock);

        int dur = 0;
        int w = 0;
        int h = 0;
        probe_meta(path, &dur, &w, &h);

        if(s_cancel || gen != s_generation) {
            break;
        }

        pthread_mutex_lock(&s_lock);
        if(gen == s_generation && i < s_count && strcmp(s_items[i].path, path) == 0) {
            s_items[i].duration_sec = dur;
            s_items[i].width = w;
            s_items[i].height = h;
            s_items[i].meta_ready = true;
            s_meta_version++;
        }
        pthread_mutex_unlock(&s_lock);

        if(s_cancel || gen != s_generation) {
            break;
        }

        build_thumb(i, gen, path);
    }

    pthread_mutex_lock(&s_lock);
    s_scanning = false;
    s_worker_valid = false;
    s_meta_version++;
    pthread_mutex_unlock(&s_lock);

    return NULL;
}

/* ------------------------------ 播放 ------------------------------ */

/*
 * fbdevsink：直接写 /dev/fb0，和 LVGL 共用同一块 framebuffer，
 * 不抢 DRM master、不切模式，所以播放结束不需要重新 mmap，也不会卡死画面。
 * 代价是 720p→1024x600 的缩放和格式转换走 CPU。
 */
static bool fbdevsink_available(void)
{
    if(s_fbdevsink_ok < 0) {
        s_fbdevsink_ok = element_exists("fbdevsink") ? 1 : 0;
    }
    return s_fbdevsink_ok != 0;
}

static pid_t spawn_player(const char *uri, int attempt)
{
    static char sink_arg[384];
    static char uri_arg[VIDEO_PATH_MAX * 3 + 32];

    if(attempt == ATTEMPT_FBDEV) {
        uint32_t fw = 1024;
        uint32_t fh = 600;
        fbdev_get_sizes(&fw, &fh);
        if(fw == 0 || fh == 0) {
            fw = 1024;
            fh = 600;
        }

        /*
         * 先缩放到 framebuffer 尺寸再转格式，缩放在 NV12 上做，比转成 RGB 后再缩放省一半带宽。
         * 不加 add-borders，让画面铺满整屏。
         */
        snprintf(sink_arg, sizeof(sink_arg),
                 "video-sink=mppvideodec ! videoscale ! video/x-raw,width=%u,height=%u "
                 "! videoconvert ! fbdevsink",
                 (unsigned)fw, (unsigned)fh);
        fprintf(stderr, "[video] sink=fbdev (%ux%u)\n", (unsigned)fw, (unsigned)fh);
    }
    else {
        bool restore = kmssink_has_restore_crtc();
        bool nomode = kmssink_has_force_modeset();
        const char *conv = (attempt == ATTEMPT_KMS_NOMODE_CV) ? "! videoconvert " : "";

        /*
         * 只在屏幕上方的区域渲染视频，底部 VIDEO_OSD_HEIGHT 留给进度条。
         * render-rectangle 会让 kmssink 挑一个覆盖层（overlay plane），
         * 而不是抢占 fbdev 使用的主平面，播放时界面可以继续刷新底部区域。
         */
        uint32_t fw = 1024;
        uint32_t fh = 600;
        fbdev_get_sizes(&fw, &fh);
        if(fw == 0 || fh == 0) {
            fw = 1024;
            fh = 600;
        }

        uint32_t vh = (fh > (uint32_t)VIDEO_OSD_HEIGHT + 120u)
                      ? fh - (uint32_t)VIDEO_OSD_HEIGHT : fh;

        if(VIDEO_FULLSCREEN_STRETCH) {
            snprintf(sink_arg, sizeof(sink_arg),
                     "video-sink=mppvideodec %s! videoscale ! video/x-raw,width=%u,height=%u,"
                     "pixel-aspect-ratio=1/1 ! kmssink%s%s render-rectangle=<0,0,%u,%u>",
                     conv, (unsigned)fw, (unsigned)vh,
                     nomode ? " force-modesetting=false" : "",
                     restore ? " restore-crtc=true" : "",
                     (unsigned)fw, (unsigned)vh);
        }
        else {
            /*
             * 默认不缩放：VPU 解出来的 NV12 直接给 kmssink 硬件缩放，
             * kmssink 会按宽高比居中在 render-rectangle 里。
             */
            snprintf(sink_arg, sizeof(sink_arg),
                     "video-sink=mppvideodec %s! kmssink%s%s render-rectangle=<0,0,%u,%u>",
                     conv,
                     nomode ? " force-modesetting=false" : "",
                     restore ? " restore-crtc=true" : "",
                     (unsigned)fw, (unsigned)vh);
        }

        fprintf(stderr, "[video] sink=kmssink%s (%ux%u)\n",
                VIDEO_FULLSCREEN_STRETCH ? " (stretch)" : " (fit)",
                (unsigned)fw, (unsigned)vh);
    }

    snprintf(uri_arg, sizeof(uri_arg), "uri=%s", uri);

    pid_t pid = fork();
    if(pid < 0) {
        return -1;
    }

    if(pid == 0) {
        /* 父进程退出时让 gst-launch 一起退出，避免孤儿进程占着显示/声卡 */
        pid_t parent = getppid();
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        if(getppid() != parent) {
            _exit(0);
        }

        /* 播放器输出没有意义，直接丢弃，避免占满终端 */
        int devnull = open("/dev/null", O_WRONLY);
        if(devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }

        /* -e：退出时强制 EOS，让 kmssink 有机会走 restore-crtc 的正常收尾 */
        execlp("gst-launch-1.0", "gst-launch-1.0", "-e", "playbin",
               uri_arg, sink_arg, (char *)NULL);
        _exit(127);
    }

    return pid;
}

static void escalate_stop(void)
{
    if(!s_stop_requested || s_child <= 0) {
        return;
    }

    uint32_t elapsed = now_ms() - s_stop_ms;

    if(s_stop_stage == 1 && elapsed > 1500) {
        kill(s_child, SIGTERM);
        s_stop_stage = 2;
        s_stop_ms = now_ms();
    }
    else if(s_stop_stage == 2 && elapsed > 1500) {
        kill(s_child, SIGKILL);
        s_stop_stage = 3;
        s_stop_ms = now_ms();
    }
}

/* ------------------------------ 对外接口 ------------------------------ */

void video_service_init(void)
{
    pthread_mutex_lock(&s_lock);
    s_count = 0;
    s_list_version = 0;
    s_meta_version = 0;
    s_scanning = false;
    s_inited = true;
    s_generation++;
    s_error[0] = '\0';
    memset(s_items, 0, sizeof(s_items));
    pthread_mutex_unlock(&s_lock);

    s_cancel = 0;
    s_restore_crtc = -1;
    s_force_modeset = -1;
    s_pngenc_ok = -1;
    s_fbdevsink_ok = -1;
    s_child = -1;
    s_playing = false;
    s_attempt = ATTEMPT_FBDEV;
    s_stop_requested = false;
    s_stop_stage = 0;
    s_play_start_ms = 0;
    s_play_duration_sec = 0;

    if(MUSIC_PULSE_SINK[0] != '\0') {
        /* 和音乐页一致：音频走 RK809，而不是 PulseAudio 默认的 HDMI */
        setenv("PULSE_SINK", MUSIC_PULSE_SINK, 0);
    }

    (void)mkdir(VIDEO_DIR, 0755);
    (void)mkdir(VIDEO_THUMB_DIR, 0755);
    (void)mkdir(THUMB_TMP_DIR, 0755);
}

void video_service_shutdown(void)
{
    s_cancel = 1;

    pthread_t worker = s_worker;
    bool join = false;

    pthread_mutex_lock(&s_lock);
    if(s_worker_started) {
        s_worker_started = false;
        join = true;
    }
    s_worker_valid = false;
    s_scanning = false;
    s_inited = false;
    pthread_mutex_unlock(&s_lock);

    if(join) {
        pthread_join(worker, NULL);
    }

    if(s_child > 0) {
        kill(s_child, SIGTERM);

        int status = 0;
        for(int i = 0; i < 20; i++) {
            pid_t r = waitpid(s_child, &status, WNOHANG);
            if(r == s_child) {
                s_child = -1;
                break;
            }
            usleep(100000);
        }

        if(s_child > 0) {
            kill(s_child, SIGKILL);
            waitpid(s_child, &status, 0);
            s_child = -1;
        }
    }

    s_playing = false;
    s_stop_requested = false;
    s_stop_stage = 0;
    s_play_duration_sec = 0;
    s_cancel = 0;
}

void video_service_scan(void)
{
    bool busy = false;
    pthread_t old_thread;
    bool join_old = false;

    pthread_mutex_lock(&s_lock);
    if(!s_inited || s_scanning || s_worker_valid) {
        busy = true;
    }
    else {
        /* 上一次扫描的线程可能已经结束但还没 join，先回收，避免反复扫描泄漏资源 */
        if(s_worker_started) {
            old_thread = s_worker;
            s_worker_started = false;
            join_old = true;
        }

        /*
         * 先标记运行中再创建线程：新线程可能瞬间跑完并把 s_worker_valid 清掉，
         * 如果顺序反过来就会一直卡在“正在扫描”。
         */
        s_scanning = true;
        s_worker_valid = true;
        s_generation++;
        s_meta_version++;
    }
    unsigned gen = s_generation;
    pthread_mutex_unlock(&s_lock);

    if(busy) {
        return;
    }

    if(join_old) {
        pthread_join(old_thread, NULL);
    }

    s_cancel = 0;

    pthread_t thread;
    if(pthread_create(&thread, NULL, scan_worker, (void *)(uintptr_t)gen) != 0) {
        pthread_mutex_lock(&s_lock);
        s_scanning = false;
        s_worker_valid = false;
        pthread_mutex_unlock(&s_lock);
        set_error("启动扫描线程失败");
        return;
    }

    pthread_mutex_lock(&s_lock);
    s_worker = thread;
    s_worker_started = true;
    pthread_mutex_unlock(&s_lock);
}

bool video_service_get_snapshot(video_snapshot_t *out)
{
    if(out == NULL) {
        return false;
    }

    pthread_mutex_lock(&s_lock);
    out->count = s_count;
    out->list_version = s_list_version;
    out->meta_version = s_meta_version;
    out->scanning = s_scanning;
    out->playing = s_playing;
    snprintf(out->error, sizeof(out->error), "%s", s_error);
    pthread_mutex_unlock(&s_lock);

    return true;
}

bool video_service_get_item(int index, video_item_t *out)
{
    if(out == NULL) {
        return false;
    }

    bool ok = false;

    pthread_mutex_lock(&s_lock);
    if(index >= 0 && index < s_count) {
        *out = s_items[index];
        ok = true;
    }
    pthread_mutex_unlock(&s_lock);

    return ok;
}

bool video_service_play(int index)
{
    video_item_t item;

    if(!video_service_get_item(index, &item)) {
        return false;
    }
    if(s_child > 0) {
        return false;
    }

    if(!path_to_uri(item.path, s_current_uri, sizeof(s_current_uri))) {
        set_error("视频路径过长");
        return false;
    }

    s_error[0] = '\0';
    s_stop_requested = false;
    s_stop_stage = 0;

    if(VIDEO_PREFER_KMSSINK) {
        s_attempt = ATTEMPT_KMS_NOMODE;
    }
    else {
        s_attempt = fbdevsink_available() ? ATTEMPT_FBDEV : ATTEMPT_KMS_NOMODE;
    }

    pid_t pid = spawn_player(s_current_uri, s_attempt);
    if(pid <= 0) {
        set_error("启动播放器失败");
        return false;
    }

    s_child = pid;
    s_playing = true;
    s_play_start_ms = now_ms();
    s_play_duration_sec = item.duration_sec;
    return true;
}

bool video_service_is_playing(void)
{
    return s_child > 0;
}

bool video_service_progress(int *pos_sec, int *duration_sec, int *percent)
{
    if(s_child <= 0 || !s_playing) {
        return false;
    }

    int duration = s_play_duration_sec;
    int pos = (int)((now_ms() - s_play_start_ms) / 1000u);

    if(pos < 0) {
        pos = 0;
    }
    if(duration > 0 && pos > duration) {
        pos = duration;
    }

    if(pos_sec != NULL) {
        *pos_sec = pos;
    }
    if(duration_sec != NULL) {
        *duration_sec = duration;
    }
    if(percent != NULL) {
        *percent = (duration > 0) ? (int)((int64_t)pos * 100 / duration) : 0;
    }

    return true;
}

bool video_service_poll(void)
{
    if(s_child <= 0) {
        return false;
    }

    escalate_stop();

    int status = 0;
    pid_t r = waitpid(s_child, &status, WNOHANG);

    if(r == 0) {
        return false;
    }
    if(r < 0 && errno == EINTR) {
        return false;
    }

    bool stopped = s_stop_requested;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    s_child = -1;

    /* 当前后端失败且不是用户主动退出：按链式顺序换下一个后端再试 */
    if(!stopped && code != 0) {
        int next = -1;
        switch(s_attempt) {
            case ATTEMPT_FBDEV:
                next = ATTEMPT_KMS_NOMODE;
                break;
            case ATTEMPT_KMS_NOMODE:
                next = ATTEMPT_KMS_NOMODE_CV;
                break;
            default:
                next = -1;
                break;
        }

        if(next >= 0) {
            s_attempt = next;
            pid_t pid = spawn_player(s_current_uri, next);
            if(pid > 0) {
                s_child = pid;
                s_play_start_ms = now_ms();     /* 换了后端会从头播，进度跟着重置 */
                return false;
            }
        }
    }

    s_playing = false;
    s_stop_requested = false;
    s_stop_stage = 0;
    s_play_duration_sec = 0;

    if(!stopped && code != 0) {
        set_error("播放失败，可能是视频编码不支持");
    }

    return true;
}

void video_service_stop(void)
{
    if(s_child <= 0 || s_stop_requested) {
        return;
    }

    /*
     * 先发 SIGINT：gst-launch 收到后会走正常收尾（kmssink 有机会 restore-crtc），
     * 比一上来 -9 更不容易把 DRM 状态留在半截。
     */
    s_stop_requested = true;
    s_stop_stage = 1;
    s_stop_ms = now_ms();
    kill(s_child, SIGINT);
}

const char *video_service_last_error(void)
{
    return s_error;
}

void video_service_clear_error(void)
{
    set_error("");
}
