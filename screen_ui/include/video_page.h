/**
 * @file video_page.h
 * @brief 视频页布局与事件入口
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部同色标题条（返回 + 视频 + 翻页 + 扫描）
 *   136 ~ 536  4x2 海报网格（卡片 232x192，间距 16）
 *   552 ~ 572  底部提示（目录 / 数量 / 播放与退出说明）
 */

#ifndef VIDEO_PAGE_H
#define VIDEO_PAGE_H

#include "home_screen.h"
#include "video_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 单张视频卡片里需要在事件层更新的控件 */
typedef struct {
    lv_obj_t *card;
    lv_obj_t *poster;
    lv_obj_t *thumb_layer;      /* 缩略图专用层，保证图片不会盖住角标 */
    lv_obj_t *placeholder;      /* 没有缩略图时的胶片图标 */
    lv_obj_t *play_badge;       /* 海报中央的播放圆钮 */
    lv_obj_t *duration_box;
    lv_obj_t *duration_label;
    lv_obj_t *name;
    lv_obj_t *meta;
} video_tile_ui_t;

typedef struct {
    uint32_t accent;            /* 主题色，取自主页视频图标 */

    lv_obj_t *screen;
    lv_obj_t *header;           /* 顶部标题条，播放时整体隐藏 */
    lv_obj_t *back_btn;
    lv_obj_t *scan_btn;
    lv_obj_t *scan_label;
    lv_obj_t *prev_btn;
    lv_obj_t *page_label;
    lv_obj_t *next_btn;

    lv_obj_t *grid;
    lv_obj_t *empty_box;
    lv_obj_t *hint_label;

    /* 底部播放进度条（OSD）：播放时显示，其余时间隐藏 */
    lv_obj_t *osd;
    lv_obj_t *osd_bar;
    lv_obj_t *osd_pos;
    lv_obj_t *osd_dur;
} video_page_ui_t;

/**
 * 创建视频页（供主页 app_def_t.create 调用）
 */
lv_obj_t *video_page_create(const app_def_t *app);

/**
 * 绑定控件事件、启动扫描与状态刷新定时器
 * 必须在所有控件创建完成之后调用
 */
void video_page_event_init(const video_page_ui_t *ui);

/**
 * 在网格里创建一张视频卡片
 * @param grid 网格容器
 * @param item 视频条目
 * @param slot 0~7 的格子序号
 * @param out  输出卡片内部控件指针，供事件层更新
 */
void video_page_ui_add_tile(lv_obj_t *grid, const video_item_t *item, int slot,
                            video_tile_ui_t *out);

#ifdef __cplusplus
}
#endif

#endif /* VIDEO_PAGE_H */
