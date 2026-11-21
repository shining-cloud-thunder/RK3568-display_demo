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

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_PAGE_H */
