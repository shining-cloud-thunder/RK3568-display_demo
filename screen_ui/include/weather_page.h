/**
 * @file weather_page.h
 * @brief 天气页：当前天气主卡 + 体感/湿度/风速/降水指标卡
 */

#ifndef WEATHER_PAGE_H
#define WEATHER_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 创建天气页。
 * 数据来自 weather_service 的最近快照，页面每秒检查版本号自动刷新。
 */
lv_obj_t *weather_page_create(const app_def_t *app);

/**
 * 主页角标：返回当前温度的短文本（如 "24°"），没有数据时返回 NULL。
 * 返回值指向静态缓冲，可直接传给 lv_label_set_text。
 */
const char *weather_page_badge(void);

/**
 * 按天气描述返回图标文件路径（相对 weather_icons/）。
 * 未知描述返回 unknown.png；description 为 NULL 返回 NULL。
 * 锁屏天气卡片和天气详情页共用。
 */
const char *weather_page_icon_path(const char *description);

/* -------------------- 以下接口供 UI 与事件模块内部配合 -------------------- */

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *city_list;
    lv_obj_t *back_btn;
    lv_obj_t *follow_switch;
    lv_obj_t *follow_label;
    lv_obj_t *crumb_btn;
    lv_obj_t *crumb_label;
    lv_obj_t *index_box;
    lv_obj_t *icon;
    lv_obj_t *city;
    lv_obj_t *desc;
    lv_obj_t *temp;
    lv_obj_t *feels;
    lv_obj_t *humidity;
    lv_obj_t *wind;
    lv_obj_t *precip;
    uint32_t accent;
} weather_page_ui_t;

/** 绑定控件、构建城市列表、注册事件并启动刷新定时器。 */
void weather_page_event_init(const weather_page_ui_t *ui);

/** 在城市/省份列表里加一行，返回行对象供事件模块挂点击回调。 */
lv_obj_t *weather_page_ui_add_city_row(lv_obj_t *list, const char *name);

/** 在右侧字母索引里加一个字母，返回 label 对象供事件模块挂点击回调。 */
lv_obj_t *weather_page_ui_add_index_letter(lv_obj_t *box, char letter);

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_PAGE_H */
