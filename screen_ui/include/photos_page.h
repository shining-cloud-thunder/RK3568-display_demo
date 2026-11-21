/**
 * @file photos_page.h
 * @brief 相册页：浏览 user_imgs 目录下的图片
 */

#ifndef PHOTOS_PAGE_H
#define PHOTOS_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 创建相册页。
 * 图片从程序工作目录下的 user_imgs/ 读取，支持 png / jpg / jpeg / bmp。
 * 返回的屏幕对象由调用方通过 lv_scr_load() 加载。
 */
lv_obj_t *photos_page_create(const app_def_t *app);

#ifdef __cplusplus
}
#endif

#endif /* PHOTOS_PAGE_H */
