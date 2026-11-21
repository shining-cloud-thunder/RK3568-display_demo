/**
 * @file weather_page.c
 * @brief 天气页：左侧固定城市列表，右侧当前天气 + 五个指标卡
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部同色标题条（返回 + Weather + 锁屏跟随开关）
 *   88  ~ 584  左侧城市列表 248 宽；右侧 728 宽
 */

#include "../include/weather_page.h"
#include "../include/weather_service.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define HEADER_H 72
#define PAGE_BG 0x0f1115
#define CARD_BG 0x1b1f26
#define SUB_TEXT 0x9aa0a6

LV_IMG_DECLARE(sunny);

/* 固定城市列表：名字 + 经纬度 */
typedef struct {
    const char *name;
    double latitude;
    double longitude;
} city_def_t;

static const city_def_t k_cities[] = {
    {"Conghua",  23.548, 113.586},
    {"Guangzhou", 23.129, 113.264},
    {"Shenzhen",  22.543, 114.058},
    {"Foshan",    23.027, 113.131},
    {"Dongguan",  23.021, 113.752},
    {"Chengdu",   30.573, 104.067},
    {"Shanghai",  31.230, 121.474},
    {"Beijing",   39.904, 116.407},
};

#define CITY_COUNT ((int)(sizeof(k_cities) / sizeof(k_cities[0])))

static lv_obj_t *s_page = NULL;
static lv_obj_t *s_icon = NULL;
static lv_obj_t *s_city = NULL;
static lv_obj_t *s_desc = NULL;
static lv_obj_t *s_temp = NULL;
static lv_obj_t *s_feels = NULL;
static lv_obj_t *s_humidity = NULL;
static lv_obj_t *s_wind = NULL;
static lv_obj_t *s_precip = NULL;

static lv_obj_t *s_rows[CITY_COUNT];
static int s_selected = -1;
static lv_color_t s_accent;

static lv_obj_t *s_follow_switch = NULL;
static lv_timer_t *s_timer = NULL;
static unsigned s_seen_version = 0;

static void update_ui(const weather_info_t *info)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%d°C", info->temperature);
    lv_label_set_text(s_temp, buf);
    lv_label_set_text(s_city, info->city);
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

    unsigned version = weather_service_page_version();
    if(version == s_seen_version) {
        return;
    }

    weather_info_t info;
    if(weather_service_page_get(&info)) {
        s_seen_version = version;
        update_ui(&info);
    }
}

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
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(SUB_TEXT), 0);

    lv_obj_t *value = lv_label_create(card);
    lv_label_set_text(value, "--");
    lv_obj_set_style_text_font(value, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(value, lv_color_white(), 0);

    *value_label = value;
    return card;
}

/* 城市列表选中高亮 */
static void update_highlight(int selected)
{
    for(int i = 0; i < CITY_COUNT; i++) {
        if(s_rows[i] == NULL) {
            continue;
        }

        if(i == selected) {
            lv_obj_set_style_bg_color(s_rows[i], s_accent, 0);
            lv_obj_set_style_bg_opa(s_rows[i], LV_OPA_30, 0);
        } else {
            lv_obj_set_style_bg_opa(s_rows[i], LV_OPA_TRANSP, 0);
        }
    }
}

static void city_row_cb(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if(index < 0 || index >= CITY_COUNT || index == s_selected) {
        return;
    }

    s_selected = index;
    update_highlight(index);

    lv_label_set_text(s_city, k_cities[index].name);
    lv_label_set_text(s_desc, "Loading...");
    weather_service_select_city(k_cities[index].name,
                                k_cities[index].latitude,
                                k_cities[index].longitude);
}

static void lock_follow_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    int follow = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    weather_service_set_lock_follow(follow);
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

    for(int i = 0; i < CITY_COUNT; i++) {
        s_rows[i] = NULL;
    }

    s_page = NULL;
    s_icon = NULL;
    s_city = NULL;
    s_desc = NULL;
    s_temp = NULL;
    s_feels = NULL;
    s_humidity = NULL;
    s_wind = NULL;
    s_precip = NULL;
    s_follow_switch = NULL;
    s_selected = -1;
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
    s_page = scr;
    s_accent = lv_color_hex(app->color);
    s_selected = -1;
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

    /* 锁屏跟随开关 */
    lv_obj_t *follow_label = lv_label_create(bar);
    lv_label_set_text(follow_label, "Lock screen");
    lv_obj_set_style_text_font(follow_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(follow_label, lv_color_white(), 0);
    lv_obj_align(follow_label, LV_ALIGN_RIGHT_MID, -78, 0);

    s_follow_switch = lv_switch_create(bar);
    lv_obj_set_size(s_follow_switch, 48, 24);
    lv_obj_align(s_follow_switch, LV_ALIGN_RIGHT_MID, -16, 0);

    /* 关闭态：深灰轨道；打开态：绿色轨道。两者对比明显，一眼能看出状态 */
    lv_obj_set_style_bg_color(s_follow_switch, lv_color_hex(0x3f4a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_follow_switch, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_follow_switch, 0, LV_PART_MAIN);

    lv_obj_set_style_bg_color(s_follow_switch, lv_color_hex(0x2ecc71), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s_follow_switch, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);

    /* 滑块固定白色，在深灰/绿色轨道上都清晰 */
    lv_obj_set_style_bg_color(s_follow_switch, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_follow_switch, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s_follow_switch, 0, 0);

    if(weather_service_get_lock_follow()) {
        lv_obj_add_state(s_follow_switch, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(s_follow_switch, lock_follow_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* 左侧城市列表 */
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

    for(int i = 0; i < CITY_COUNT; i++) {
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
        lv_obj_add_event_cb(row, city_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *name = lv_label_create(row);
        lv_label_set_text(name, k_cities[i].name);
        lv_obj_set_style_text_font(name, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(name, lv_color_white(), 0);

        s_rows[i] = row;
    }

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

    s_icon = lv_img_create(top);
    lv_img_set_src(s_icon, &sunny);
    lv_obj_add_flag(s_icon, LV_OBJ_FLAG_HIDDEN);

    s_city = lv_label_create(top);
    lv_label_set_text(s_city, "Conghua");
    lv_obj_set_style_text_font(s_city, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_city, lv_color_white(), 0);

    s_desc = lv_label_create(top);
    lv_label_set_text(s_desc, "");
    lv_obj_set_style_text_font(s_desc, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_desc, lv_color_hex(SUB_TEXT), 0);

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

    create_metric(grid, "Temperature", &s_temp);
    create_metric(grid, "Feels like", &s_feels);
    create_metric(grid, "Humidity", &s_humidity);
    create_metric(grid, "Wind", &s_wind);
    create_metric(grid, "Rain", &s_precip);

    /* 选中项：优先匹配上次保存的天气页位置 */
    weather_location_t location;
    weather_service_page_get_location(&location);
    for(int i = 0; i < CITY_COUNT; i++) {
        if(strcmp(k_cities[i].name, location.name) == 0) {
            s_selected = i;
            break;
        }
    }
    update_highlight(s_selected);

    /* 先用缓存快照填充，没有就主动拉一次 */
    weather_info_t info;
    if(weather_service_page_get(&info)) {
        s_seen_version = weather_service_page_version();
        update_ui(&info);
    } else {
        weather_service_request_refresh();
    }

    s_timer = lv_timer_create(tick_cb, 1000, NULL);

    return scr;
}
