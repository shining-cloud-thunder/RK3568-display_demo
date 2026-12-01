/**
 * @file video_page.c
 * @brief 视频页布局：顶部条 + 4x2 海报网格 + 空状态
 *
 * 本文件只负责创建控件；扫描、播放、长按退出和状态刷新都在 video_page_event.c。
 */

#include "../include/video_page.h"
#include "../include/ui_fonts.h"

#include <string.h>

#define SCREEN_W 1024
#define SCREEN_H 600

#define HEADER_H 72
#define GRID_GAP 16
#define TILE_W   232
#define TILE_H   216
#define POSTER_W 216
#define POSTER_H 122
#define COLS     4

#define COLOR_BG       0x0f1115
#define COLOR_CARD     0x1b1f26
#define COLOR_PRESSED  0x232a33
#define COLOR_POSTER   0x1e2431
#define COLOR_MUTED    0x8d939b
#define COLOR_DIM      0x6c727a
#define COLOR_NAME     0xe6e8ea

/* ------------------------------ 小工具 ------------------------------ */

static lv_obj_t *create_back_btn(lv_obj_t *parent)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 56, 56);
    lv_obj_align(btn, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *arrow = lv_label_create(btn);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    return btn;
}

static lv_obj_t *create_page_btn(lv_obj_t *parent, const char *symbol,
                                 lv_align_t align, lv_coord_t x_ofs)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 48, 40);
    lv_obj_align(btn, align, x_ofs, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);

    return btn;
}

/* ------------------------------ 顶部栏 ------------------------------ */

