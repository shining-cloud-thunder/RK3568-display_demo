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
    const char *city;         /* 城市名（暂用英文，避免 CJK 字体依赖） */
    int         temperature;  /* 摄氏度 */
    const char *description;  /* 天气描述，如 Clear / Cloudy */
} weather_info_t;

/**
 * 创建天气卡片。
 * 当前使用内置模拟数据（每 4 秒轮换一次），接入真实数据后
 * 删掉内部的 mock timer，改为调用方推送 weather_box_update() 即可。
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
