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

/* 一个 App 的定义：名称、图标符号、图标底色、页面创建函数、可选角标 */
typedef struct app_def_t app_def_t;

struct app_def_t {
    const char *name;
    const char *symbol;
    uint32_t color;
    /**
     * 创建该 App 的页面；返回 NULL 或为 NULL 时打开统一的 Coming soon 占位页。
     * 新增 App 只需要在主页的 s_apps 表里加一行，并实现这个函数。
     */
    lv_obj_t *(*create)(const app_def_t *app);
    /**
     * 可选：图标右上角的实时角标（如天气温度、照片数量）。
     * 返回 NULL 表示不显示角标。
     */
    const char *(*badge)(void);
};

/**
 * 显示主页面，并将其加载为当前活动屏幕。
 */
void home_screen_show(void);

/* 每页 App 数量（布局与翻页逻辑共用） */
#define HOME_APPS_PER_PAGE 8

/* -------------------- 以下接口供 UI 与事件模块内部配合 -------------------- */

/** 主页总页数（由应用表长度推导）。 */
int home_screen_page_count(void);

/** 清空并重建某一页的应用卡片（布局函数，由事件模块翻页时调用）。 */
void home_screen_build_tiles(lv_obj_t *grid, int page);

/**
 * 绑定主页控件、注册事件、启动时间/天气刷新与待机翻页逻辑。
 * 必须在所有控件创建完成之后调用。
 */
void home_screen_event_init(lv_obj_t *screen, lv_obj_t *grid,
                            lv_obj_t *time_label, lv_obj_t *date_label,
                            lv_obj_t *weather_temp, lv_obj_t *weather_desc,
                            lv_obj_t **dots, int dot_count);

/** 主页销毁时调用：停掉定时器并清空控件指针。 */
void home_screen_event_deinit(void);

/** 右上角锁屏按钮的回调（由 UI 注册到按钮上）。 */
void home_screen_lock_btn_cb(lv_event_t *e);

/**
 * 点击应用图标的回调（由 home_screen.c 注册到图标按钮上）。
 * 内部执行"同色扩展 + 内容淡入"的打开转场。
 */
void home_screen_app_clicked_cb(lv_event_t *e);

/**
 * 清理主页转场残留状态（重建主页时调用）。
 */
void home_screen_event_reset(void);

/**
 * 关闭当前 App 并逆向播放"同色遮罩收缩回图标"的转场。
 * app_page 为当前 App 页面对象，函数内部会切回主页并删除它。
 */
void home_screen_close_app(lv_obj_t *app_page);

#ifdef __cplusplus
}
#endif

#endif /* HOME_SCREEN_H */
