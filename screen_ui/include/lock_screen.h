/**
 * @file lock_screen.h
 * @brief 划屏解锁界面（Slide to unlock）
 */

#ifndef LOCK_SCREEN_H
#define LOCK_SCREEN_H

#include "lvgl/lvgl.h"
#include "weather_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 显示划屏解锁界面，并将其加载为当前活动屏幕。
 * @param on_unlock 解锁成功后的回调（可为 NULL）
 */
void lock_screen_show(void (*on_unlock)(void));

/**
 * 绑定锁屏控件、重置解锁状态，并注册滑块事件与时间刷新定时器。
 * 由 lock_screen.c 在创建完控件后调用。
 */
void lock_screen_event_init(lv_obj_t *slider, lv_obj_t *hint_label,
                            lv_obj_t *time_label, lv_obj_t *date_label,
                            lv_obj_t *weather_icon, lv_obj_t *weather_temp,
                            lv_obj_t *weather_city, lv_obj_t *weather_desc,
                            void (*on_unlock)(void));

/**
 * 更新锁屏天气卡片（由天气服务或 main 的后台刷新回调调用）。
 * 数据所属城市与当前锁屏城市不一致时会被忽略。
 */
void lock_screen_weather_update(const weather_info_t *info);

/**
 * 按当前锁屏城市同步卡片：城市名直接取自锁屏位置（不依赖网络），
 * 没有对应数据时显示占位符。由 main 的定时器和锁屏初始化调用。
 */
void lock_screen_weather_sync_location(void);

/**
 * 锁屏销毁时调用：停掉时间刷新定时器并清空控件指针，
 * 避免下次重建锁屏前定时器访问已释放的 label。
 */
void lock_screen_event_deinit(void);

/**
 * 滑块松手回调：判定解锁或回弹（注册到 LV_EVENT_RELEASED）。
 */
void lock_screen_slider_released_cb(lv_event_t *e);

/**
 * 滑块值变化回调：随拖动进度淡出槽内提示文字（注册到 LV_EVENT_VALUE_CHANGED）。
 */
void lock_screen_slider_value_cb(lv_event_t *e);

/**
 * 定时刷新时间/日期（注册为 1s 周期的 lv_timer）。
 */
void lock_screen_update_time_cb(lv_timer_t *t);

#ifdef __cplusplus
}
#endif

#endif /* LOCK_SCREEN_H */
