/**
 * @file music_service.c
 * @brief 音乐服务实现：目录扫描 + mplayer slave 控制 + 线程安全快照
 */

#include "../include/music_service.h"

#include <ctype.h>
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
#include <sys/select.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MUSIC_SCAN_DEPTH 4

/* ------------------------------ 共享状态 ------------------------------ */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static music_track_t s_tracks[MUSIC_MAX_TRACKS];
static int s_count;
static int s_current = -1;
static int s_list_version;
static int s_duration_version;

static music_state_t s_state = MUSIC_STATE_IDLE;
static int s_pos;
static int s_pos_ms;

static void clear_pos(void)
{
    s_pos = 0;
    s_pos_ms = 0;
}

static int s_dur;
static int s_volume = 60;
static music_repeat_t s_repeat = MUSIC_REPEAT_ALL;
static bool s_shuffle;
static bool s_scanning;
static char s_error[160];
static bool s_inited;
static bool s_quitting;

/* 扫描线程 */
static pthread_t s_scan_thread;
static bool s_scan_thread_valid;
static bool s_scan_busy;
static volatile int s_scan_cancel;

/* mplayer 进程与读写管道 */
static pid_t s_pid = -1;
static int s_in_fd = -1;
static int s_out_fd = -1;
static pthread_t s_reader_thread;
static bool s_reader_valid;
static volatile int s_reader_running;
static bool s_load_failed;

/* 载入看门狗与 mplayer 最后一行输出（用于界面错误提示） */
static uint32_t s_loading_since;
static uint32_t s_last_ans_ms;
static char s_last_output[120];

/* ------------------------------ 小工具 ------------------------------ */

