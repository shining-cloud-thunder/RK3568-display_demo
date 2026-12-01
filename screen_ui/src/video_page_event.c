/**
 * @file video_page_event.c
 * @brief 视频页事件：网格刷新、缩略图回填、全屏播放、长按退出与显示恢复
 *
 * 播放期间的处理要点：
 *   - kmssink 输出在 DRM overlay plane 上，LVGL 画的任何东西都会被视频盖住，
 *     所以播放时不做任何浮层 UI，只保留一个透明可点击的全屏层用来接长按；
 *   - 挂起 fbdev_flush 后继续跑 lv_timer_handler，输入照常处理，但不再写 framebuffer；
 *   - 播放结束先重新初始化 fbdev（重新 mmap + 刷新几何），再恢复刷新并整屏重绘。
 */

#include "../include/video_page.h"
#include "../include/ui_fonts.h"
#include "../include/ui_image.h"
#include "lv_drivers/display/fbdev.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAX_TILES 8
#define SCREEN_W  1024
#define SCREEN_H  600

#define COLOR_MUTED 0x8d939b
#define COLOR_DIM   0x6c727a
#define COLOR_ERROR 0xe74c3c

static video_page_ui_t s_ui;

static lv_timer_t *s_timer;
static lv_timer_t *s_long_timer;
static lv_timer_t *s_restore_timer;
static lv_timer_t *s_toast_timer;

static lv_obj_t *s_overlay;
static bool s_suspended;
static bool s_pressed;
static bool s_toast_active;

static int s_page;
static int s_last_list_version = -1;
static bool s_last_scanning;
static int s_tile_count;
static int s_tile_index[MAX_TILES];
static video_tile_ui_t s_tiles[MAX_TILES];
static char s_tile_meta[MAX_TILES][48];
static bool s_tile_thumb[MAX_TILES];

static uint32_t s_last_click;
static int s_restore_tries;
static char s_footer_text[192];
static int s_osd_last_pos = -1;
static int s_osd_last_dur = -1;

static void rebuild_grid(void);
static void refresh_tiles(void);
static void update_footer(void);
static void on_playback_finished(void);
static void restore_timer_cb(lv_timer_t *t);
static void show_toast(const char *msg);
static void destroy_overlay(void);
static void create_overlay(void);
static void overlay_pressed_cb(lv_event_t *e);
static void overlay_released_cb(lv_event_t *e);
static void tile_clicked_cb(lv_event_t *e);

/* ------------------------------ 小工具 ------------------------------ */

static void format_time(char *buf, size_t size, int sec)
{
    if(sec <= 0) {
        snprintf(buf, size, "--:--");
        return;
    }

    if(sec >= 3600) {
        snprintf(buf, size, "%d:%02d:%02d", sec / 3600, (sec % 3600) / 60, sec % 60);
    }
    else {
        snprintf(buf, size, "%02d:%02d", sec / 60, sec % 60);
    }
}

/* ------------------------------ 播放进度条 ------------------------------ */

