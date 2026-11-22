/**
 * @file weather_page.c
 * @brief 天气页布局：左侧城市列表，右侧当前天气 + 五个指标卡
 *
 * 本文件只负责创建控件；城市数据、刷新定时器、点击逻辑都在 weather_page_event.c。
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部同色标题条（返回 + Weather + 锁屏跟随开关）
 *   88  ~ 584  左侧城市列表 248 宽；右侧 728 宽
 */

#include "../include/weather_page.h"
#include "../include/weather_service.h"
#include "../include/ui_fonts.h"

#include <stdio.h>

#define HEADER_H 72
#define PAGE_BG 0x0f1115
#define CARD_BG 0x1b1f26
#define SUB_TEXT 0x9aa0a6

LV_IMG_DECLARE(sunny);

/* 指标卡：上方小标题，下方大数值 */
static lv_obj_t *create_metric(lv_obj_t *parent, const char *name, lv_obj_t **value_label)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 232, 204);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(SUB_TEXT), 0);

    lv_obj_t *value = lv_label_create(card);
    lv_label_set_text(value, "--");
    lv_obj_set_style_text_font(value, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(value, lv_color_white(), 0);

    *value_label = value;
    return card;
}

/* 城市列表行：样式固定，点击回调由事件模块挂 */
lv_obj_t *weather_page_ui_add_city_row(lv_obj_t *list, const char *name)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 56);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 16, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, name);
    lv_obj_set_style_text_font(label, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);

    return row;
}

/* 主页角标：当前温度短文本 */
const char *weather_page_badge(void)
{
    static char buf[8];
    weather_info_t info;

    if(!weather_service_page_get(&info) && !weather_service_lock_get(&info)) {
        return NULL;
    }

    snprintf(buf, sizeof(buf), "%d°", info.temperature);
    return buf;
}

lv_obj_t *weather_page_create(const app_def_t *app)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(PAGE_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部标题条 */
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

    /* 锁屏跟随开关 */
    lv_obj_t *follow_label = lv_label_create(bar);
    lv_label_set_text(follow_label, "锁屏显示");
    lv_obj_set_style_text_font(follow_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(follow_label, lv_color_white(), 0);
    lv_obj_align(follow_label, LV_ALIGN_RIGHT_MID, -78, 0);

    lv_obj_t *follow_switch = lv_switch_create(bar);
    lv_obj_set_size(follow_switch, 48, 24);
    lv_obj_align(follow_switch, LV_ALIGN_RIGHT_MID, -16, 0);

    /* 关闭态：深灰轨道；打开态：绿色轨道 */
    lv_obj_set_style_bg_color(follow_switch, lv_color_hex(0x3f4a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(follow_switch, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(follow_switch, 0, LV_PART_MAIN);

    lv_obj_set_style_bg_color(follow_switch, lv_color_hex(0x2ecc71), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(follow_switch, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);

    lv_obj_set_style_bg_color(follow_switch, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(follow_switch, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(follow_switch, 0, 0);

    /* 左侧城市列表容器（城市行由事件模块填充） */
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 248, 496);
    lv_obj_set_pos(list, 16, 88);
    lv_obj_set_style_bg_color(list, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(list, 16, 0);
    lv_obj_set_style_pad_all(list, 10, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    /* 右侧当前天气 */
    lv_obj_t *detail = lv_obj_create(scr);
    lv_obj_remove_style_all(detail);
    lv_obj_set_size(detail, 728, 496);
    lv_obj_set_pos(detail, 280, 88);
    lv_obj_clear_flag(detail, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *top = lv_obj_create(detail);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, lv_pct(100), 56);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 14, 0);

    lv_obj_t *icon = lv_img_create(top);
    lv_img_set_src(icon, &sunny);
    lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *city = lv_label_create(top);
    lv_label_set_text(city, "从化");
    lv_obj_set_style_text_font(city, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(city, lv_color_white(), 0);

    lv_obj_t *desc = lv_label_create(top);
    lv_label_set_text(desc, "");
    lv_obj_set_style_text_font(desc, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(desc, lv_color_hex(SUB_TEXT), 0);

    /* 五个指标：3 + 2 排布 */
    lv_obj_t *grid = lv_obj_create(detail);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, 728, 424);
    lv_obj_set_pos(grid, 0, 72);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 16, 0);
    lv_obj_set_style_pad_column(grid, 16, 0);

    lv_obj_t *temp = NULL;
    lv_obj_t *feels = NULL;
    lv_obj_t *humidity = NULL;
    lv_obj_t *wind = NULL;
    lv_obj_t *precip = NULL;

    create_metric(grid, "温度", &temp);
    create_metric(grid, "体感温度", &feels);
    create_metric(grid, "湿度", &humidity);
    create_metric(grid, "风速", &wind);
    create_metric(grid, "降水", &precip);

    weather_page_ui_t ui;
    ui.screen = scr;
    ui.city_list = list;
    ui.back_btn = back;
    ui.follow_switch = follow_switch;
    ui.icon = icon;
    ui.city = city;
    ui.desc = desc;
    ui.temp = temp;
    ui.feels = feels;
    ui.humidity = humidity;
    ui.wind = wind;
    ui.precip = precip;
    ui.accent = app->color;

    weather_page_event_init(&ui);

    return scr;
}
