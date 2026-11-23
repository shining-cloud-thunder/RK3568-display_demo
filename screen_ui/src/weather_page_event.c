/**
 * @file weather_page_event.c
 * @brief 天气页事件：省/市两级列表、A-Z 索引、城市选择与数据刷新
 */

#include "../include/weather_page.h"
#include "../include/weather_cities.h"
#include "../include/weather_service.h"
#include "../include/ui_image.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 天气描述 -> 图标文件（相对 weather_icons/）；未知描述回落到 unknown.png */
const char *weather_page_icon_path(const char *desc)
{
    if(desc == NULL) {
        return NULL;
    }

    if(strcmp(desc, "晴") == 0) {
        return "weather_icons/sunny.png";
    }
    if(strcmp(desc, "晴间多云") == 0) {
        return "weather_icons/partly_cloudy.png";
    }
    if(strcmp(desc, "多云") == 0) {
        return "weather_icons/cloudy.png";
    }
    if(strcmp(desc, "阴") == 0) {
        return "weather_icons/overcast.png";
    }
    if(strcmp(desc, "雾") == 0) {
        return "weather_icons/fog.png";
    }
    if(strcmp(desc, "毛毛雨") == 0) {
        return "weather_icons/light_rain.png";      /* 兜底：小雨 */
    }
    if(strcmp(desc, "小雨") == 0) {
        return "weather_icons/light_rain.png";
    }
    if(strcmp(desc, "中雨") == 0) {
        return "weather_icons/heavy_rain.png";      /* 兜底：大雨 */
    }
    if(strcmp(desc, "大雨") == 0) {
        return "weather_icons/heavy_rain.png";
    }
    if(strcmp(desc, "冻雨") == 0) {
        return "weather_icons/freezing_rain.png";
    }
    if(strcmp(desc, "雪") == 0) {
        return "weather_icons/moderate_snow.png";
    }
    if(strcmp(desc, "阵雨") == 0) {
        return "weather_icons/light_rain.png";      /* 兜底：小雨 */
    }
    if(strcmp(desc, "阵雪") == 0) {
        return "weather_icons/moderate_snow.png";   /* 兜底：中雪 */
    }
    if(strcmp(desc, "雷雨") == 0) {
        return "weather_icons/thunder.png";
    }

    return "weather_icons/unknown.png";
}

/* 行高、行距、滚动步长必须和 weather_page.c 的列表样式一致 */
#define ROW_H 48
#define ROW_GAP 6
#define STRIDE (ROW_H + ROW_GAP)
#define MAX_ROWS 64

static weather_page_ui_t s_ui;
static lv_color_t s_accent;
static lv_timer_t *s_timer = NULL;
static unsigned s_seen_version = 0;

static int s_level = 0;                       /* 0 省份，1 城市 */
static const weather_province_t *s_province = NULL;
static const weather_city_t *s_selected_city = NULL;

static lv_obj_t *s_rows[MAX_ROWS];
static char s_row_initial[MAX_ROWS];
static int s_row_count = 0;

static int s_first_row[26];
static lv_obj_t *s_letters[26];
static char s_current_letter = 0;
static bool s_building = false;

static int letter_index(char c)
{
    if(c < 'A' || c > 'Z') {
        return -1;
    }
    return c - 'A';
}

