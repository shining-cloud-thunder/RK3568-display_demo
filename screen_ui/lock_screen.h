/**
 * @file lock_screen.h
 * @brief 划屏解锁界面（Slide to unlock）
 */

#ifndef LOCK_SCREEN_H
#define LOCK_SCREEN_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 显示划屏解锁界面，并将其加载为当前活动屏幕。
 * @param on_unlock 解锁成功后的回调（可为 NULL）
 */
void lock_screen_show(void (*on_unlock)(void));

#ifdef __cplusplus
}
#endif

#endif /* LOCK_SCREEN_H */
