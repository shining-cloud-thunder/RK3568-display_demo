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

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_PAGE_H */
