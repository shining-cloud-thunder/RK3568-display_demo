/**
 * @file music_page.c
 * @brief 音乐页布局：顶部栏 + 左侧播放器 + 右侧播放列表
 *
 * 本文件只负责创建控件；扫描、播放控制和状态刷新都在 music_page_event.c。
 */

#include "../include/music_page.h"
#include "../include/music_service.h"
#include "../include/ui_fonts.h"

#include <string.h>

#define HEADER_H 72

#define PAGE_BG   0x0f1115
#define CARD_BG   0x1b1f26
#define FIELD_BG  0x232830
#define MUTED     0x8d939b
#define DIM       0x6c727a

/* ------------------------------ 小工具 ------------------------------ */

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int w, int h, int pad)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 16, 0);
    lv_obj_set_style_pad_all(o, pad, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

/*
 * 创建一个圆形/圆角图标按钮
 * out_label 非空时返回按钮内部的图标 label，便于后续改图标
 */
static lv_obj_t *make_icon_button(lv_obj_t *parent, const char *symbol, int size,
                                  const lv_font_t *font, uint32_t color,
                                  uint32_t bg_color, lv_opa_t bg_opa, bool circle,
                                  lv_obj_t **out_label)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, size, size);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_color), 0);
    lv_obj_set_style_bg_opa(btn, bg_opa, 0);
    lv_obj_set_style_radius(btn, circle ? LV_RADIUS_CIRCLE : 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *label = make_label(btn, symbol, font, color);
    lv_obj_center(label);

    if(out_label != NULL) {
        *out_label = label;
    }
    return btn;
}

/* ------------------------------ 顶部栏 ------------------------------ */

