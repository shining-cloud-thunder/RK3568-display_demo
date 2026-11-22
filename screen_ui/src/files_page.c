/**
 * @file files_page.c
 * @brief 文件管理页布局：顶部标题条 + 工具栏 + 文件列表
 *
 * 本文件只负责创建控件和行样式；目录扫描、路径状态、点击逻辑都在 files_page_event.c。
 *
 * 布局（1024x600）：
 *   0   ~ 72  顶部同色标题条（返回 + Files）
 *   72  ~ 128 工具栏（Up + 当前路径）
 *   128 ~ 600 可滚动文件列表
 */

#include "../include/files_page.h"
#include "../include/ui_fonts.h"

#include <stdio.h>

#define ROW_H 60
#define HEADER_H 72
#define TOOLBAR_H 56

/* 文件大小格式化（目录不显示） */
static void format_size(long long size, char *buf, size_t buf_size)
{
    static const char *units[] = {"B", "KB", "MB", "GB"};
    double value = (double)size;
    int unit = 0;

    while(value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        unit++;
    }

    if(unit == 0) {
        snprintf(buf, buf_size, "%lld B", size);
    } else {
        snprintf(buf, buf_size, "%.1f %s", value, units[unit]);
    }
}

/* ------------------------------ 行构建 ------------------------------ */

void files_page_ui_add_message(lv_obj_t *list, const char *text)
{
    lv_obj_t *label = lv_label_create(list);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, lv_pct(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x8d939b), 0);
    lv_obj_set_style_pad_top(label, 24, 0);
}

lv_obj_t *files_page_ui_add_row(lv_obj_t *list, const char *name, bool is_dir, long long size_bytes)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), ROW_H);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x1b1f26), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x2a3038), LV_STATE_PRESSED);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_left(row, 16, 0);
    lv_obj_set_style_pad_right(row, 16, 0);
    lv_obj_set_style_pad_column(row, 14, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 图标 */
    lv_obj_t *icon = lv_label_create(row);
    lv_label_set_text(icon, is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(is_dir ? 0x81c784 : 0x9aa0a6), 0);

    /* 名称：占满剩余宽度，过长显示省略号 */
    lv_obj_t *name_label = lv_label_create(row);
    lv_label_set_text(name_label, name);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(name_label, 1);
    lv_obj_set_style_text_font(name_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(name_label, lv_color_hex(0xe6e8ea), 0);

    /* 文件大小（文件夹不显示） */
    if(!is_dir && size_bytes >= 0) {
        char size_text[32];
        format_size(size_bytes, size_text, sizeof(size_text));

        lv_obj_t *size_label = lv_label_create(row);
        lv_label_set_text(size_label, size_text);
        lv_obj_set_style_text_font(size_label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(size_label, lv_color_hex(0x8d939b), 0);
    }

    return row;
}

/* ------------------------------ 页面构建 ------------------------------ */

lv_obj_t *files_page_create(const app_def_t *app)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f1115), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部同色标题条 */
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

    lv_obj_t *arrow = lv_label_create(back);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 工具栏：Up + 当前路径 */
    lv_obj_t *toolbar = lv_obj_create(scr);
    lv_obj_remove_style_all(toolbar);
    lv_obj_set_size(toolbar, lv_pct(100), TOOLBAR_H);
    lv_obj_set_pos(toolbar, 0, HEADER_H);
    lv_obj_set_style_bg_color(toolbar, lv_color_hex(0x14181f), 0);
    lv_obj_set_style_bg_opa(toolbar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(toolbar, 16, 0);
    lv_obj_set_style_pad_right(toolbar, 16, 0);
    lv_obj_set_style_pad_column(toolbar, 16, 0);
    lv_obj_set_flex_flow(toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(toolbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *up_btn = lv_btn_create(toolbar);
    lv_obj_set_size(up_btn, 96, 40);
    lv_obj_set_style_bg_color(up_btn, lv_color_hex(0x2b3038), 0);
    lv_obj_set_style_bg_opa(up_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(up_btn, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_set_style_radius(up_btn, 8, 0);
    lv_obj_set_style_shadow_width(up_btn, 0, 0);
    lv_obj_set_style_pad_all(up_btn, 0, 0);

    /* 图标和中文分开两个 label：符号用 Montserrat，中文用 CJK 字体 */
    lv_obj_t *up_icon = lv_label_create(up_btn);
    lv_label_set_text(up_icon, LV_SYMBOL_UP);
    lv_obj_set_style_text_font(up_icon, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(up_icon, lv_color_white(), 0);
    lv_obj_align(up_icon, LV_ALIGN_LEFT_MID, 10, 0);

    lv_obj_t *up_text = lv_label_create(up_btn);
    lv_label_set_text(up_text, "上一级");
    lv_obj_set_style_text_font(up_text, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(up_text, lv_color_white(), 0);
    lv_obj_align(up_text, LV_ALIGN_LEFT_MID, 30, 0);

    lv_obj_t *path_label = lv_label_create(toolbar);
    lv_label_set_long_mode(path_label, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(path_label, 1);
    lv_obj_set_style_text_font(path_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(path_label, lv_color_hex(0xb0b6bd), 0);

    /* 列表区 */
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, lv_pct(100), 600 - HEADER_H - TOOLBAR_H);
    lv_obj_set_pos(list, 0, HEADER_H + TOOLBAR_H);
    lv_obj_set_style_pad_left(list, 24, 0);
    lv_obj_set_style_pad_right(list, 24, 0);
    lv_obj_set_style_pad_top(list, 12, 0);
    lv_obj_set_style_pad_bottom(list, 12, 0);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    /* 控件建好后交给事件模块：注册、扫描、首次填充 */
    files_page_ui_t ui;
    ui.screen = scr;
    ui.list = list;
    ui.path_label = path_label;
    ui.up_btn = up_btn;
    ui.back_btn = back;
    files_page_event_init(&ui);

    return scr;
}
