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

#ifdef __cplusplus
}
#endif

#endif /* FILES_PAGE_H */
