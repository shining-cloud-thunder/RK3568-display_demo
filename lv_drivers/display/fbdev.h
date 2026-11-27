/**
 * @file fbdev.h
 *
 */

#ifndef FBDEV_H
#define FBDEV_H

#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      INCLUDES
 *********************/
#ifndef LV_DRV_NO_CONF
#ifdef LV_CONF_INCLUDE_SIMPLE
#include "lv_drv_conf.h"
#else
#include "../../lv_drv_conf.h"
#endif
#endif

#if USE_FBDEV || USE_BSD_FBDEV

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 * GLOBAL PROTOTYPES
 **********************/
void fbdev_init(void);
void fbdev_exit(void);
void fbdev_flush(lv_disp_drv_t * drv, const lv_area_t * area, lv_color_t * color_p);

/**
 * 挂起/恢复 flush。
 * 播放视频时 kmssink 会接管 DRM 显示并切换模式，此时继续往旧映射里写会导致段错误，
 * 挂起后 flush 只回 dummy ready，不再碰 framebuffer。
 * @param suspended true 挂起，false 恢复
 */
void fbdev_set_suspended(bool suspended);

/**
 * 把显示切回 fbdev 自己的 framebuffer（不重新 mmap）。
 * 用于视频进程（kmssink）退出后抢回 CRTC，返回是否至少有一个 ioctl 成功。
 */
bool fbdev_restore_screen(void);

/**
 * 把整块 framebuffer 刷成黑色（播放前调用，避免黑边处露出页面内容）。
 */
void fbdev_clear(void);
void fbdev_get_sizes(uint32_t *width, uint32_t *height);
/**
 * Set the X and Y offset in the variable framebuffer info.
 * @param xoffset horizontal offset
 * @param yoffset vertical offset
 */
void fbdev_set_offset(uint32_t xoffset, uint32_t yoffset);


/**********************
 *      MACROS
 **********************/

#endif  /*USE_FBDEV*/

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /*FBDEV_H*/