static void update_ui(const weather_info_t *info)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%d°C", info->temperature);
    lv_label_set_text(s_ui.temp, buf);
    lv_label_set_text(s_ui.city, weather_service_city_display(info->city));
    lv_label_set_text(s_ui.desc, info->description ? info->description : "");

    const char *icon_path = weather_page_icon_path(info->description);
    if(!ui_image_set_sized(s_ui.icon, icon_path, 48)) {
        lv_obj_add_flag(s_ui.icon, LV_OBJ_FLAG_HIDDEN);
    } else {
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

/* ------------------------------ 字母索引 ------------------------------ */

static void update_index_highlight(char letter)
{
    for(int i = 0; i < 26; i++) {
        if(s_letters[i] == NULL) {
            continue;
        }

        if('A' + i == letter) {
            lv_obj_set_style_text_color(s_letters[i], lv_color_white(), 0);
            lv_obj_set_style_bg_color(s_letters[i], s_accent, 0);
            lv_obj_set_style_bg_opa(s_letters[i], LV_OPA_40, 0);
        } else {
            lv_obj_set_style_text_color(s_letters[i], lv_color_hex(0x8d939b), 0);
            lv_obj_set_style_bg_opa(s_letters[i], LV_OPA_TRANSP, 0);
        }
    }

    s_current_letter = letter;
}

/* 视口顶部覆盖的那一行决定当前字母 */
static void sync_letter_from_scroll(void)
{
    if(s_building || s_row_count <= 0 || s_ui.city_list == NULL) {
        return;
    }

    int y = lv_obj_get_scroll_y(s_ui.city_list);
    int row = y / STRIDE;
    if(row < 0) {
        row = 0;
    }
    if(row >= s_row_count) {
        row = s_row_count - 1;
    }

    char letter = s_row_initial[row];
    if(letter != s_current_letter) {
        update_index_highlight(letter);
    }
}

static void list_scroll_cb(lv_event_t *e)
{
    (void)e;
    sync_letter_from_scroll();
}

static void letter_clicked_cb(lv_event_t *e)
{
    char letter = (char)(intptr_t)lv_event_get_user_data(e);
    int idx = letter_index(letter);
    if(idx < 0 || s_first_row[idx] < 0) {
        return;
    }

    lv_obj_scroll_to_y(s_ui.city_list, s_first_row[idx] * STRIDE, LV_ANIM_ON);
    update_index_highlight(letter);
}

static void rebuild_index(void)
{
    lv_obj_clean(s_ui.index_box);

    for(int i = 0; i < 26; i++) {
        s_first_row[i] = -1;
        s_letters[i] = NULL;
    }

    for(int i = 0; i < s_row_count; i++) {
        char letter = s_row_initial[i];
        int idx = letter_index(letter);
        if(idx < 0 || s_first_row[idx] >= 0) {
            continue;
        }

        s_first_row[idx] = i;
        s_letters[idx] = weather_page_ui_add_index_letter(s_ui.index_box, letter);
        if(s_letters[idx] != NULL) {
            lv_obj_add_event_cb(s_letters[idx], letter_clicked_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)letter);
        }
    }

    if(s_row_count > 0) {
        update_index_highlight(s_row_initial[0]);
    }
}

/* ------------------------------ 列表 ------------------------------ */