static void set_error_locked(const char *msg)
{
    snprintf(s_error, sizeof(s_error), "%s", msg != NULL ? msg : "");
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static bool is_audio_file(const char *name)
{
    static const char *exts[] = {
        ".mp3", ".wav", ".flac", ".m4a", ".aac", ".ogg", ".wma"
    };
    const char *dot = strrchr(name, '.');
    if(dot == NULL) {
        return false;
    }

    for(size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        if(strcasecmp(dot, exts[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* 去掉首尾空白，原地修改 */
static char *trim(char *s)
{
    while(*s == ' ' || *s == '\t') {
        s++;
    }
    char *end = s + strlen(s);
    while(end > s && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
        *end = '\0';
    }
    return s;
}

/* UTF-8 安全拷贝：超长时回退到完整字符边界再截断，避免半个汉字 */
static void copy_utf8(char *dst, size_t size, const char *src)
{
    if(size == 0) {
        return;
    }

    size_t len = strlen(src);
    if(len >= size) {
        len = size - 1;
        while(len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) {
            len--;
        }
    }

    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* 从文件名解析“歌手 - 歌名”，没有分隔符时整段作为歌名 */
static void fill_track(const char *path, const char *filename, music_track_t *track)
{
    memset(track, 0, sizeof(*track));
    snprintf(track->path, sizeof(track->path), "%s", path);

    char base[256];
    snprintf(base, sizeof(base), "%s", filename);

    char *dot = strrchr(base, '.');
    if(dot != NULL) {
        *dot = '\0';
    }

    char *sep = strstr(base, " - ");
    if(sep != NULL) {
        *sep = '\0';
        char *artist = trim(base);
        char *title = trim(sep + 3);
        copy_utf8(track->artist, sizeof(track->artist), artist[0] ? artist : "未知歌手");
        copy_utf8(track->title, sizeof(track->title), title[0] ? title : "未知歌曲");
    }
    else {
        char *title = trim(base);
        copy_utf8(track->artist, sizeof(track->artist), "未知歌手");
        copy_utf8(track->title, sizeof(track->title), title[0] ? title : "未知歌曲");
    }
}

static void scan_dir(const char *dir, int depth, music_track_t *tracks, int *count)
{
    if(depth > MUSIC_SCAN_DEPTH || *count >= MUSIC_MAX_TRACKS) {
        return;
    }

    DIR *dp = opendir(dir);
    if(dp == NULL) {
        return;
    }

    struct dirent *ent;
    while((ent = readdir(dp)) != NULL && *count < MUSIC_MAX_TRACKS) {
        if(ent->d_name[0] == '.') {
            continue;
        }

        char path[MUSIC_PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);

        struct stat st;
        if(stat(path, &st) != 0) {
            continue;
        }

        if(S_ISDIR(st.st_mode)) {
            scan_dir(path, depth + 1, tracks, count);
        }
        else if(S_ISREG(st.st_mode) && is_audio_file(ent->d_name)) {
            fill_track(path, ent->d_name, &tracks[*count]);
            (*count)++;
        }
    }

    closedir(dp);
}

static int track_cmp(const void *a, const void *b)
{
    const music_track_t *ta = (const music_track_t *)a;
    const music_track_t *tb = (const music_track_t *)b;
    return strcasecmp(ta->path, tb->path);
}

/* 用单引号包裹路径，避免空格/中文/特殊字符被 shell 拆开 */
static void shell_quote(char *dst, size_t size, const char *src)
{
    size_t out = 0;

    if(size < 4) {
        if(size > 0) {
            dst[0] = '\0';
        }
        return;
    }

    dst[out++] = '\'';
    for(const char *p = src; *p != '\0' && out + 5 < size; p++) {
        if(*p == '\'') {
            dst[out++] = '\'';
            dst[out++] = '\\';
            dst[out++] = '\'';
            dst[out++] = '\'';
        }
        else {
            dst[out++] = *p;
        }
    }
    dst[out++] = '\'';
    dst[out] = '\0';
}

/*
 * 用 mplayer -identify 探测单个文件时长。
 * -frames 0 只读头部，不解码；-ao null 不碰声卡，扫描时不会出声。
 */
static int probe_duration(const char *path)
{
    /* 路径按 4 倍预留转义空间，放堆上避免扫描线程栈占用过大 */
    char *quoted = (char *)malloc(MUSIC_PATH_MAX * 4 + 8);
    char *cmd = (char *)malloc(MUSIC_PATH_MAX * 4 + 160);

    if(quoted == NULL || cmd == NULL) {
        free(quoted);
        free(cmd);
        return 0;
    }

    shell_quote(quoted, MUSIC_PATH_MAX * 4 + 8, path);
    snprintf(cmd, MUSIC_PATH_MAX * 4 + 160,
             "mplayer -identify -frames 0 -vo null -novideo -ao null -quiet %s 2>/dev/null",
             quoted);

    FILE *fp = popen(cmd, "r");
    if(fp == NULL) {
        free(quoted);
        free(cmd);
        return 0;
    }

    char line[256];
    int duration = 0;

    while(fgets(line, sizeof(line), fp) != NULL) {
        if(strncmp(line, "ID_LENGTH=", 10) == 0) {
            double value = atof(line + 10);
            if(value > 0) {
                duration = (int)(value + 0.5);
            }
            break;
        }
    }

    pclose(fp);
    free(quoted);
    free(cmd);
    return duration;
}

static void *scan_thread_main(void *arg)
{
    (void)arg;

    /* 只降低当前扫描线程的优先级，避免影响 LVGL UI 线程 */
    (void)setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);

    /*
     * RK809 的 Playback Path 也放到后台设置：
     * 板子没有扬声器，默认 SPK 会让耳机没声音；这里避免在 UI 线程 fork 进程。
     */
    if(MUSIC_PLAYBACK_PATH[0] != '\0') {
        char cmd[160];
        snprintf(cmd, sizeof(cmd),
                 "amixer -c 0 sset 'Playback Path' '%s' >/dev/null 2>&1",
                 MUSIC_PLAYBACK_PATH);
        int ignored = system(cmd);
        (void)ignored;
    }

    music_track_t *tmp = (music_track_t *)calloc(MUSIC_MAX_TRACKS, sizeof(music_track_t));
    int count = 0;

    if(tmp != NULL) {
        scan_dir(MUSIC_DIR, 0, tmp, &count);
        if(count > 1) {
            qsort(tmp, (size_t)count, sizeof(music_track_t), track_cmp);
        }
    }

    pthread_mutex_lock(&s_lock);

    /* 记住正在播放的文件，重扫后按路径恢复选中项 */
    char current_path[MUSIC_PATH_MAX] = {0};
    if(s_current >= 0 && s_current < s_count) {
        snprintf(current_path, sizeof(current_path), "%s", s_tracks[s_current].path);
    }

    if(tmp != NULL) {
        memcpy(s_tracks, tmp, (size_t)count * sizeof(music_track_t));
        s_count = count;
    }
    else {
        s_count = 0;
        set_error_locked("扫描失败：内存不足");
    }

    s_current = -1;
    if(current_path[0] != '\0') {
        for(int i = 0; i < s_count; i++) {
            if(strcmp(s_tracks[i].path, current_path) == 0) {
                s_current = i;
                break;
            }
        }

        /* 当前歌曲被删掉时停止播放，避免标题和实际声音对不上 */
        if(s_current < 0 && s_pid > 0) {
            const char *cmd = "stop\n";
            ssize_t ignored = write(s_in_fd, cmd, strlen(cmd));
            (void)ignored;
            s_state = MUSIC_STATE_IDLE;
            clear_pos();
            s_dur = 0;
        }
    }

    /* 先把歌单交给界面，时长在后台逐首补齐 */
    s_list_version++;
    s_duration_version++;
    pthread_mutex_unlock(&s_lock);

    if(tmp != NULL) {
        /* 等页面转场/首帧稳定后再逐首探测时长，避免一进页面就抢 CPU */
        for(int i = 0; i < 50 && !s_scan_cancel; i++) {
            usleep(10000);
        }

        for(int i = 0; i < count; i++) {
            if(s_scan_cancel) {
                break;
            }

            int duration = probe_duration(tmp[i].path);

            pthread_mutex_lock(&s_lock);
            for(int j = 0; j < s_count; j++) {
                if(strcmp(s_tracks[j].path, tmp[i].path) == 0) {
                    s_tracks[j].duration_sec = duration;
                    break;
                }
            }
            s_duration_version++;
            pthread_mutex_unlock(&s_lock);
        }
    }

    free(tmp);

    pthread_mutex_lock(&s_lock);
    s_duration_version++;
    s_scanning = false;
    s_scan_busy = false;
    pthread_mutex_unlock(&s_lock);
    return NULL;
}

/* ------------------------------ 播放器进程 ------------------------------ */

static void player_send_locked(const char *cmd)
{
    if(s_in_fd < 0 || cmd == NULL) {
        return;
    }

    size_t len = strlen(cmd);
    size_t off = 0;

    /* 管道已设为非阻塞，这里最多重试几次，避免 UI 线程被卡住 */
    for(int tries = 0; tries < 5 && off < len; tries++) {
        ssize_t n = write(s_in_fd, cmd + off, len - off);
        if(n > 0) {
            off += (size_t)n;
        }
        else if(n < 0 && errno != EAGAIN && errno != EINTR) {
            break;
        }

        if(off < len) {
            usleep(1000);
        }
    }
}

static void play_index_locked(int index)
{
    if(index < 0 || index >= s_count) {
        return;
    }

    /* 暂停状态下切歌先恢复进程，保证新歌会真的开始播放 */
    if(s_state == MUSIC_STATE_PAUSED && s_pid > 0) {
        kill(s_pid, SIGCONT);
    }

    s_current = index;
    s_state = MUSIC_STATE_LOADING;
    clear_pos();
    s_dur = 0;
    s_error[0] = '\0';
    s_load_failed = false;
    s_loading_since = now_ms();
    s_last_ans_ms = s_loading_since;
    s_last_output[0] = '\0';

    char cmd[MUSIC_PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "loadfile \"%s\"\n", s_tracks[index].path);
    player_send_locked(cmd);
}

/* 一首歌自然放完后的处理：单曲 / 顺序 / 随机 / 列表循环 */
static void advance_after_end(void)
{
    pthread_mutex_lock(&s_lock);

    if(!s_inited || s_quitting) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(s_count <= 0 || s_current < 0) {
        s_state = MUSIC_STATE_IDLE;
        pthread_mutex_unlock(&s_lock);
        return;
    }

    /* 文件打不开时 mplayer 也会报 EOF，这里必须停下，避免在坏文件之间无限跳 */
    if(s_load_failed) {
        s_state = MUSIC_STATE_ERROR;
        clear_pos();
        set_error_locked("无法播放该文件，请检查格式");
        pthread_mutex_unlock(&s_lock);
        return;
    }

    int next = -1;
    if(s_repeat == MUSIC_REPEAT_ONE) {
        next = s_current;
    }
    else if(s_shuffle && s_count > 1) {
        do {
            next = rand() % s_count;
        } while(next == s_current);
    }
    else if(s_current + 1 < s_count) {
        next = s_current + 1;
    }
    else if(s_repeat == MUSIC_REPEAT_ALL) {
        next = 0;
    }

    if(next < 0) {
        s_state = MUSIC_STATE_IDLE;
        s_pos = s_dur;
        s_pos_ms = s_dur * 1000;
        s_loading_since = 0;
        pthread_mutex_unlock(&s_lock);
        return;
    }

    play_index_locked(next);
    pthread_mutex_unlock(&s_lock);
}

/**
 * 处理一行 mplayer slave 输出
 * 关键响应：
 *   ANS_TIME_POSITION=12.34
 *   ANS_length=245.67
 *   EOF code: 1
 */
static void handle_player_line(const char *line)
{
    while(*line == ' ' || *line == '\t') {
        line++;
    }

    if(strncmp(line, "ANS_TIME_POSITION=", 18) == 0) {
        double pos = atof(line + 18);
        pthread_mutex_lock(&s_lock);
        /* 停止后可能还有上一次查询的迟到响应，IDLE 状态忽略，避免进度条跳回去 */
        if(s_state != MUSIC_STATE_IDLE) {
            s_last_ans_ms = now_ms();
            s_pos = (int)(pos + 0.5);
            s_pos_ms = (int)(pos * 1000.0 + 0.5);
            if(s_dur > 0 && s_pos > s_dur) {
                s_pos = s_dur;
            }
            if(s_dur > 0 && s_pos_ms > s_dur * 1000) {
                s_pos_ms = s_dur * 1000;
            }
            if(s_state == MUSIC_STATE_LOADING && pos > 0.0) {
                s_state = MUSIC_STATE_PLAYING;
                s_loading_since = 0;
            }
        }
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(strncasecmp(line, "ANS_length=", 11) == 0) {
        double dur = atof(line + 11);
        pthread_mutex_lock(&s_lock);
        if(s_state != MUSIC_STATE_IDLE) {
            s_last_ans_ms = now_ms();
            s_dur = (int)(dur + 0.5);
            if(s_dur < 0) {
                s_dur = 0;
            }
            if(s_state == MUSIC_STATE_LOADING && s_dur > 0) {
                s_state = MUSIC_STATE_PLAYING;
                s_loading_since = 0;
            }
        }
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(strncmp(line, "EOF code:", 9) == 0) {
        advance_after_end();
        return;
    }

    if(strstr(line, "Failed to open") != NULL ||
       strstr(line, "Cannot open file") != NULL ||
       strstr(line, "No such file") != NULL) {
        pthread_mutex_lock(&s_lock);
        s_load_failed = true;
        copy_utf8(s_last_output, sizeof(s_last_output), line);
        pthread_mutex_unlock(&s_lock);
    }
    else {
        pthread_mutex_lock(&s_lock);
        if(line[0] != '\0') {
            copy_utf8(s_last_output, sizeof(s_last_output), line);
        }
        pthread_mutex_unlock(&s_lock);
    }
}

static void *reader_thread_main(void *arg)
{
    (void)arg;

    char chunk[512];
    char line[512];
    size_t line_len = 0;

    while(s_reader_running) {
        int fd = s_out_fd;
        if(fd < 0) {
            break;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);

        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200000;

        int ret = select(fd + 1, &rfds, NULL, NULL, &tv);
        if(ret < 0) {
            if(errno == EINTR) {
                continue;
            }
            break;
        }
        if(ret == 0) {
            continue;
        }

        ssize_t n = read(fd, chunk, sizeof(chunk));
        if(n < 0) {
            if(errno == EINTR || errno == EAGAIN) {
                continue;
            }
            break;
        }
        if(n == 0) {
            break;
        }

        for(ssize_t i = 0; i < n; i++) {
            char c = chunk[i];
            if(c == '\r') {
                continue;
            }
            if(c == '\n') {
                line[line_len] = '\0';
                if(line_len > 0) {
                    handle_player_line(line);
                }
                line_len = 0;
            }
            else if(line_len < sizeof(line) - 1) {
                line[line_len++] = c;
            }
        }
    }

    if(line_len > 0) {
        line[line_len] = '\0';
        handle_player_line(line);
    }

    int status = 0;
    pthread_mutex_lock(&s_lock);
    pid_t pid = s_pid;
    pthread_mutex_unlock(&s_lock);

    if(pid > 0) {
        waitpid(pid, &status, 0);
    }

    pthread_mutex_lock(&s_lock);

    s_pid = -1;
    s_reader_running = 0;

    if(s_out_fd >= 0) {
        close(s_out_fd);
        s_out_fd = -1;
    }
    if(s_in_fd >= 0) {
        close(s_in_fd);
        s_in_fd = -1;
    }

    if(!s_quitting && (s_state == MUSIC_STATE_PLAYING || s_state == MUSIC_STATE_LOADING)) {
        s_state = MUSIC_STATE_IDLE;
        s_loading_since = 0;

        if(s_load_failed) {
            set_error_locked("无法播放该文件，请检查格式");
        }
        else if(WIFEXITED(status) && WEXITSTATUS(status) == 127) {
            set_error_locked("未找到 mplayer，请先在板上安装");
        }
        else {
            set_error_locked("播放进程已退出，请检查声卡或 mplayer");
        }
    }

    s_load_failed = false;
    pthread_mutex_unlock(&s_lock);
    return NULL;
}

/* 调用前必须持有 s_lock；失败时返回 false 并写入错误信息 */
static bool player_start_locked(void)
{
    if(s_pid > 0) {
        return true;
    }

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};

    if(pipe(in_pipe) != 0) {
        set_error_locked("创建管道失败");
        return false;
    }
    if(pipe(out_pipe) != 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        set_error_locked("创建管道失败");
        return false;
    }

    pid_t pid = fork();
    if(pid < 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        set_error_locked("启动 mplayer 失败");
        return false;
    }

    if(pid == 0) {
        /* 父进程（demo）退出时让 mplayer 一起退出，SIGKILL 对 SIGSTOP 冻结状态也有效 */
        pid_t parent = getppid();
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        if(getppid() != parent) {
            _exit(0);
        }

        /* 子进程：stdin 接收 slave 命令，stdout/stderr 合并交给读线程解析 */
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);

        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);

        execlp("mplayer", "mplayer",
               "-slave", "-idle", "-quiet", "-noconsolecontrols",
               "-ao", MUSIC_AO, "-softvol", "-softvol-max", "100",
               "-vo", "null", "-novideo",
               (char *)NULL);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    s_pid = pid;
    s_in_fd = in_pipe[1];
    s_out_fd = out_pipe[0];

    /* 命令写入不能阻塞 UI 线程 */
    int flags = fcntl(s_in_fd, F_GETFL, 0);
    if(flags >= 0) {
        fcntl(s_in_fd, F_SETFL, flags | O_NONBLOCK);
    }

    s_reader_running = 1;
    if(pthread_create(&s_reader_thread, NULL, reader_thread_main, NULL) != 0) {
        close(s_in_fd);
        close(s_out_fd);
        s_in_fd = -1;
        s_out_fd = -1;
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        s_pid = -1;
        s_reader_running = 0;
        set_error_locked("创建播放线程失败");
        return false;
    }

    s_reader_valid = true;

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "volume %d 1\n", s_volume);
    player_send_locked(cmd);
    return true;
}

/* 确保播放器已启动；如果上一次的读线程已退出，先 join 释放线程资源 */
static bool ensure_player(void)
{
    pthread_t old_thread = 0;
    bool join_old = false;

    pthread_mutex_lock(&s_lock);
    if(!s_inited) {
        pthread_mutex_unlock(&s_lock);
        return false;
    }
    if(s_pid > 0) {
        pthread_mutex_unlock(&s_lock);
        return true;
    }
    if(s_reader_valid) {
        old_thread = s_reader_thread;
        s_reader_valid = false;
        join_old = true;
    }
    pthread_mutex_unlock(&s_lock);

    if(join_old) {
        pthread_join(old_thread, NULL);
    }

    pthread_mutex_lock(&s_lock);
    bool ok = false;
    if(s_inited && s_pid <= 0) {
        ok = player_start_locked();
    }
    pthread_mutex_unlock(&s_lock);
    return ok;
}

/* 预启动 mplayer：避开第一次点歌时在 UI 线程 fork 造成的卡顿 */
static void *player_launcher_main(void *arg)
{
    (void)arg;

    for(int i = 0; i < 30; i++) {
        pthread_mutex_lock(&s_lock);
        bool inited = s_inited;
        pthread_mutex_unlock(&s_lock);
        if(!inited) {
            return NULL;
        }
        usleep(10000);
    }

    (void)ensure_player();
    return NULL;
}

/* ------------------------------ 对外接口 ------------------------------ */

void music_service_init(void)
{
    pthread_mutex_lock(&s_lock);

    if(s_inited) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    s_inited = true;
    s_quitting = false;
    s_count = 0;
    s_current = -1;
    s_list_version = 0;
    s_duration_version = 0;
    s_state = MUSIC_STATE_IDLE;
    clear_pos();
    s_dur = 0;
    /* 音量和循环/随机设置保留上次的值，不随页面重开重置 */
    s_scanning = false;
    s_scan_busy = false;
    s_scan_cancel = 0;
    s_error[0] = '\0';
    s_load_failed = false;
    s_loading_since = 0;
    s_last_ans_ms = 0;
    s_last_output[0] = '\0';

    pthread_mutex_unlock(&s_lock);

    /*
     * 板子的 ALSA default 指向 PulseAudio，而 PulseAudio 默认 sink 是 HDMI；
     * 在父进程设置 PULSE_SINK，mplayer 子进程会继承，从而走 RK809 扬声器。
     * 外部已经设置过 PULSE_SINK 时不覆盖，方便临时调试。
     */
    if(MUSIC_PULSE_SINK[0] != '\0') {
        setenv("PULSE_SINK", MUSIC_PULSE_SINK, 0);
    }

    /*
     * 这块板子没有扬声器，默认 codec 通路是 SPK 会导致耳机没声音。
     * Playback Path 的设置放到扫描线程里执行，避免阻塞 UI。
     */

    /* 目录不存在时自动创建，和 user_imgs 一样跟随程序工作目录 */
    (void)mkdir(MUSIC_DIR, 0755);

    srand((unsigned)time(NULL));
    music_service_scan();

    /* 后台提前拉起 mplayer，第一次选歌只需要发 loadfile */
    pthread_t launcher;
    if(pthread_create(&launcher, NULL, player_launcher_main, NULL) == 0) {
        pthread_detach(launcher);
    }
}

void music_service_scan(void)
{
    pthread_t old_thread = 0;
    bool join_old = false;

    pthread_mutex_lock(&s_lock);

    if(!s_inited || s_scan_busy) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    s_scan_busy = true;
    s_scanning = true;
    s_scan_cancel = 0;
    s_error[0] = '\0';

    if(s_scan_thread_valid) {
        old_thread = s_scan_thread;
        s_scan_thread_valid = false;
        join_old = true;
    }

    pthread_mutex_unlock(&s_lock);

    if(join_old) {
        pthread_join(old_thread, NULL);
    }

    pthread_mutex_lock(&s_lock);

    if(pthread_create(&s_scan_thread, NULL, scan_thread_main, NULL) == 0) {
        s_scan_thread_valid = true;
        pthread_mutex_unlock(&s_lock);
    }
    else {
        s_scan_busy = false;
        s_scanning = false;
        set_error_locked("创建扫描线程失败");
        pthread_mutex_unlock(&s_lock);
    }
}

void music_service_shutdown(void)
{
    pthread_t reader = 0;
    pthread_t scanner = 0;
    bool join_reader = false;
    bool join_scanner = false;

    pthread_mutex_lock(&s_lock);

    if(!s_inited) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    s_inited = false;
    s_quitting = true;
    /* 如果还在逐首探测时长，让扫描线程在当前文件结束后尽快退出 */
    s_scan_cancel = 1;

    if(s_pid > 0) {
        /* 暂停时是 SIGSTOP 冻结状态，先 SIGCONT 才能让 quit/SIGTERM 生效 */
        kill(s_pid, SIGCONT);
    }

    if(s_in_fd >= 0) {
        const char *quit_cmd = "quit\n";
        ssize_t ignored = write(s_in_fd, quit_cmd, strlen(quit_cmd));
        (void)ignored;
        close(s_in_fd);
        s_in_fd = -1;
    }

    if(s_pid > 0) {
        kill(s_pid, SIGTERM);
    }

    s_reader_running = 0;

    if(s_reader_valid) {
        reader = s_reader_thread;
        s_reader_valid = false;
        join_reader = true;
    }
    if(s_scan_thread_valid) {
        scanner = s_scan_thread;
        s_scan_thread_valid = false;
        join_scanner = true;
    }

    pthread_mutex_unlock(&s_lock);

    if(join_reader) {
        pthread_join(reader, NULL);
    }
    if(join_scanner) {
        pthread_join(scanner, NULL);
    }

    pthread_mutex_lock(&s_lock);

    if(s_out_fd >= 0) {
        close(s_out_fd);
        s_out_fd = -1;
    }

    s_pid = -1;
    s_state = MUSIC_STATE_IDLE;
    clear_pos();
    s_dur = 0;
    s_count = 0;
    s_current = -1;
    s_scanning = false;
    s_scan_busy = false;
    s_quitting = false;
    s_error[0] = '\0';
    s_list_version++;

    pthread_mutex_unlock(&s_lock);
}

bool music_service_get_snapshot(music_snapshot_t *out)
{
    if(out == NULL) {
        return false;
    }

    pthread_mutex_lock(&s_lock);
    out->track_count = s_count;
    out->current = s_current;
    out->list_version = s_list_version;
    out->duration_version = s_duration_version;
    out->state = s_state;
    out->position_sec = s_pos;
    out->position_ms = s_pos_ms;
    out->duration_sec = s_dur;
    out->volume = s_volume;
    out->repeat = s_repeat;
    out->shuffle = s_shuffle;
    out->scanning = s_scanning;
    snprintf(out->error, sizeof(out->error), "%s", s_error);
    bool ok = s_inited;
    pthread_mutex_unlock(&s_lock);

    return ok;
}

bool music_service_get_track(int index, music_track_t *out)
{
    if(out == NULL) {
        return false;
    }

    pthread_mutex_lock(&s_lock);
    bool ok = (index >= 0 && index < s_count);
    if(ok) {
        *out = s_tracks[index];
    }
    pthread_mutex_unlock(&s_lock);

    return ok;
}

void music_service_play_index(int index)
{
    pthread_mutex_lock(&s_lock);
    bool valid = s_inited && index >= 0 && index < s_count;
    pthread_mutex_unlock(&s_lock);

    if(!valid || !ensure_player()) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    if(index >= 0 && index < s_count) {
        play_index_locked(index);
    }
    pthread_mutex_unlock(&s_lock);
}

void music_service_play_pause(void)
{
    pthread_mutex_lock(&s_lock);
    if(!s_inited || s_count <= 0) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    music_state_t state = s_state;
    int current = s_current;
    pthread_mutex_unlock(&s_lock);

    if(state == MUSIC_STATE_PLAYING || state == MUSIC_STATE_LOADING) {
        pthread_mutex_lock(&s_lock);
        if(s_pid > 0) {
            /*
             * 不用 mplayer 的 pause 命令：某些版本/环境下命令会被忽略。
             * SIGSTOP 直接冻结整个 mplayer 进程，音频输出一定停。
             */
            kill(s_pid, SIGSTOP);
            s_state = MUSIC_STATE_PAUSED;
        }
        else {
            s_state = MUSIC_STATE_IDLE;
        }
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(state == MUSIC_STATE_PAUSED) {
        pthread_mutex_lock(&s_lock);
        if(s_pid > 0) {
            kill(s_pid, SIGCONT);
            s_state = MUSIC_STATE_PLAYING;
        }
        else {
            s_state = MUSIC_STATE_IDLE;
        }
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(!ensure_player()) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    if(s_count > 0) {
        int index = (current >= 0 && current < s_count) ? current : 0;
        play_index_locked(index);
    }
    pthread_mutex_unlock(&s_lock);
}

/* 手动切歌：true=下一首，false=上一首 */
static void switch_track(bool next)
{
    pthread_mutex_lock(&s_lock);
    if(!s_inited || s_count <= 0) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    int current = s_current;
    int count = s_count;
    music_repeat_t repeat = s_repeat;
    bool shuffle = s_shuffle;
    pthread_mutex_unlock(&s_lock);

    if(!ensure_player()) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    if(s_count <= 0) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    count = s_count;

    int target = -1;
    if(current < 0) {
        target = 0;
    }
    else if(shuffle && count > 1) {
        do {
            target = rand() % count;
        } while(target == current);
    }
    else if(next) {
        if(current + 1 < count) {
            target = current + 1;
        }
        else if(repeat == MUSIC_REPEAT_ALL) {
            target = 0;
        }
    }
    else {
        if(current > 0) {
            target = current - 1;
        }
        else if(repeat == MUSIC_REPEAT_ALL) {
            target = count - 1;
        }
        else {
            target = 0;
        }
    }

    if(target < 0) {
        /* 顺序播放到最后一首：停止，但保留当前选中项 */
        player_send_locked("stop\n");
        s_state = MUSIC_STATE_IDLE;
        clear_pos();
        s_dur = 0;
    }
    else {
        play_index_locked(target);
    }

    pthread_mutex_unlock(&s_lock);
}

void music_service_next(void)
{
    switch_track(true);
}

void music_service_prev(void)
{
    switch_track(false);
}

void music_service_stop(void)
{
    pthread_mutex_lock(&s_lock);
    if(!s_inited) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(s_pid > 0) {
        /* 先发 stop，再恢复/结束进程：SIGTERM 对 SIGSTOP 冻结的进程不会立即生效 */
        player_send_locked("stop\n");
        kill(s_pid, SIGCONT);
        kill(s_pid, SIGTERM);
    }
    s_state = MUSIC_STATE_IDLE;
    clear_pos();
    s_dur = 0;
    s_loading_since = 0;
    pthread_mutex_unlock(&s_lock);
}

void music_service_seek(int position_sec)
{
    pthread_mutex_lock(&s_lock);
    if(!s_inited || s_pid <= 0) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    if(position_sec < 0) {
        position_sec = 0;
    }
    if(s_dur > 0 && position_sec > s_dur) {
        position_sec = s_dur;
    }

    /* 暂停时进程是 SIGSTOP 状态，先恢复才能处理 seek，顺带继续播放 */
    if(s_state == MUSIC_STATE_PAUSED) {
        kill(s_pid, SIGCONT);
        s_state = MUSIC_STATE_PLAYING;
    }

    char cmd[48];
    snprintf(cmd, sizeof(cmd), "seek %d 2\n", position_sec);
    player_send_locked(cmd);
    s_pos = position_sec;
    s_pos_ms = position_sec * 1000;
    pthread_mutex_unlock(&s_lock);
}

void music_service_set_volume(int volume)
{
    if(volume < 0) {
        volume = 0;
    }
    if(volume > 100) {
        volume = 100;
    }

    pthread_mutex_lock(&s_lock);
    s_volume = volume;
    if(s_pid > 0) {
        char cmd[32];
        snprintf(cmd, sizeof(cmd), "volume %d 1\n", volume);
        player_send_locked(cmd);
    }
    pthread_mutex_unlock(&s_lock);
}

void music_service_cycle_repeat(void)
{
    pthread_mutex_lock(&s_lock);
    switch(s_repeat) {
        case MUSIC_REPEAT_ALL:
            s_repeat = MUSIC_REPEAT_ONE;
            break;
        case MUSIC_REPEAT_ONE:
            s_repeat = MUSIC_REPEAT_OFF;
            break;
        default:
            s_repeat = MUSIC_REPEAT_ALL;
            break;
    }
    pthread_mutex_unlock(&s_lock);
}

void music_service_toggle_shuffle(void)
{
    pthread_mutex_lock(&s_lock);
    s_shuffle = !s_shuffle;
    pthread_mutex_unlock(&s_lock);
}

void music_service_poll(void)
{
    pthread_mutex_lock(&s_lock);

    if(!s_inited) {
        pthread_mutex_unlock(&s_lock);
        return;
    }

    /* mplayer 卡在载入/不出声时，超时后把最后一行输出显示到界面并结束进程 */
    if(s_state == MUSIC_STATE_LOADING && s_loading_since != 0) {
        uint32_t now = now_ms();
        uint32_t limit = s_load_failed ? 4000 : 8000;

        if((uint32_t)(now - s_last_ans_ms) > limit) {
            s_state = MUSIC_STATE_ERROR;
            if(s_last_output[0] != '\0') {
                snprintf(s_error, sizeof(s_error), "载入失败：%s", s_last_output);
            }
            else {
                set_error_locked("载入超时：mplayer 没有响应，请检查声卡");
            }
            if(s_pid > 0) {
                player_send_locked("stop\n");
                kill(s_pid, SIGTERM);
            }
            s_loading_since = 0;
        }
    }

    if(s_pid > 0 &&
       (s_state == MUSIC_STATE_PLAYING || s_state == MUSIC_STATE_LOADING)) {
        player_send_locked("get_time_pos\n");
        if(s_dur <= 0) {
            player_send_locked("get_property length\n");
        }
    }

    pthread_mutex_unlock(&s_lock);
}