/* 播放时把列表内容整体藏起来，只留底部 OSD，避免侧边露出卡片 */
static void osd_page_hidden(bool hidden)
{
    lv_obj_t *objs[] = { s_ui.header, s_ui.grid, s_ui.hint_label };

    for(size_t i = 0; i < sizeof(objs) / sizeof(objs[0]); i++) {
        if(objs[i] == NULL) {
            continue;
        }
        if(hidden) {
            lv_obj_add_flag(objs[i], LV_OBJ_FLAG_HIDDEN);
        }
        else {
            lv_obj_clear_flag(objs[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void osd_show(void)
{
    osd_page_hidden(true);

    if(s_ui.empty_box != NULL) {
        lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }
    if(s_ui.osd == NULL) {
        return;
    }

    lv_obj_clear_flag(s_ui.osd, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_ui.osd_bar, 0, LV_ANIM_OFF);
    lv_label_set_text(s_ui.osd_pos, "00:00");
    lv_label_set_text(s_ui.osd_dur, "--:--");
    s_osd_last_pos = 0;
    s_osd_last_dur = -1;

    lv_obj_invalidate(s_ui.screen);
}

static void osd_hide(void)
{
    if(s_ui.osd != NULL) {
        lv_obj_add_flag(s_ui.osd, LV_OBJ_FLAG_HIDDEN);
    }

    osd_page_hidden(false);

    /* 播放期间可能刚扫完目录，恢复时按最新快照决定空提示 */
    video_snapshot_t snap;
    if(s_ui.empty_box != NULL && video_service_get_snapshot(&snap)) {
        if(snap.count == 0 && !snap.scanning) {
            lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        }
        else {
            lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        }
    }

    s_osd_last_pos = -1;
    s_osd_last_dur = -1;
}

static void osd_update(void)
{
    int pos = 0;
    int dur = 0;
    int pct = 0;

    if(s_ui.osd_bar == NULL || !video_service_progress(&pos, &dur, &pct)) {
        return;
    }

    lv_bar_set_value(s_ui.osd_bar, pct * 10, LV_ANIM_OFF);

    char buf[16];
    if(pos != s_osd_last_pos) {
        s_osd_last_pos = pos;
        format_time(buf, sizeof(buf), pos);
        lv_label_set_text(s_ui.osd_pos, buf);
    }
    if(dur != s_osd_last_dur) {
        s_osd_last_dur = dur;
        format_time(buf, sizeof(buf), dur);
        lv_label_set_text(s_ui.osd_dur, buf);
    }
}

/* ------------------------------ 底部提示 ------------------------------ */

static void update_footer(void)
{
    if(s_toast_active) {
        return;     /* 错误提示优先，4 秒后再恢复常驻文案 */
    }

    video_snapshot_t snap;
    if(!video_service_get_snapshot(&snap)) {
        return;
    }

    char text[192];
    if(snap.count == 0 && snap.scanning) {
        snprintf(text, sizeof(text), "正在扫描 %s …", VIDEO_DIR);
    }
    else {
        snprintf(text, sizeof(text),
                 "%s · %d 个视频 · 点击卡片播放 · 播放中长按画面退出",
                 VIDEO_DIR, snap.count);
    }

    if(strcmp(text, s_footer_text) != 0) {
        snprintf(s_footer_text, sizeof(s_footer_text), "%s", text);
        lv_label_set_text(s_ui.hint_label, text);
        lv_obj_set_style_text_color(s_ui.hint_label, lv_color_hex(COLOR_DIM), 0);
    }
}

static void toast_timer_cb(lv_timer_t *t)
{
    lv_timer_del(t);
    s_toast_timer = NULL;
    s_toast_active = false;
    s_footer_text[0] = '\0';
    update_footer();
}

static void show_toast(const char *msg)
{
    if(msg == NULL || msg[0] == '\0' || s_ui.hint_label == NULL) {
        return;
    }

    lv_label_set_text(s_ui.hint_label, msg);
    lv_obj_set_style_text_color(s_ui.hint_label, lv_color_hex(COLOR_ERROR), 0);
    s_toast_active = true;

    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    s_toast_timer = lv_timer_create(toast_timer_cb, 4000, NULL);
}

/* ------------------------------ 网格 ------------------------------ */

static void refresh_tiles(void)
{
    for(int i = 0; i < s_tile_count; i++) {
        video_item_t item;
        if(!video_service_get_item(s_tile_index[i], &item)) {
            continue;
        }

        char dur[16];
        char meta[48];

        if(item.meta_ready) {
            format_time(dur, sizeof(dur), item.duration_sec);
            lv_label_set_text(s_tiles[i].duration_label, dur);

            if(item.width > 0 && item.height > 0) {
                snprintf(meta, sizeof(meta), "%dx%d | %s", item.width, item.height, dur);
            }
            else {
                snprintf(meta, sizeof(meta), "%s", dur);
            }
        }
        else {
            snprintf(meta, sizeof(meta), "--");
        }

        if(strcmp(meta, s_tile_meta[i]) != 0) {
            snprintf(s_tile_meta[i], sizeof(s_tile_meta[i]), "%s", meta);
            lv_label_set_text(s_tiles[i].meta, meta);
        }

        /* 缩略图是后台线程生成的，就绪后由主线程补进卡片 */
        if(item.thumb_ready && !s_tile_thumb[i] && s_tiles[i].thumb_layer != NULL) {
            char lv_path[VIDEO_PATH_MAX + 8];
            if(ui_image_resolve(item.thumb, lv_path, sizeof(lv_path))) {
                lv_obj_t *img = lv_img_create(s_tiles[i].thumb_layer);
                lv_img_set_src(img, lv_path);
                lv_obj_center(img);
                lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);

                if(s_tiles[i].placeholder != NULL) {
                    lv_obj_add_flag(s_tiles[i].placeholder, LV_OBJ_FLAG_HIDDEN);
                }
                s_tile_thumb[i] = true;
            }
        }
    }
}

static void rebuild_grid(void)
{
    lv_obj_clean(s_ui.grid);

    memset(s_tiles, 0, sizeof(s_tiles));
    memset(s_tile_index, 0, sizeof(s_tile_index));
    memset(s_tile_meta, 0, sizeof(s_tile_meta));
    memset(s_tile_thumb, 0, sizeof(s_tile_thumb));
    s_tile_count = 0;

    video_snapshot_t snap;
    if(!video_service_get_snapshot(&snap)) {
        return;
    }

    int pages = (snap.count + MAX_TILES - 1) / MAX_TILES;
    if(pages < 1) {
        pages = 1;
    }
    if(s_page >= pages) {
        s_page = pages - 1;
    }
    if(s_page < 0) {
        s_page = 0;
    }

    int start = s_page * MAX_TILES;
    for(int slot = 0; slot < MAX_TILES && start + slot < snap.count; slot++) {
        video_item_t item;
        if(!video_service_get_item(start + slot, &item)) {
            break;
        }

        video_page_ui_add_tile(s_ui.grid, &item, slot, &s_tiles[slot]);
        lv_obj_add_event_cb(s_tiles[slot].card, tile_clicked_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(start + slot));

        s_tile_index[slot] = start + slot;
        s_tile_count++;
    }

    char buf[32];
    snprintf(buf, sizeof(buf), "%d / %d", s_page + 1, pages);
    lv_label_set_text(s_ui.page_label, buf);

    if(pages > 1) {
        lv_obj_clear_flag(s_ui.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.page_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.next_btn, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ui.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.page_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.next_btn, LV_OBJ_FLAG_HIDDEN);
    }

    if(snap.count == 0 && !snap.scanning) {
        lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }

    refresh_tiles();
}

/* ------------------------------ 播放层 ------------------------------ */

static void create_overlay(void)
{
    if(s_overlay != NULL) {
        return;
    }

    /*
     * 播放时这个层只负责接长按手势，不能挡住底部 OSD：
     * 背景保持全透明，界面照常刷新进度条。
     */
    lv_obj_t *ov = lv_obj_create(s_ui.screen);
    lv_obj_remove_style_all(ov);
    lv_obj_set_pos(ov, 0, 0);
    lv_obj_set_size(ov, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_opa(ov, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_add_event_cb(ov, overlay_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ov, overlay_released_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(ov, overlay_released_cb, LV_EVENT_PRESS_LOST, NULL);

    lv_obj_move_foreground(ov);
    s_overlay = ov;
}

static void destroy_overlay(void)
{
    if(s_overlay != NULL) {
        lv_obj_del(s_overlay);
        s_overlay = NULL;
    }
}

static void long_timer_cb(lv_timer_t *t)
{
    lv_timer_del(t);
    s_long_timer = NULL;

    if(s_pressed) {
        s_pressed = false;
        video_service_stop();
    }
}

static void overlay_pressed_cb(lv_event_t *e)
{
    (void)e;

    s_pressed = true;
    if(s_long_timer == NULL) {
        /* 700ms 长按才退出，避免手持误触 */
        s_long_timer = lv_timer_create(long_timer_cb, 700, NULL);
    }
}

static void overlay_released_cb(lv_event_t *e)
{
    (void)e;

    s_pressed = false;
    if(s_long_timer != NULL) {
        lv_timer_del(s_long_timer);
        s_long_timer = NULL;
    }
}

/* ------------------------------ 播放结束恢复 ------------------------------ */

static void finish_restore(void)
{
    if(s_restore_timer != NULL) {
        lv_timer_del(s_restore_timer);
        s_restore_timer = NULL;
    }

    s_suspended = false;
    fbdev_set_suspended(false);
    destroy_overlay();
    osd_hide();
    lv_obj_invalidate(lv_scr_act());
}

static void on_playback_finished(void)
{
    if(s_long_timer != NULL) {
        lv_timer_del(s_long_timer);
        s_long_timer = NULL;
    }
    s_pressed = false;

    /*
     * 不重新 mmap：4.19 BSP 里 private->fbdev_bo 会被 kmssink 覆盖，
     * 新 mmap 必然失败。这里只把 CRTC 切回 fbdev 自己的 fb，
     * 然后继续用启动时建立的映射重绘。
     */
    if(fbdev_restore_screen()) {
        finish_restore();
        return;
    }

    if(s_restore_timer == NULL) {
        s_restore_tries = 0;
        s_restore_timer = lv_timer_create(restore_timer_cb, 150, NULL);
    }
}

static void restore_timer_cb(lv_timer_t *t)
{
    s_restore_tries++;

    if(fbdev_restore_screen() || s_restore_tries >= 10) {
        if(s_restore_tries >= 10) {
            fprintf(stderr, "[video] crtc restore failed after %d tries\n", s_restore_tries);
            show_toast("显示恢复失败，请重启设备");
        }
        else {
            fprintf(stderr, "[video] crtc restored after %d tries\n", s_restore_tries);
        }
        lv_timer_del(t);
        s_restore_timer = NULL;
        finish_restore();
    }
}

/* ------------------------------ 卡片点击 ------------------------------ */

static void play_index(int idx)
{
    create_overlay();

    /*
     * 先把屏刷黑，视频出现前侧边不会露出旧页面；
     * 播放期间不再挂起 flush，底部进度条要靠 LVGL 持续刷新。
     */
    fbdev_clear();

    if(!video_service_play(idx)) {
        destroy_overlay();
        show_toast(video_service_last_error());
        lv_obj_invalidate(s_ui.screen);
        return;
    }

    osd_show();
}

static void tile_clicked_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);

    uint32_t tick = lv_tick_get();
    if(tick - s_last_click < 800) {
        return;     /* 触摸屏连点防抖 */
    }
    s_last_click = tick;

    if(video_service_is_playing() || s_suspended) {
        return;
    }

    play_index(idx);
}

/* ------------------------------ 顶部栏事件 ------------------------------ */

static void back_cb(lv_event_t *e)
{
    (void)e;
    home_screen_close_app(s_ui.screen);
}

static void scan_cb(lv_event_t *e)
{
    (void)e;
    video_service_scan();
}

static void prev_cb(lv_event_t *e)
{
    (void)e;
    if(s_page > 0) {
        s_page--;
        rebuild_grid();
    }
}

static void next_cb(lv_event_t *e)
{
    (void)e;

    video_snapshot_t snap;
    if(!video_service_get_snapshot(&snap)) {
        return;
    }

    int pages = (snap.count + MAX_TILES - 1) / MAX_TILES;
    if(pages < 1) {
        pages = 1;
    }

    if(s_page + 1 < pages) {
        s_page++;
        rebuild_grid();
    }
}

/* ------------------------------ 定时刷新 ------------------------------ */

static void timer_cb(lv_timer_t *t)
{
    (void)t;

    if(video_service_is_playing()) {
        if(video_service_poll()) {
            on_playback_finished();
        }
        else {
            /* 播放期间只刷底部进度条，避免整页重绘 */
            osd_update();
            return;
        }
    }

    const char *err = video_service_last_error();
    if(err != NULL && err[0] != '\0') {
        show_toast(err);
        video_service_clear_error();
    }

    video_snapshot_t snap;
    if(!video_service_get_snapshot(&snap)) {
        return;
    }

    bool need_rebuild = false;

    if(snap.list_version != s_last_list_version) {
        s_last_list_version = snap.list_version;
        s_page = 0;
        need_rebuild = true;
    }

    /* 扫描开始/结束时也要重建：空目录提示和“扫描中”状态依赖它 */
    if(snap.scanning != s_last_scanning) {
        s_last_scanning = snap.scanning;
        need_rebuild = true;
    }

    if(need_rebuild) {
        rebuild_grid();
    }

    lv_label_set_text(s_ui.scan_label, snap.scanning ? "扫描中" : "扫描");

    update_footer();
    refresh_tiles();
}

/* ------------------------------ 页面销毁 / 初始化 ------------------------------ */

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    if(s_long_timer != NULL) {
        lv_timer_del(s_long_timer);
        s_long_timer = NULL;
    }
    if(s_restore_timer != NULL) {
        lv_timer_del(s_restore_timer);
        s_restore_timer = NULL;
    }
    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }

    if(video_service_is_playing()) {
        video_service_stop();
    }
    video_service_shutdown();

    if(s_suspended) {
        /* 页面被销毁时不再重新 mmap，只把 CRTC 切回 fbdev 自己的 fb */
        (void)fbdev_restore_screen();
        fbdev_set_suspended(false);
        s_suspended = false;
    }

    s_overlay = NULL;   /* 随页面一起被删除 */
    s_pressed = false;
    s_toast_active = false;
    s_footer_text[0] = '\0';
    s_osd_last_pos = -1;
    s_osd_last_dur = -1;

    memset(&s_ui, 0, sizeof(s_ui));
    memset(s_tiles, 0, sizeof(s_tiles));
    memset(s_tile_index, 0, sizeof(s_tile_index));
    memset(s_tile_meta, 0, sizeof(s_tile_meta));
    memset(s_tile_thumb, 0, sizeof(s_tile_thumb));
    s_tile_count = 0;
    s_last_list_version = -1;
}

void video_page_event_init(const video_page_ui_t *ui)
{
    s_ui = *ui;

    s_page = 0;
    s_last_list_version = -1;
    s_last_scanning = false;
    s_tile_count = 0;
    s_overlay = NULL;
    s_suspended = false;
    s_pressed = false;
    s_toast_active = false;
    s_last_click = 0;
    s_restore_tries = 0;
    s_footer_text[0] = '\0';
    s_osd_last_pos = -1;
    s_osd_last_dur = -1;

    memset(s_tiles, 0, sizeof(s_tiles));
    memset(s_tile_index, 0, sizeof(s_tile_index));
    memset(s_tile_meta, 0, sizeof(s_tile_meta));
    memset(s_tile_thumb, 0, sizeof(s_tile_thumb));

    lv_obj_add_event_cb(s_ui.back_btn, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.scan_btn, scan_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.prev_btn, prev_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.next_btn, next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    video_service_init();
    video_service_scan();

    update_footer();
    s_timer = lv_timer_create(timer_cb, 300, NULL);
}
