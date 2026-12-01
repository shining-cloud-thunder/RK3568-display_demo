/**
 * @file video_service.h
 * @brief 视频服务：扫描 user_mp4、后台探测时长/分辨率与生成缩略图、拉起 gst-launch 全屏播放
 *
 * 设计说明：
 *   - 界面层只读快照，不直接碰线程/进程；
 *   - 扫描线程先出文件名让界面立刻有卡片，再逐项补时长、分辨率和缩略图；
 *   - 播放走独立进程（gst-launch），由 mppvideodec 硬解、kmssink 独占屏幕，
 *     播放期间界面必须挂起 fbdev 输出（见 fbdev_set_suspended）。
 */

#ifndef VIDEO_SERVICE_H
#define VIDEO_SERVICE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 视频目录：和 user_imgs / user_mp3 同级，相对程序工作目录 */
#ifndef VIDEO_DIR
#define VIDEO_DIR "user_mp4"
#endif

/* 缩略图缓存目录：按 mtime 判断是否可以复用 */
#define VIDEO_THUMB_DIR VIDEO_DIR "/.thumb"

#define VIDEO_MAX_ITEMS 200
#define VIDEO_PATH_MAX  512
#define VIDEO_NAME_MAX  128

/*
 * 播放后端优先级：
 *   0 = 优先 fbdevsink（直接写 /dev/fb0，不碰 DRM master，不会破坏 LVGL 的映射）
 *   1 = 优先 kmssink（零拷贝、性能最好，但会接管 DRM 并可能切模式）
 * kmssink 路径会破坏 fbdev 映射，导致退出后 mmap 失败甚至画面卡死，
 * 所以默认优先 fbdevsink；如果板子没有 fbdevsink，会自动退回 kmssink。
 */
#ifndef VIDEO_PREFER_KMSSINK
#define VIDEO_PREFER_KMSSINK 0
#endif

/*
 * 是否强行铺满全屏：
 *   1 = 用 videoscale 把画面软件缩放到屏幕尺寸（720p60 会吃满一个核，明显卡顿）
 *   0 = 硬解直出，按宽高比居中，上下各留 12px 黑边（播放前会把 framebuffer 刷黑）
 */
#ifndef VIDEO_FULLSCREEN_STRETCH
#define VIDEO_FULLSCREEN_STRETCH 0
#endif

/*
 * 播放进度条（OSD）占用的屏幕底部高度：
 * 视频只渲染到上面的区域，底部留给界面绘制进度条和时间，
 * 这样播放过程中 LVGL 仍然可以刷新这一条区域。
 */
#ifndef VIDEO_OSD_HEIGHT
#define VIDEO_OSD_HEIGHT 64
#endif

typedef struct {
    char path[VIDEO_PATH_MAX];      /* 相对路径，如 user_mp4/demo.mp4 */
    char name[VIDEO_NAME_MAX];      /* 文件名，用于卡片显示 */
    char thumb[VIDEO_PATH_MAX];     /* 缩略图 PNG 路径，空表示还没有 */
    int duration_sec;               /* 0 表示未知 */
    int width;
    int height;
    bool meta_ready;                /* 时长/分辨率是否探测完成 */
    bool thumb_ready;               /* 缩略图是否已就绪 */
} video_item_t;

typedef struct {
    int count;
    int list_version;   /* 列表结构版本，变化时界面重建网格 */
    int meta_version;   /* 元信息/缩略图版本，变化时界面局部刷新 */
    bool scanning;
    bool playing;
    char error[160];
} video_snapshot_t;

/* 生命周期：进入视频页 init，离开页面 shutdown */
void video_service_init(void);
void video_service_shutdown(void);

/* 重新扫描 VIDEO_DIR（异步） */
void video_service_scan(void);

/* 读取快照 / 单个条目，成功返回 true */
bool video_service_get_snapshot(video_snapshot_t *out);
bool video_service_get_item(int index, video_item_t *out);

/* 拉起播放进程；失败返回 false */
bool video_service_play(int index);
bool video_service_is_playing(void);

/* 由界面定时器轮询：本次播放（含失败重试）刚结束时返回 true，只返回一次 */
bool video_service_poll(void);

/**
 * 当前播放进度。
 * 按播放开始后的实际耗时估算（gst-launch 拿不到精确位置），
 * 没有播放时返回 false；percent 为 0~100，时长未知时给 0。
 */
bool video_service_progress(int *pos_sec, int *duration_sec, int *percent);

/* 请求退出播放：先 SIGINT 让 gst-launch 正常收尾，超时再升级为 TERM/KILL */
void video_service_stop(void);

const char *video_service_last_error(void);
void video_service_clear_error(void);

#ifdef __cplusplus
}
#endif

#endif /* VIDEO_SERVICE_H */
