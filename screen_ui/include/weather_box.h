/**
 * @file weather_box.h
 * @brief 锁屏天气卡片：半透明圆角容器 + 天气图标 + 温度 + 城市/天气描述
 */

#ifndef WEATHER_BOX_H
#define WEATHER_BOX_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 天气数据：后续接网络或传感器时，只要填这个结构体即可 */
typedef struct {
    char        city[32];     /* 城市名（暂用英文，避免 CJK 字体依赖） */
    int         temperature;  /* 摄氏度 */
    const char *description;  /* 天气描述，如 Clear / Cloudy */
    int         feels_like;   /* 体感温度，摄氏度 */
    int         humidity;     /* 相对湿度，% */
    int         wind_speed;   /* 风速，km/h */
    double      precipitation;/* 当前降水量，mm */
    int         is_day;       /* 1 白天，0 夜晚 */
} weather_info_t;

/**
 * 按天气描述选图标，没匹配到返回 NULL（调用方自行隐藏图片）。
 */
const lv_img_dsc_t *weather_icon_for(const char *description);

/**
 * 创建天气卡片（初始为占位显示，数据由调用方通过 weather_box_update() 推送）。
 */
lv_obj_t *weather_box_create(lv_obj_t *parent);

/**
 * 更新卡片内容。
 */
void weather_box_update(const weather_info_t *info);

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_BOX_H */