static void update_row_highlight(void)
{
    const char *selected_province = NULL;
    if(s_selected_city != NULL) {
        selected_province = s_selected_city->province_id;
    }

    for(int i = 0; i < s_row_count; i++) {
        bool selected = false;

        if(s_level == 0) {
            const weather_province_t *prov = (const weather_province_t *)lv_obj_get_user_data(s_rows[i]);
            selected = (prov != NULL && selected_province != NULL &&
                        strcmp(prov->id, selected_province) == 0);
        } else {
            const weather_city_t *city = (const weather_city_t *)lv_obj_get_user_data(s_rows[i]);
            selected = (city != NULL && s_selected_city != NULL &&
                        strcmp(city->id, s_selected_city->id) == 0);
        }

        lv_obj_set_style_bg_color(s_rows[i], s_accent, 0);
        lv_obj_set_style_bg_opa(s_rows[i], selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
    }
}

static void scroll_to_selected(void)
{
    if(s_selected_city == NULL) {
        return;
    }

    for(int i = 0; i < s_row_count; i++) {
        bool match = false;

        if(s_level == 0) {
            const weather_province_t *prov = (const weather_province_t *)lv_obj_get_user_data(s_rows[i]);
            match = (prov != NULL && strcmp(prov->id, s_selected_city->province_id) == 0);
        } else {
            const weather_city_t *city = (const weather_city_t *)lv_obj_get_user_data(s_rows[i]);
            match = (city != NULL && strcmp(city->id, s_selected_city->id) == 0);
        }

        if(match) {
            lv_obj_scroll_to_y(s_ui.city_list, i * STRIDE, LV_ANIM_OFF);
            break;
        }
    }
}

static void build_list(void)
{
    s_building = true;
    s_row_count = 0;
    lv_obj_clean(s_ui.city_list);

    if(s_level == 0) {
        lv_label_set_text(s_ui.crumb_label, "选择省份");

        for(int i = 0; i < weather_province_count && s_row_count < MAX_ROWS; i++) {
            const weather_province_t *prov = &weather_provinces[i];
            lv_obj_t *row = weather_page_ui_add_city_row(s_ui.city_list, prov->name);
            if(row == NULL) {
                continue;
            }

            lv_obj_set_user_data(row, (void *)prov);

            s_rows[s_row_count] = row;
            s_row_initial[s_row_count] = prov->initial;
            s_row_count++;
        }
    } else if(s_province != NULL) {
        char crumb[48];
        snprintf(crumb, sizeof(crumb), "返回 %s", s_province->name);
        lv_label_set_text(s_ui.crumb_label, crumb);

        int end = s_province->city_start + s_province->city_count;
        for(int i = s_province->city_start; i < end && s_row_count < MAX_ROWS; i++) {
            const weather_city_t *city = &weather_cities[i];
            lv_obj_t *row = weather_page_ui_add_city_row(s_ui.city_list, city->name);
            if(row == NULL) {
                continue;
            }

            lv_obj_set_user_data(row, (void *)city);

            s_rows[s_row_count] = row;
            s_row_initial[s_row_count] = city->initial;
            s_row_count++;
        }
    }

    rebuild_index();
    update_row_highlight();
    scroll_to_selected();
    s_building = false;

    sync_letter_from_scroll();
}

/* 占位：真正的点击回调在下面定义，这里用前向声明避免顺序问题 */
static void province_clicked_cb(lv_event_t *e);
static void city_clicked_cb(lv_event_t *e);
static void update_lock_city_ui(void);

static void attach_row_events(void)
{
    for(int i = 0; i < s_row_count; i++) {
        lv_obj_add_event_cb(s_rows[i],
                            (s_level == 0) ? province_clicked_cb : city_clicked_cb,
                            LV_EVENT_CLICKED, NULL);
    }
}

static void province_clicked_cb(lv_event_t *e)
{
    const weather_province_t *prov =
        (const weather_province_t *)lv_obj_get_user_data(lv_event_get_target(e));
    if(prov == NULL) {
        return;
    }

    s_province = prov;
    s_level = 1;
    build_list();
    attach_row_events();
}

static void city_clicked_cb(lv_event_t *e)
{
    const weather_city_t *city =
        (const weather_city_t *)lv_obj_get_user_data(lv_event_get_target(e));
    if(city == NULL) {
        return;
    }

    s_selected_city = city;
    update_row_highlight();

    lv_label_set_text(s_ui.city, city->name);
    lv_label_set_text(s_ui.desc, "加载中…");
    weather_service_select_city(city->id, city->latitude, city->longitude);

    /* 浏览别的城市只会让开关变灰，不会改掉已锁定的锁屏城市 */
    update_lock_city_ui();
}

/* ------------------------------ 面包屑 / 锁屏城市 / 销毁 ------------------------------ */

/* 锁屏城市标签 + 开关状态：只有“当前查看城市就是锁屏城市”时才点亮 */
static void update_lock_city_ui(void)
{
    weather_location_t page;
    weather_location_t lock;
    weather_service_page_get_location(&page);
    weather_service_lock_get_location(&lock);

    char buf[64];
    snprintf(buf, sizeof(buf), "锁屏·%s", weather_service_city_display(lock.name));
    lv_label_set_text(s_ui.follow_label, buf);

    int on = weather_service_get_lock_pinned() && (strcmp(page.name, lock.name) == 0);
    if(on) {
        lv_obj_add_state(s_ui.follow_switch, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(s_ui.follow_switch, LV_STATE_CHECKED);
    }
}

static void crumb_clicked_cb(lv_event_t *e)
{
    (void)e;

    if(s_level == 1) {
        s_level = 0;
        s_province = NULL;
        build_list();
        attach_row_events();
    }
}

static void lock_pin_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);

    if(lv_obj_has_state(sw, LV_STATE_CHECKED)) {
        weather_service_set_lock_pinned(1);   /* 锁定当前城市 */
    } else {
        weather_service_set_lock_pinned(0);   /* 取消锁定，回落从化 */
    }

    update_lock_city_ui();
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

    for(int i = 0; i < MAX_ROWS; i++) {
        s_rows[i] = NULL;
    }
    for(int i = 0; i < 26; i++) {
        s_letters[i] = NULL;
    }
    s_row_count = 0;
    s_seen_version = 0;
    s_building = false;
}

void weather_page_event_init(const weather_page_ui_t *ui)
{
    s_ui = *ui;
    s_accent = lv_color_hex(ui->accent);
    s_level = 0;
    s_province = NULL;
    s_selected_city = NULL;
    s_seen_version = 0;
    s_building = false;

    /* 读取上次选择；兼容旧版英文名 */
    weather_location_t location;
    weather_service_page_get_location(&location);

    const weather_city_t *city = weather_city_by_id(location.name);
    if(city == NULL) {
        city = weather_city_find_legacy(location.name);
    }
    if(city == NULL) {
        city = weather_city_by_id("440117");   /* 默认从化 */
    }
    s_selected_city = city;
    if(city != NULL) {
        s_province = weather_province_by_id(city->province_id);
    }

    lv_obj_add_event_cb(s_ui.follow_switch, lock_pin_cb, LV_EVENT_VALUE_CHANGED, NULL);
    update_lock_city_ui();
    lv_obj_add_event_cb(s_ui.crumb_btn, crumb_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.city_list, list_scroll_cb, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(s_ui.back_btn, back_btn_cb, LV_EVENT_CLICKED, s_ui.screen);
    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    build_list();
    attach_row_events();

    weather_info_t info;
    if(weather_service_page_get(&info)) {
        s_seen_version = weather_service_page_version();
        update_ui(&info);
    } else {
        weather_service_request_refresh();
    }

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
}
