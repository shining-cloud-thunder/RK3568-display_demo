/**
 * @file weather_page_event.c
 * @brief 天气页事件：城市选择、数据刷新、锁屏跟随开关
 */

#include "../include/weather_page.h"
#include "../include/weather_service.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 天气图标资源：由 screen_ui/imgs/sunny.c / duoyun.c / rainy.c / snowy.c 导出 */
LV_IMG_DECLARE(sunny);
LV_IMG_DECLARE(duoyun);
LV_IMG_DECLARE(rainy);
LV_IMG_DECLARE(snowy);

const lv_img_dsc_t *weather_page_icon_for(const char *desc)
{
    if(desc == NULL) {
        return NULL;
    }

    if(strstr(desc, "Rain") || strstr(desc, "Drizzle") ||
       strstr(desc, "Shower") || strstr(desc, "Thunder")) {
        return &rainy;
    }
    if(strstr(desc, "Snow") || strstr(desc, "Sleet")) {
        return &snowy;
    }
    if(strstr(desc, "Cloud") || strstr(desc, "Overcast") || strstr(desc, "Fog")) {
        return &duoyun;
    }
    if(strstr(desc, "Clear") || strstr(desc, "Sun")) {
        return &sunny;
    }

    return NULL;
}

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

static weather_page_ui_t s_ui;
static lv_obj_t *s_rows[CITY_COUNT];
static int s_selected = -1;
static lv_color_t s_accent;
static lv_timer_t *s_timer = NULL;
static unsigned s_seen_version = 0;

static void update_ui(const weather_info_t *info)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%d°C", info->temperature);
    lv_label_set_text(s_ui.temp, buf);
    lv_label_set_text(s_ui.city, info->city);
    lv_label_set_text(s_ui.desc, info->description ? info->description : "");

    const lv_img_dsc_t *icon = weather_page_icon_for(info->description);
    if(icon == NULL) {
        lv_obj_add_flag(s_ui.icon, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_img_set_src(s_ui.icon, icon);
        lv_obj_clear_flag(s_ui.icon, LV_OBJ_FLAG_HIDDEN);
    }

    snprintf(buf, sizeof(buf), "%d°C", info->feels_like);
    lv_label_set_text(s_ui.feels, buf);
    snprintf(buf, sizeof(buf), "%d%%", info->humidity);
    lv_label_set_text(s_ui.humidity, buf);
    snprintf(buf, sizeof(buf), "%d km/h", info->wind_speed);
    lv_label_set_text(s_ui.wind, buf);
    snprintf(buf, sizeof(buf), "%.1f mm", info->precipitation);
    lv_label_set_text(s_ui.precip, buf);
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

    lv_label_set_text(s_ui.city, k_cities[index].name);
    lv_label_set_text(s_ui.desc, "Loading...");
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

    if(s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }

    for(int i = 0; i < CITY_COUNT; i++) {
        s_rows[i] = NULL;
    }
    s_selected = -1;
    s_seen_version = 0;
}

void weather_page_event_init(const weather_page_ui_t *ui)
{
    s_ui = *ui;
    s_accent = lv_color_hex(ui->accent);
    s_selected = -1;
    s_seen_version = 0;

    /* 城市列表（左右布局固定，由事件模块填充） */
    for(int i = 0; i < CITY_COUNT; i++) {
        s_rows[i] = weather_page_ui_add_city_row(s_ui.city_list, k_cities[i].name);
        if(s_rows[i] != NULL) {
            lv_obj_add_event_cb(s_rows[i], city_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
    }

    /* 锁屏跟随开关 */
    if(weather_service_get_lock_follow()) {
        lv_obj_add_state(s_ui.follow_switch, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(s_ui.follow_switch, lock_follow_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_add_event_cb(s_ui.back_btn, back_btn_cb, LV_EVENT_CLICKED, s_ui.screen);
    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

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
}