static void create_header(lv_obj_t *scr, const app_def_t *app, music_page_ui_t *ui)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, lv_pct(100), HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *back = lv_btn_create(bar);
    lv_obj_set_size(back, 56, 56);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(back, 0, 0);

    lv_obj_t *arrow = make_label(back, LV_SYMBOL_LEFT, &lv_font_montserrat_24, 0xffffff);
    lv_obj_center(arrow);

    lv_obj_t *title = make_label(bar, app->name, &SourceHanSansCN_Medium_24, 0xffffff);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    lv_obj_t *scan = lv_btn_create(bar);
    lv_obj_remove_style_all(scan);
    lv_obj_set_size(scan, 96, 36);
    lv_obj_align(scan, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_style_bg_color(scan, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(scan, LV_OPA_20, 0);
    lv_obj_set_style_radius(scan, 10, 0);
    lv_obj_set_style_bg_opa(scan, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(scan, 0, 0);

    lv_obj_t *scan_label = make_label(scan, "扫描", &SourceHanSansCN_Medium_14, 0xffffff);
    lv_obj_center(scan_label);

    ui->back_btn = back;
    ui->scan_btn = scan;
    ui->scan_label = scan_label;
}

/* ------------------------------ 左侧播放器 ------------------------------ */

static void create_player(lv_obj_t *scr, music_page_ui_t *ui)
{
    lv_obj_t *player = make_card(scr, 16, 88, 344, 496, 20);

    /* 封面占位：统一用音乐符号，后续可替换成同名 png/sjpg */
    ui->cover = lv_obj_create(player);
    lv_obj_remove_style_all(ui->cover);
    lv_obj_set_size(ui->cover, 220, 220);
    lv_obj_align(ui->cover, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(ui->cover, lv_color_hex(FIELD_BG), 0);
    lv_obj_set_style_bg_opa(ui->cover, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui->cover, 16, 0);
    lv_obj_set_style_border_width(ui->cover, 1, 0);
    lv_obj_set_style_border_color(ui->cover, lv_color_hex(ui->accent), 0);
    lv_obj_set_style_border_opa(ui->cover, LV_OPA_40, 0);
    lv_obj_clear_flag(ui->cover, LV_OBJ_FLAG_SCROLLABLE);

    ui->cover_icon = make_label(ui->cover, LV_SYMBOL_AUDIO, &lv_font_montserrat_48, ui->accent);
    lv_obj_center(ui->cover_icon);

    /* 歌名用 16px：24px 中文字库只覆盖固定文案，动态歌名会大量缺字 */
    ui->title = make_label(player, "未选择歌曲", &SourceHanSansCN_Medium_16, 0xffffff);
    lv_obj_set_width(ui->title, 304);
    lv_label_set_long_mode(ui->title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(ui->title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(ui->title, ui->cover, LV_ALIGN_OUT_BOTTOM_MID, 0, 14);

    ui->artist = make_label(player, "从右侧列表选择歌曲", &SourceHanSansCN_Medium_16, MUTED);
    lv_obj_set_width(ui->artist, 304);
    lv_label_set_long_mode(ui->artist, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(ui->artist, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(ui->artist, ui->title, LV_ALIGN_OUT_BOTTOM_MID, 0, 4);

    /*
     * 状态/错误提示放在歌手上方和进度条之间。
     * 不要贴卡片底部：lv_conf 里开启了内存监控，左下角会被监控文字盖住。
     */
    ui->status_label = make_label(player, "", &SourceHanSansCN_Medium_16, MUTED);
    lv_obj_set_width(ui->status_label, 304);
    lv_label_set_long_mode(ui->status_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(ui->status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(ui->status_label, ui->artist, LV_ALIGN_OUT_BOTTOM_MID, 0, 2);

    /* 进度条：内部按 0-1000 映射，便于做无浮点的时间比例 */
    ui->progress = lv_slider_create(player);
    lv_obj_set_size(ui->progress, 304, 12);
    lv_obj_align_to(ui->progress, ui->status_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);
    lv_slider_set_range(ui->progress, 0, 1000);
    lv_slider_set_value(ui->progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(ui->progress, lv_color_hex(0x2a2f36), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui->progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(ui->progress, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->progress, lv_color_hex(ui->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ui->progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(ui->progress, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(ui->progress, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(ui->progress, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(ui->progress, 0, LV_PART_KNOB);
    lv_obj_set_style_width(ui->progress, 14, LV_PART_KNOB);
    lv_obj_set_style_height(ui->progress, 14, LV_PART_KNOB);
    lv_obj_set_style_outline_width(ui->progress, 0, LV_STATE_FOCUSED);

    lv_obj_t *time_row = lv_obj_create(player);
    lv_obj_remove_style_all(time_row);
    lv_obj_set_size(time_row, 304, 18);
    lv_obj_clear_flag(time_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align_to(time_row, ui->progress, LV_ALIGN_OUT_BOTTOM_MID, 0, 4);

    ui->time_cur = make_label(time_row, "00:00", &SourceHanSansCN_Medium_14, DIM);
    lv_obj_align(ui->time_cur, LV_ALIGN_LEFT_MID, 0, 0);

    ui->time_total = make_label(time_row, "00:00", &SourceHanSansCN_Medium_14, DIM);
    lv_obj_align(ui->time_total, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 控制区：循环 / 上一首 / 播放 / 下一首 / 随机 */
    lv_obj_t *controls = lv_obj_create(player);
    lv_obj_remove_style_all(controls);
    lv_obj_set_size(controls, 304, 64);
    lv_obj_clear_flag(controls, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(controls, 6, 0);
    lv_obj_align_to(controls, time_row, LV_ALIGN_OUT_BOTTOM_MID, 0, 6);

    ui->repeat_btn = make_icon_button(controls, LV_SYMBOL_LOOP, 36, &lv_font_montserrat_24,
                                      ui->accent, 0x000000, LV_OPA_TRANSP, true, NULL);
    ui->repeat_badge = make_label(ui->repeat_btn, "1", &SourceHanSansCN_Medium_14, 0xffffff);
    lv_obj_align(ui->repeat_badge, LV_ALIGN_BOTTOM_RIGHT, -4, -2);
    lv_obj_add_flag(ui->repeat_badge, LV_OBJ_FLAG_HIDDEN);

    ui->prev_btn = make_icon_button(controls, LV_SYMBOL_PREV, 44, &lv_font_montserrat_24,
                                    0xffffff, 0x000000, LV_OPA_TRANSP, true, NULL);

    ui->play_btn = lv_btn_create(controls);
    lv_obj_remove_style_all(ui->play_btn);
    lv_obj_set_size(ui->play_btn, 60, 60);
    lv_obj_set_style_bg_color(ui->play_btn, lv_color_hex(ui->accent), 0);
    lv_obj_set_style_bg_opa(ui->play_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui->play_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(ui->play_btn, 12, 0);
    lv_obj_set_style_shadow_color(ui->play_btn, lv_color_hex(ui->accent), 0);
    lv_obj_set_style_shadow_opa(ui->play_btn, LV_OPA_40, 0);
    lv_obj_set_style_bg_opa(ui->play_btn, LV_OPA_80, LV_STATE_PRESSED);
    ui->play_icon = make_label(ui->play_btn, LV_SYMBOL_PLAY, &lv_font_montserrat_28, 0xffffff);
    lv_obj_center(ui->play_icon);

    ui->next_btn = make_icon_button(controls, LV_SYMBOL_NEXT, 44, &lv_font_montserrat_24,
                                    0xffffff, 0x000000, LV_OPA_TRANSP, true, NULL);

    ui->stop_btn = make_icon_button(controls, LV_SYMBOL_STOP, 40, &lv_font_montserrat_24,
                                    0xffffff, 0x000000, LV_OPA_TRANSP, true, NULL);

    ui->shuffle_btn = make_icon_button(controls, LV_SYMBOL_SHUFFLE, 36, &lv_font_montserrat_24,
                                       MUTED, 0x000000, LV_OPA_TRANSP, true, NULL);

    /* 音量 */
    lv_obj_t *volume_row = lv_obj_create(player);
    lv_obj_remove_style_all(volume_row);
    lv_obj_set_size(volume_row, 304, 24);
    lv_obj_clear_flag(volume_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(volume_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(volume_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(volume_row, 8, 0);
    lv_obj_align_to(volume_row, controls, LV_ALIGN_OUT_BOTTOM_MID, 0, 8);

    ui->volume_icon = make_label(volume_row, LV_SYMBOL_VOLUME_MID, &lv_font_montserrat_16, MUTED);

    ui->volume_slider = lv_slider_create(volume_row);
    lv_obj_set_size(ui->volume_slider, 180, 12);
    lv_slider_set_range(ui->volume_slider, 0, 100);
    lv_slider_set_value(ui->volume_slider, 60, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(ui->volume_slider, lv_color_hex(0x2a2f36), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui->volume_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(ui->volume_slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->volume_slider, lv_color_hex(0xcfd3d8), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ui->volume_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(ui->volume_slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(ui->volume_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(ui->volume_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(ui->volume_slider, 0, LV_PART_KNOB);
    lv_obj_set_style_width(ui->volume_slider, 14, LV_PART_KNOB);
    lv_obj_set_style_height(ui->volume_slider, 14, LV_PART_KNOB);
    lv_obj_set_style_outline_width(ui->volume_slider, 0, LV_STATE_FOCUSED);

    ui->volume_label = make_label(volume_row, "60%", &SourceHanSansCN_Medium_14, MUTED);
}

static lv_obj_t *make_tab(lv_obj_t *parent, const char *text)
{
    lv_obj_t *tab = lv_label_create(parent);
    lv_label_set_text(tab, text);
    lv_obj_set_size(tab, 80, 32);
    lv_obj_set_style_text_align(tab, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(tab, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(tab, lv_color_hex(MUTED), 0);
    lv_obj_set_style_radius(tab, 16, 0);
    lv_obj_set_style_pad_top(tab, 5, 0);
    lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);

    return tab;
}

/* ------------------------------ 右侧播放列表 ------------------------------ */

static void create_playlist(lv_obj_t *scr, music_page_ui_t *ui)
{
    lv_obj_t *right = make_card(scr, 376, 88, 632, 496, 16);

    lv_obj_t *head = lv_obj_create(right);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, 600, 40);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 8, 0);

    ui->tab_lyrics = make_tab(head, "歌词");
    ui->tab_list = make_tab(head, "播放列表");
    ui->list_count = make_label(head, "0 首", &SourceHanSansCN_Medium_16, MUTED);

    lv_obj_t *spacer = lv_obj_create(head);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 0, 1);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_clear_flag(spacer, LV_OBJ_FLAG_SCROLLABLE);

    ui->tab_hint = make_label(head, "点击歌曲播放", &SourceHanSansCN_Medium_14, DIM);

    /* 列表容器 */
    ui->list = lv_obj_create(right);
    lv_obj_remove_style_all(ui->list);
    lv_obj_set_size(ui->list, 600, 392);
    lv_obj_set_pos(ui->list, 0, 48);
    lv_obj_set_style_pad_all(ui->list, 0, 0);
    lv_obj_set_style_pad_row(ui->list, 6, 0);
    lv_obj_set_flex_flow(ui->list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ui->list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(ui->list, LV_DIR_VER);

    /* 空列表提示，覆盖在列表区域上 */
    ui->empty_box = lv_obj_create(right);
    lv_obj_remove_style_all(ui->empty_box);
    lv_obj_set_size(ui->empty_box, 600, 392);
    lv_obj_set_pos(ui->empty_box, 0, 48);
    lv_obj_clear_flag(ui->empty_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(ui->empty_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(ui->empty_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ui->empty_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ui->empty_box, 10, 0);

    make_label(ui->empty_box, LV_SYMBOL_AUDIO, &lv_font_montserrat_48, ui->accent);
    make_label(ui->empty_box, "未找到音乐文件", &SourceHanSansCN_Medium_16, 0xffffff);
    make_label(ui->empty_box, MUSIC_DIR, &SourceHanSansCN_Medium_16, MUTED);    make_label(ui->empty_box, "把音频文件放入目录后点右上角扫描", &SourceHanSansCN_Medium_16, DIM);
    lv_obj_add_flag(ui->empty_box, LV_OBJ_FLAG_HIDDEN);

    /* 歌词容器：固定 9 行窗口，按当前行整体滚动 */
    ui->lyrics_box = lv_obj_create(right);
    lv_obj_remove_style_all(ui->lyrics_box);
    lv_obj_set_size(ui->lyrics_box, 600, 392);
    lv_obj_set_pos(ui->lyrics_box, 0, 48);
    lv_obj_clear_flag(ui->lyrics_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(ui->lyrics_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(ui->lyrics_box, LV_OBJ_FLAG_HIDDEN);

    for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
        lv_obj_t *line = make_label(ui->lyrics_box, "", &SourceHanSansCN_Medium_16, MUTED);

        lv_obj_set_size(line, 556, 40);
        lv_obj_set_pos(line, 16, i * 42);
        lv_obj_set_style_pad_top(line, 8, 0);
        lv_label_set_long_mode(line, LV_LABEL_LONG_DOT);
        lv_obj_add_flag(line, LV_OBJ_FLAG_CLICKABLE);
        ui->lyric_lines[i] = line;
    }

    ui->lyric_bar = lv_obj_create(ui->lyrics_box);
    lv_obj_remove_style_all(ui->lyric_bar);
    lv_obj_set_size(ui->lyric_bar, 3, 24);
    lv_obj_set_pos(ui->lyric_bar, 4, 8);
    lv_obj_set_style_bg_color(ui->lyric_bar, lv_color_hex(ui->accent), 0);
    lv_obj_set_style_bg_opa(ui->lyric_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui->lyric_bar, 2, 0);
    lv_obj_clear_flag(ui->lyric_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(ui->lyric_bar, LV_OBJ_FLAG_HIDDEN);

    ui->lyrics_empty = make_label(ui->lyrics_box, "暂无歌词",
                                  &SourceHanSansCN_Medium_16, MUTED);
    lv_obj_align(ui->lyrics_empty, LV_ALIGN_CENTER, 0, -18);

    ui->lyrics_empty_sub = make_label(ui->lyrics_box, "把同名 .lrc 放到 user_mp3 目录",
                                      &SourceHanSansCN_Medium_14, DIM);
    lv_obj_set_width(ui->lyrics_empty_sub, 560);
    lv_obj_set_style_text_align(ui->lyrics_empty_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ui->lyrics_empty_sub, LV_ALIGN_CENTER, 0, 14);

    ui->hint_label = make_label(right, "列表循环 · /root/music", &SourceHanSansCN_Medium_16, DIM);
    lv_obj_set_width(ui->hint_label, 600);
    lv_label_set_long_mode(ui->hint_label, LV_LABEL_LONG_DOT);
    lv_obj_align(ui->hint_label, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

/* ------------------------------ 入口 ------------------------------ */

lv_obj_t *music_page_create(const app_def_t *app)
{
    music_page_ui_t ui;
    memset(&ui, 0, sizeof(ui));
    ui.accent = (app != NULL) ? app->color : 0xef5350;

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(PAGE_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui.screen = scr;

    create_header(scr, app, &ui);
    create_player(scr, &ui);
    create_playlist(scr, &ui);

    music_page_event_init(&ui);

    return scr;
}
