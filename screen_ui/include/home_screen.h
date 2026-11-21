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

/* 一个 App 的定义：名称、图标符号、图标底色 */
typedef struct {
    const char *name;
    const char *symbol;
    uint32_t color;
} app_def_t;

/**
 * 显示主页面，并将其加载为当前活动屏幕。
 */
void home_screen_show(void);

/**
 * 点击应用图标的回调（由 home_screen.c 注册到图标按钮上）。
 * 内部执行"同色扩展 + 内容淡入"的打开转场。
 */
void home_screen_app_clicked_cb(lv_event_t *e);

/**
 * 清理主页转场残留状态（重建主页时调用）。
 */
void home_screen_event_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* HOME_SCREEN_H */