static void create_header(lv_obj_t *scr, const app_def_t *app, video_page_ui_t *ui)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCREEN_W, HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    ui->back_btn = create_back_btn(bar);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 右侧：扫描 + 翻页，从右往左依次排开 */
    lv_obj_t *scan = lv_btn_create(bar);
    lv_obj_remove_style_all(scan);
    lv_obj_set_size(scan, 96, 36);
    lv_obj_align(scan, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_style_bg_color(scan, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(scan, LV_OPA_20, 0);
    lv_obj_set_style_radius(scan, 10, 0);
    lv_obj_set_style_bg_opa(scan, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(scan, 0, 0);

    lv_obj_t *scan_label = lv_label_create(scan);
    lv_label_set_text(scan_label, "扫描");
    lv_obj_set_style_text_font(scan_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(scan_label, lv_color_white(), 0);
    lv_obj_center(scan_label);

    ui->next_btn = create_page_btn(bar, LV_SYMBOL_RIGHT, LV_ALIGN_RIGHT_MID, -128);

    lv_obj_t *page_label = lv_label_create(bar);
    lv_label_set_text(page_label, "1 / 1");
    lv_obj_set_style_text_font(page_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(page_label, lv_color_white(), 0);
    lv_obj_align(page_label, LV_ALIGN_RIGHT_MID, -180, 0);

    ui->prev_btn = create_page_btn(bar, LV_SYMBOL_LEFT, LV_ALIGN_RIGHT_MID, -236);

    ui->scan_btn = scan;
    ui->scan_label = scan_label;
    ui->page_label = page_label;
    ui->header = bar;
}

/* ------------------------------ 播放进度条 ------------------------------ */

/*
 * 播放时的底部 OSD：视频渲染在它上面，这一条始终由 LVGL 绘制。
 * 高度与 video_service 里的 VIDEO_OSD_HEIGHT 保持一致。
 */
static void create_osd(lv_obj_t *scr, video_page_ui_t *ui)
{
    lv_obj_t *osd = lv_obj_create(scr);
    lv_obj_remove_style_all(osd);
    lv_obj_set_pos(osd, 0, SCREEN_H - VIDEO_OSD_HEIGHT);
    lv_obj_set_size(osd, SCREEN_W, VIDEO_OSD_HEIGHT);
    lv_obj_set_style_bg_color(osd, lv_color_hex(0x0b0d11), 0);
    lv_obj_set_style_bg_opa(osd, LV_OPA_COVER, 0);
    lv_obj_clear_flag(osd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(osd, LV_OBJ_FLAG_CLICKABLE);

    /*
     * 布局避开屏幕最下方约 30px：LVGL 的 FPS/内存监视器固定在左下和右下，
     * 所以把时间与进度条都放在 OSD 的上半部分。
     */
    lv_obj_t *pos = lv_label_create(osd);
    lv_label_set_text(pos, "00:00");
    lv_obj_set_style_text_font(pos, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(pos, lv_color_hex(COLOR_NAME), 0);
    lv_obj_align(pos, LV_ALIGN_TOP_LEFT, 24, 4);

    lv_obj_t *dur = lv_label_create(osd);
    lv_label_set_text(dur, "--:--");
    lv_obj_set_style_text_font(dur, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(dur, lv_color_hex(COLOR_MUTED), 0);
    lv_obj_align(dur, LV_ALIGN_TOP_RIGHT, -24, 4);

    lv_obj_t *bar = lv_bar_create(osd);
    lv_obj_set_size(bar, 780, 8);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 8);
    lv_bar_set_range(bar, 0, 1000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x2a2f36), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(ui->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);

    lv_obj_add_flag(osd, LV_OBJ_FLAG_HIDDEN);

    ui->osd = osd;
    ui->osd_bar = bar;
    ui->osd_pos = pos;
    ui->osd_dur = dur;
}

/* ------------------------------ 视频卡片 ------------------------------ */

void video_page_ui_add_tile(lv_obj_t *grid, const video_item_t *item, int slot,
                            video_tile_ui_t *out)
{
    memset(out, 0, sizeof(*out));

    int x = (slot % COLS) * (TILE_W + GRID_GAP);
    int y = (slot / COLS) * (TILE_H + GRID_GAP);

    lv_obj_t *card = lv_obj_create(grid);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, TILE_W, TILE_H);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COLOR_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 0, 0);

    /* 海报区：固定 16:9，点击事件透传给整张卡片 */
    lv_obj_t *poster = lv_obj_create(card);
    lv_obj_remove_style_all(poster);
    lv_obj_set_pos(poster, 8, 8);
    lv_obj_set_size(poster, POSTER_W, POSTER_H);
    lv_obj_clear_flag(poster, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(poster, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(poster, lv_color_hex(COLOR_POSTER), 0);
    lv_obj_set_style_bg_opa(poster, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(poster, 12, 0);

    /* 缩略图单独一层：后补的图片不会盖住播放钮和时长角标 */
    lv_obj_t *thumb_layer = lv_obj_create(poster);
    lv_obj_remove_style_all(thumb_layer);
    lv_obj_set_pos(thumb_layer, 0, 0);
    lv_obj_set_size(thumb_layer, POSTER_W, POSTER_H);
    lv_obj_clear_flag(thumb_layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(thumb_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(thumb_layer, LV_OPA_TRANSP, 0);

    lv_obj_t *placeholder = lv_label_create(thumb_layer);
    lv_label_set_text(placeholder, LV_SYMBOL_VIDEO);
    lv_obj_set_style_text_font(placeholder, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(placeholder, lv_color_hex(0x4a515c), 0);
    lv_obj_center(placeholder);

    /* 播放圆钮 */
    lv_obj_t *play_badge = lv_obj_create(poster);
    lv_obj_remove_style_all(play_badge);
    lv_obj_set_size(play_badge, 36, 36);
    lv_obj_align(play_badge, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(play_badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(play_badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(play_badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(play_badge, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(play_badge, LV_OPA_20, 0);

    lv_obj_t *play_icon = lv_label_create(play_badge);
    lv_label_set_text(play_icon, LV_SYMBOL_PLAY);
    lv_obj_set_style_text_font(play_icon, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(play_icon, lv_color_white(), 0);
    lv_obj_center(play_icon);

    /* 右下角时长角标 */
    lv_obj_t *dur_box = lv_obj_create(poster);
    lv_obj_remove_style_all(dur_box);
    lv_obj_set_size(dur_box, 56, 20);
    lv_obj_align(dur_box, LV_ALIGN_BOTTOM_RIGHT, -8, -8);
    lv_obj_clear_flag(dur_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(dur_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(dur_box, 6, 0);
    lv_obj_set_style_bg_color(dur_box, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dur_box, LV_OPA_50, 0);

    lv_obj_t *dur_label = lv_label_create(dur_box);
    lv_label_set_text(dur_label, "--:--");
    lv_obj_set_style_text_font(dur_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(dur_label, lv_color_white(), 0);
    lv_obj_center(dur_label);

    /* 文件名：动态内容用 Montserrat，过长显示省略号 */
    lv_obj_t *name = lv_label_create(card);
    lv_obj_set_pos(name, 8, 146);
    lv_obj_set_width(name, POSTER_W);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_label_set_text(name, item->name);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(COLOR_NAME), 0);

    /* 元信息：分辨率 | 时长 */
    lv_obj_t *meta = lv_label_create(card);
    lv_obj_set_pos(meta, 8, 170);
    lv_obj_set_width(meta, POSTER_W);
    lv_label_set_long_mode(meta, LV_LABEL_LONG_DOT);
    lv_label_set_text(meta, "--");
    lv_obj_set_style_text_font(meta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(meta, lv_color_hex(COLOR_MUTED), 0);

    out->card = card;
    out->poster = poster;
    out->thumb_layer = thumb_layer;
    out->placeholder = placeholder;
    out->play_badge = play_badge;
    out->duration_box = dur_box;
    out->duration_label = dur_label;
    out->name = name;
    out->meta = meta;
}

/* ------------------------------ 页面构建 ------------------------------ */

lv_obj_t *video_page_create(const app_def_t *app)
{
    video_page_ui_t ui;
    memset(&ui, 0, sizeof(ui));
    ui.accent = (app != NULL) ? app->color : 0x5c6bc0;

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_size(scr, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui.screen = scr;

    create_header(scr, app, &ui);

    /* 4x2 网格：紧贴标题条下方排布，不再留顶部空白 */
    const int grid_w = COLS * TILE_W + (COLS - 1) * GRID_GAP;
    const int grid_h = 2 * TILE_H + GRID_GAP;

    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, grid_w, grid_h);
    lv_obj_set_pos(grid, (SCREEN_W - grid_w) / 2, HEADER_H + 16);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    ui.grid = grid;

    /* 空目录提示 */
    lv_obj_t *empty = lv_obj_create(scr);
    lv_obj_remove_style_all(empty);
    lv_obj_set_size(empty, 460, 280);
    lv_obj_align(empty, LV_ALIGN_CENTER, 0, 24);
    lv_obj_clear_flag(empty, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(empty, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(empty, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(empty, 12, 0);

    lv_obj_t *empty_icon = lv_label_create(empty);
    lv_label_set_text(empty_icon, LV_SYMBOL_VIDEO);
    lv_obj_set_style_text_font(empty_icon, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(empty_icon, lv_color_hex(0x4a515c), 0);

    lv_obj_t *empty_title = lv_label_create(empty);
    lv_label_set_text(empty_title, "还没有视频");
    lv_obj_set_style_text_font(empty_title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(empty_title, lv_color_white(), 0);

    lv_obj_t *empty_hint = lv_label_create(empty);
    lv_label_set_text(empty_hint, "把视频文件放到 user_mp4/ 目录");
    lv_obj_set_style_text_font(empty_hint, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(empty_hint, lv_color_hex(COLOR_MUTED), 0);

    lv_obj_t *empty_tip = lv_label_create(empty);
    lv_label_set_text(empty_tip, "点右上角扫描");
    lv_obj_set_style_text_font(empty_tip, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(empty_tip, lv_color_hex(COLOR_DIM), 0);

    lv_obj_add_flag(empty, LV_OBJ_FLAG_HIDDEN);
    ui.empty_box = empty;

    /* 底部提示：目录、数量、播放和退出方式 */
    lv_obj_t *hint = lv_label_create(scr);
    lv_obj_set_pos(hint, 24, 552);
    lv_obj_set_width(hint, grid_w);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_DOT);
    lv_label_set_text(hint, "");
    lv_obj_set_style_text_font(hint, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(COLOR_DIM), 0);
    ui.hint_label = hint;

    create_osd(scr, &ui);

    video_page_event_init(&ui);

    return scr;
}
