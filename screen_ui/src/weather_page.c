/**
 * @file weather_page.c
 * @brief 天气页：左侧当前天气主卡，右侧 2x2 指标卡
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部同色标题条（返回 + Weather）
 *   96  ~ 504  左侧主卡 440x408，右侧指标区 508x408
 */

#include "../include/weather_page.h"
#include "../include/weather_service.h"

#include <stdio.h>

#define HEADER_H 72
#define PAGE_BG 0x0f1115
#define CARD_BG 0x1b1f26
#define SUB_TEXT 0x9aa0a6

LV_IMG_DECLARE(sunny);

static lv_obj_t *s_page = NULL;
static lv_obj_t *s_icon = NULL;
static lv_obj_t *s_temp = NULL;
static lv_obj_t *s_city = NULL;
static lv_obj_t *s_desc = NULL;
static lv_obj_t *s_feels = NULL;
static lv_obj_t *s_humidity = NULL;
static lv_obj_t *s_wind = NULL;
static lv_obj_t *s_precip = NULL;

static lv_timer_t *s_timer = NULL;
static unsigned s_seen_version = 0;

static void update_ui(const weather_info_t *info)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%d°C", info->temperature);
    lv_label_set_text(s_temp, buf);
    lv_label_set_text(s_city, info->city ? info->city : "Conghua");
    lv_label_set_text(s_desc, info->description ? info->description : "");

    const lv_img_dsc_t *icon = weather_icon_for(info->description);
    if(icon == NULL) {
        lv_obj_add_flag(s_icon, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_img_set_src(s_icon, icon);
        lv_obj_clear_flag(s_icon, LV_OBJ_FLAG_HIDDEN);
    }

    snprintf(buf, sizeof(buf), "%d°C", info->feels_like);
    lv_label_set_text(s_feels, buf);
    snprintf(buf, sizeof(buf), "%d%%", info->humidity);
    lv_label_set_text(s_humidity, buf);
    snprintf(buf, sizeof(buf), "%d km/h", info->wind_speed);
    lv_label_set_text(s_wind, buf);
    snprintf(buf, sizeof(buf), "%.1f mm", info->precipitation);
    lv_label_set_text(s_precip, buf);
}

/* 每秒检查一次版本号；后台线程拉到新数据后才真正刷新控件 */
static void tick_cb(lv_timer_t *t)
{
    (void)t;

    unsigned version = weather_service_version();
    if(version == s_seen_version) {
        return;
    }

    weather_info_t info;
    if(weather_service_get(&info)) {
        s_seen_version = version;
        update_ui(&info);
    }
}

/* 指标卡：上方小标题，下方大数值 */
static lv_obj_t *create_metric(lv_obj_t *parent, const char *name, lv_obj_t **value_label)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 246, 196);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(SUB_TEXT), 0);

    lv_obj_t *value = lv_label_create(card);
    lv_label_set_text(value, "--");
    lv_obj_set_style_text_font(value, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(value, lv_color_white(), 0);

    *value_label = value;
    return card;
}

static void back_btn_cb(lv_event_t *e)
{
    home_screen_close_app((lv_obj_t *)lv_event_get_user_data(e));
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_timer) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }

    s_page = NULL;
    s_icon = NULL;
    s_temp = NULL;
    s_city = NULL;
    s_desc = NULL;
    s_feels = NULL;
    s_humidity = NULL;
    s_wind = NULL;
    s_precip = NULL;
}

lv_obj_t *weather_page_create(const app_def_t *app)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(PAGE_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s_page = scr;
    lv_obj_add_event_cb(scr, page_deleted_cb, LV_EVENT_DELETE, NULL);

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
    lv_obj_add_event_cb(back, back_btn_cb, LV_EVENT_CLICKED, scr);

    lv_obj_t *arrow = lv_label_create(back);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 左侧主卡 */
    lv_obj_t *hero = lv_obj_create(scr);
    lv_obj_remove_style_all(hero);
    lv_obj_set_size(hero, 440, 408);
    lv_obj_set_pos(hero, 24, 96);
    lv_obj_set_style_bg_color(hero, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(hero, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(hero, 18, 0);
    lv_obj_set_style_pad_all(hero, 28, 0);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(hero, 14, 0);

    /* 图标 + 城市（同一行） */
    lv_obj_t *top = lv_obj_create(hero);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, lv_pct(100), 56);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 14, 0);

    s_icon = lv_img_create(top);
    lv_img_set_src(s_icon, &sunny);
    lv_obj_add_flag(s_icon, LV_OBJ_FLAG_HIDDEN);

    s_city = lv_label_create(top);
    lv_label_set_text(s_city, "Conghua");
    lv_obj_set_style_text_font(s_city, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_city, lv_color_white(), 0);

    /* 大温度 */
    s_temp = lv_label_create(hero);
    lv_label_set_text(s_temp, "--°C");
    lv_obj_set_style_text_font(s_temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_temp, lv_color_white(), 0);

    /* 天气描述 */
    s_desc = lv_label_create(hero);
    lv_label_set_text(s_desc, "");
    lv_obj_set_style_text_font(s_desc, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_desc, lv_color_hex(SUB_TEXT), 0);

    /* 右侧指标区：2x2 */
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, 508, 408);
    lv_obj_set_pos(grid, 488, 96);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 16, 0);
    lv_obj_set_style_pad_column(grid, 16, 0);

    create_metric(grid, "Feels like", &s_feels);
    create_metric(grid, "Humidity", &s_humidity);
    create_metric(grid, "Wind", &s_wind);
    create_metric(grid, "Rain", &s_precip);

    /* 先用缓存快照填充，之后由定时器跟进后台刷新 */
    weather_info_t info;
    if(weather_service_get(&info)) {
        s_seen_version = weather_service_version();
        update_ui(&info);
    }
    s_timer = lv_timer_create(tick_cb, 1000, NULL);

    return scr;
}
