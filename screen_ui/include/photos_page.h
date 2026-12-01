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

/**
 * 主页角标：返回 user_imgs 里的照片数量文本（如 "8"），没有照片时返回 NULL。
 * 返回值指向静态缓冲，可直接传给 lv_label_set_text。
 */
const char *photos_page_badge(void);

/* -------------------- 以下接口供 UI 与事件模块内部配合 -------------------- */

#define PHOTOS_THUMB_W 216
#define PHOTOS_THUMB_H 168
#define PHOTOS_PER_PAGE 8

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *grid;
    lv_obj_t *empty_box;
    lv_obj_t *page_label;
    lv_obj_t *count_label;
    lv_obj_t *prev_btn;
    lv_obj_t *next_btn;
    lv_obj_t *back_btn;
} photos_page_ui_t;

typedef struct {
    lv_obj_t *root;
    lv_obj_t *img;
    lv_obj_t *err;
    lv_obj_t *title;
    lv_obj_t *index;
    lv_obj_t *back;
    lv_obj_t *prev;
    lv_obj_t *next;
    lv_obj_t *del;
} photos_page_viewer_ui_t;

/** 绑定控件、扫描目录并加载第一页。 */
void photos_page_event_init(const photos_page_ui_t *ui);

/** 在网格里加一张缩略图卡片，返回卡片对象供事件模块挂点击回调。 */
lv_obj_t *photos_page_ui_add_tile(lv_obj_t *grid, const char *name, const lv_img_dsc_t *thumb);

/** 创建整屏大图查看层，控件指针写入 viewer，事件由调用方注册。 */
void photos_page_ui_viewer_create(lv_obj_t *parent, photos_page_viewer_ui_t *viewer);

#ifdef __cplusplus
}
#endif

#endif /* PHOTOS_PAGE_H */
