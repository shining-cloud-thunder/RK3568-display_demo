/**
 * @file music_page.h
 * @brief 音乐页布局与事件入口
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部同色标题条（返回 + 音乐 + 扫描）
 *   88  ~ 584  左侧播放器卡片（封面 / 歌名 / 进度 / 控制 / 音量）
 *   88  ~ 584  右侧播放列表卡片
 */

#ifndef MUSIC_PAGE_H
#define MUSIC_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_LYRIC_LINES 9

typedef struct {
    uint32_t accent;             /* 主题色，取自主页音乐图标 */

    lv_obj_t *screen;
    lv_obj_t *back_btn;
    lv_obj_t *scan_btn;
    lv_obj_t *scan_label;

    /* 左侧播放器 */
    lv_obj_t *cover;
    lv_obj_t *cover_icon;
    lv_obj_t *title;
    lv_obj_t *artist;
    lv_obj_t *progress;
    lv_obj_t *time_cur;
    lv_obj_t *time_total;
    lv_obj_t *play_btn;
    lv_obj_t *play_icon;
    lv_obj_t *prev_btn;
    lv_obj_t *next_btn;
    lv_obj_t *stop_btn;
    lv_obj_t *repeat_btn;
    lv_obj_t *repeat_badge;
    lv_obj_t *shuffle_btn;
    lv_obj_t *volume_icon;
    lv_obj_t *volume_slider;
    lv_obj_t *volume_label;
    lv_obj_t *status_label;

    /* 右侧播放列表 / 歌词 */
    lv_obj_t *list;
    lv_obj_t *list_count;
    lv_obj_t *empty_box;
    lv_obj_t *hint_label;

    lv_obj_t *tab_lyrics;
    lv_obj_t *tab_list;
    lv_obj_t *tab_hint;
    lv_obj_t *lyrics_box;
    lv_obj_t *lyrics_empty;
    lv_obj_t *lyrics_empty_sub;
    lv_obj_t *lyric_bar;
    lv_obj_t *lyric_lines[MUSIC_LYRIC_LINES];
} music_page_ui_t;

/**
 * 创建音乐页（供主页 app_def_t.create 调用）
 */
lv_obj_t *music_page_create(const app_def_t *app);

/**
 * 绑定控件事件、启动 400ms 刷新定时器与音乐服务
 * 必须在所有控件创建完成之后调用
 */
void music_page_event_init(const music_page_ui_t *ui);

#ifdef __cplusplus
}
#endif

#endif /* MUSIC_PAGE_H */
