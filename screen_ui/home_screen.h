/**
 * @file home_screen.h
 * @brief 主页面（应用图标网格）
 */

#ifndef HOME_SCREEN_H
#define HOME_SCREEN_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 显示主页面，并将其加载为当前活动屏幕。
 */
void home_screen_show(void);

#ifdef __cplusplus
}
#endif

#endif /* HOME_SCREEN_H */
