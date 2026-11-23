/**
 * @file ui_image.c
 * @brief 图片文件接口实现：路径规范化 + 存在性检查 + 创建/切换 lv_img
 *
 * 原理：LVGL 的 lv_img 本身支持把“路径字符串”作为图源，
 * 只要 lv_conf.h 打开了对应的文件系统驱动和解码器。
 * 这里只是把路径整理好并做一次可读性检查，避免界面显示空白。
 */

#include "../include/ui_image.h"

#include <stdio.h>
#include <string.h>

/* 当前项目用的是 stdio 驱动；如果以后换 posix/fatfs，这里也能自动跟随 */
#if LV_USE_FS_STDIO
    #define UI_IMAGE_FS_LETTER LV_FS_STDIO_LETTER
#elif LV_USE_FS_POSIX
    #define UI_IMAGE_FS_LETTER LV_FS_POSIX_LETTER
#elif LV_USE_FS_FATFS
    #define UI_IMAGE_FS_LETTER LV_FS_FATFS_LETTER
#else
    #error "ui_image: 需要在 lv_conf.h 中启用一个 LV_USE_FS_xxx 文件系统驱动"
#endif

/* 已经带盘符的路径（如 "A:/root/a.bmp"）不再重复添加 */
static bool has_drive_letter(const char *path)
{
    return path[0] != '\0' && path[1] == ':';
}

bool ui_image_resolve(const char *path, char *lv_path, size_t size)
{
    if(path == NULL || path[0] == '\0' || lv_path == NULL || size == 0) {
        return false;
    }

    if(has_drive_letter(path)) {
        if(strlen(path) >= size) {
            lv_path[0] = '\0';
            return false;
        }
        snprintf(lv_path, size, "%s", path);
    } else {
        /* 留一位给盘符和冒号 */
        if(strlen(path) + 2 >= size) {
            lv_path[0] = '\0';
            return false;
        }
        snprintf(lv_path, size, "%c:%s", (char)UI_IMAGE_FS_LETTER, path);
    }

    /* 打不开就当失败，调用方可以回退到默认图 */
    lv_fs_file_t file;
    if(lv_fs_open(&file, lv_path, LV_FS_MODE_RD) != LV_FS_RES_OK) {
        lv_path[0] = '\0';
        return false;
    }
    lv_fs_close(&file);

    return true;
}

lv_obj_t *ui_image_create(lv_obj_t *parent, const char *path)
{
    if(parent == NULL) {
        return NULL;
    }

    char lv_path[512];
    if(!ui_image_resolve(path, lv_path, sizeof(lv_path))) {
        return NULL;
    }

    lv_obj_t *img = lv_img_create(parent);
    if(img == NULL) {
        return NULL;
    }

    lv_img_set_src(img, lv_path);
    return img;
}

bool ui_image_set_src(lv_obj_t *img, const char *path)
{
    if(img == NULL) {
        return false;
    }

    char lv_path[512];
    if(!ui_image_resolve(path, lv_path, sizeof(lv_path))) {
        return false;
    }

    lv_img_set_src(img, lv_path);
    return true;
}
