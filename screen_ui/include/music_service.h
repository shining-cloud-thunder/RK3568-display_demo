/**
 * @file music_service.h
 * @brief 音乐服务：扫描音乐目录 + 通过 mplayer slave 模式控制播放
 *
 * 设计说明：
 *   - 界面层只调用本模块，不直接操作进程/管道；
 *   - 播放器使用长生命周期的 mplayer -slave -idle 进程，
 *     切歌通过 loadfile 命令完成，避免每首歌反复 fork；
 *   - 所有共享状态由互斥锁保护，界面层用 get_snapshot 拿快照。
 */

#ifndef MUSIC_SERVICE_H
#define MUSIC_SERVICE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 音乐目录：和 user_imgs 同级，使用相对路径，跟随程序工作目录 */
#ifndef MUSIC_DIR
#define MUSIC_DIR "user_mp3"
#endif

/* mplayer 音频输出后端：默认 ALSA；板子不支持时可改成 "oss"/"pulse"/"sdl" */
#ifndef MUSIC_AO
#define MUSIC_AO "alsa"
#endif

/*
 * 本板 PulseAudio 默认 sink 是 HDMI，mplayer 走 ALSA default 时会进 PulseAudio，
 * 结果“在播放但没有声音”。这里强制音频流走 RK809 扬声器 sink。
 * 如果板子没有 PulseAudio 或者想跟随系统默认，把它定义成 "" 即可。
 */
#ifndef MUSIC_PULSE_SINK
#define MUSIC_PULSE_SINK "alsa_output.0.HiFi__hw_rockchiprk809co__sink"
#endif

/*
 * RK809 的物理输出通路。这块板子没有扬声器，只接耳机，
 * 所以默认把 codec 的 Playback Path 设成 HP。
 * 如果以后接扬声器，可改成 "SPK"；不需要自动设置则定义为 ""。
 */
#ifndef MUSIC_PLAYBACK_PATH
#define MUSIC_PLAYBACK_PATH "HP"
#endif

#define MUSIC_MAX_TRACKS  200
#define MUSIC_PATH_MAX    512
#define MUSIC_NAME_MAX    128
#define MUSIC_ARTIST_MAX  96

typedef enum {
    MUSIC_STATE_IDLE = 0,   /* 未播放 / 已停止 */
    MUSIC_STATE_LOADING,    /* 正在载入文件 */
    MUSIC_STATE_PLAYING,
    MUSIC_STATE_PAUSED,
    MUSIC_STATE_ERROR
} music_state_t;

typedef enum {
    MUSIC_REPEAT_OFF = 0,   /* 顺序播放，播完最后一首停止 */
    MUSIC_REPEAT_ALL,       /* 列表循环 */
    MUSIC_REPEAT_ONE        /* 单曲循环 */
} music_repeat_t;

typedef struct {
    char path[MUSIC_PATH_MAX];
    char title[MUSIC_NAME_MAX];
    char artist[MUSIC_ARTIST_MAX];
    int duration_sec;       /* 扫描阶段探测到的时长，0 表示未知 */
} music_track_t;

typedef struct {
    int track_count;
    int current;            /* -1 表示没有选中歌曲 */
    int list_version;       /* 播放列表结构版本，变化时界面重建列表 */
    int duration_version;   /* 歌曲时长探测版本，变化时只更新行内时长 */
    music_state_t state;
    int position_sec;
    int position_ms;        /* 毫秒进度，歌词同步用 */
    int duration_sec;       /* 0 表示未知 */
    int volume;             /* 0-100 */
    music_repeat_t repeat;
    bool shuffle;
    bool scanning;
    char error[160];        /* 非空表示需要提示的错误 */
} music_snapshot_t;

/* 生命周期：进入音乐页 init，离开页面 shutdown */
void music_service_init(void);
void music_service_shutdown(void);

/* 重新扫描 MUSIC_DIR（异步，完成后 list_version 自增） */
void music_service_scan(void);

/* 读取状态快照 / 某首歌曲信息，成功返回 true */
bool music_service_get_snapshot(music_snapshot_t *out);
bool music_service_get_track(int index, music_track_t *out);

/* 播放控制 */
void music_service_play_index(int index);
void music_service_play_pause(void);   /* 播放/暂停切换；空闲时播放当前歌 */
void music_service_next(void);
void music_service_prev(void);
void music_service_stop(void);
void music_service_seek(int position_sec);
void music_service_set_volume(int volume);
void music_service_cycle_repeat(void);
void music_service_toggle_shuffle(void);

/* 由界面定时器周期调用：向 mplayer 查询进度与时长 */
void music_service_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* MUSIC_SERVICE_H */
