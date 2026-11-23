/**
 * @file ui_image.h
 * @brief 从文件创建/切换图片，替代把图片转成 C 数组的方式
 *
 * 支持格式取决于 lv_conf.h：
 *   - BMP  : LV_USE_BMP
 *   - PNG  : LV_USE_PNG
 *   - SJPG : LV_USE_SJPG（需要用 lvgl 的 jpg_to_sjpg.py 先转换）
 *
 * 注意：LVGL 8.2 内置解码器不支持原始 .jpg/.jpeg。
 *
 * 路径写法：
 *   ui_image_create(parent, "/root/user_imgs/a.bmp");
 *   ui_image_create(parent, "user_imgs/a.bmp");   // 相对路径也可以
 * 内部会自动补上 LVGL 文件系统的盘符（当前配置是 'A'）。
 */

#ifndef UI_IMAGE_H
#define UI_IMAGE_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 把业务路径转成 LVGL 能识别的路径，并检查文件可读。
 * @param path    输入路径，可带可不带盘符（如 "/root/a.bmp" 或 "A:/root/a.bmp"）
 * @param lv_path 输出缓冲，调用方负责提供
 * @param size    输出缓冲大小（建议 >= 512）
 * @return 文件存在且可读返回 true；否则 false，lv_path 置空
 */
bool ui_image_resolve(const char *path, char *lv_path, size_t size);

/**
 * 从文件创建图片对象。
 * @param parent 父对象
 * @param path   图片路径（BMP/PNG/SJPG）
 * @return 创建成功返回 lv_img 对象；文件不存在或无法解码返回 NULL
 *
 * 注意：图片按原始尺寸显示，不会自动缩放。
 *       需要缩放时请使用与目标尺寸一致的图片文件。
 */
lv_obj_t *ui_image_create(lv_obj_t *parent, const char *path);

/**
 * 从文件创建指定高度的图片（按原始比例缩放）。
 * @param parent        父对象
 * @param path          图片路径（BMP/PNG/SJPG）
 * @param target_height 目标显示高度，宽度按原图比例计算
 * @return 成功返回 lv_img；文件不存在或无法解码返回 NULL
 */
lv_obj_t *ui_image_create_sized(lv_obj_t *parent, const char *path, int target_height);

/**
 * 把已有 lv_img 的图源切换成文件，并缩放到指定高度。
 * @return 成功 true；失败 false（保持原图不变）
 */
bool ui_image_set_sized(lv_obj_t *img, const char *path, int target_height);

/**
 * 把已有 lv_img 的图源切换成文件。
 * @param img  由 lv_img_create 创建的对象
 * @param path 图片路径
 * @return 切换成功 true；失败 false（保持原图不变）
 */
bool ui_image_set_src(lv_obj_t *img, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* UI_IMAGE_H */
