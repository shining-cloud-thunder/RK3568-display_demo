/**
 * @file files_page.h
 * @brief 文件管理页：浏览板子上的真实目录
 */

#ifndef FILES_PAGE_H
#define FILES_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 创建文件管理页（只读浏览）。
 * 返回的屏幕对象由调用方通过 lv_scr_load() 加载。
 */
lv_obj_t *files_page_create(const app_def_t *app);

/* -------------------- 以下接口供 UI 与事件模块内部配合 -------------------- */

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *list;
    lv_obj_t *path_label;
    lv_obj_t *up_btn;
    lv_obj_t *back_btn;
} files_page_ui_t;

/** 绑定控件、注册事件并加载初始目录。 */
void files_page_event_init(const files_page_ui_t *ui);

/** 在列表里加一条普通提示（空目录、无法打开等）。 */
void files_page_ui_add_message(lv_obj_t *list, const char *text);

/**
 * 在列表里加一行文件/目录，返回行对象，供事件模块挂点击回调。
 * size_bytes < 0 表示不显示大小（目录）。
 */
lv_obj_t *files_page_ui_add_row(lv_obj_t *list, const char *name, bool is_dir, long long size_bytes);

#ifdef __cplusplus
}
#endif

#endif /* FILES_PAGE_H */
