/**
 * @file weather_box.c
 * @brief 锁屏天气卡片实现（数据由调用方推送）
 */

#include "../include/weather_box.h"

#include <string.h>

#define BOX_W 300
#define BOX_H 100

/* 天气图标资源：由 screen_ui/imgs/sunny.c / duoyun.c / rainy.c / snowy.c 导出 */
LV_IMG_DECLARE(sunny);
LV_IMG_DECLARE(duoyun);
LV_IMG_DECLARE(rainy);
LV_IMG_DECLARE(snowy);

/* 卡片内的控件，由 create 时绑定 */
static lv_obj_t *s_icon_img = NULL;
static lv_obj_t *s_temp_label = NULL;
static lv_obj_t *s_city_label = NULL;
static lv_obj_t *s_desc_label = NULL;

/* 描述关键字 -> 图标；没匹配到就隐藏图标 */
static const lv_img_dsc_t *weather_icon_for(const char *desc)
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

void weather_box_update(const weather_info_t *info)
{
    if(info == NULL || s_temp_label == NULL) {
        return;
    }

    char buf[16];
    lv_snprintf(buf, sizeof(buf), "%d\xC2\xB0" "C", info->temperature); /* °C */

    lv_label_set_text(s_temp_label, buf);
    lv_label_set_text(s_city_label, info->city ? info->city : "");
    lv_label_set_text(s_desc_label, info->description ? info->description : "");

    const lv_img_dsc_t *icon = weather_icon_for(info->description);
    if(icon) {
        lv_img_set_src(s_icon_img, icon);
        lv_obj_clear_flag(s_icon_img, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_icon_img, LV_OBJ_FLAG_HIDDEN);
    }
}

/* 卡片销毁时清空控件指针，避免旧指针被后续更新误用 */
static void weather_box_deleted_cb(lv_event_t *e)
{
    (void)e;

    s_temp_label = NULL;
    s_city_label = NULL;
    s_desc_label = NULL;
    s_icon_img = NULL;
}

lv_obj_t *weather_box_create(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, BOX_W, BOX_H);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x555555), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_40, 0);
    lv_obj_set_style_radius(box, 20, 0);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_set_style_pad_column(box, 16, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    /* 横向排列：左侧图标，中间大号温度，右侧城市 + 天气描述 */
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 天气图标（40x40 左右，具体尺寸由资源决定），拿到数据前先隐藏 */
    s_icon_img = lv_img_create(box);
    lv_img_set_src(s_icon_img, &sunny);
    lv_obj_add_flag(s_icon_img, LV_OBJ_FLAG_HIDDEN);

    /* 温度 */
    s_temp_label = lv_label_create(box);
    lv_label_set_text(s_temp_label, "--\xC2\xB0" "C");
    lv_obj_set_style_text_font(s_temp_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_temp_label, lv_color_white(), 0);

    /* 右侧文字列 */
    lv_obj_t *col = lv_obj_create(box);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    s_city_label = lv_label_create(col);
    lv_label_set_text(s_city_label, "Conghua");
    lv_obj_set_style_text_font(s_city_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_city_label, lv_color_white(), 0);

    s_desc_label = lv_label_create(col);
    lv_obj_set_style_text_font(s_desc_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_desc_label, lv_color_hex(0xd0d4d8), 0);

    /* 销毁时清空控件指针 */
    lv_obj_add_event_cb(box, weather_box_deleted_cb, LV_EVENT_DELETE, NULL);

    return box;
}
