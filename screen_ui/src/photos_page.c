/**
 * @file photos_page.c
 * @brief 相册页：缩略图网格 + 大图查看，图片来自 user_imgs 目录
 *
 * 布局（1024x600）：
 *   0   ~ 72  顶部同色标题条（返回 + Photos + 照片数 + 翻页）
 *   72  ~ 600 缩略图网格（4 列 × 2 行，每页 8 张）
 *
 * 解码策略（结果统一转成 LV_IMG_CF_TRUE_COLOR 的 lv_img_dsc_t）：
 *   - jpg/jpeg：直接用 LVGL 内置的 tjpgd 解码，按 1/8 ~ 1/1 降采样输出，
 *     解码缓冲只与目标尺寸有关，与照片原始分辨率无关；
 *   - png/bmp：走 LVGL 解码器，逐行/整幅读取后按最近邻缩放到目标尺寸。
 *   这样网格里用的是我们自己生成的小图缓冲，滚动/重绘时不会再反复解码原图。
 *
 * 注意：LVGL 的 lv_img_header_t 里 w/h 只有 11 位，原图超过 2047 像素时
 * 解码器返回的尺寸会被截断，所以 png/bmp 的真实尺寸由这里自行读文件头获取。
 */

#include "../include/photos_page.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "lvgl/src/extra/libs/sjpg/tjpgd.h"

#define PHOTO_DIR "user_imgs"      /* 相对程序工作目录的图片目录 */
#define PHOTO_DIR_LEN (sizeof(PHOTO_DIR) - 1)
#define PHOTO_MAX 64               /* 最多扫描多少张图片 */
#define NAME_LEN 160               /* 文件名缓冲长度 */

#define SCREEN_W 1024
#define SCREEN_H 600

#define HEADER_H 72
#define PER_PAGE 8                 /* 每页 4 列 × 2 行 */
#define GRID_GAP 16
#define TILE_W 232
#define TILE_H 206
#define THUMB_W 216
#define THUMB_H 168

#define COLOR_BG 0x0f1115
#define COLOR_CARD 0x1b1f26
#define COLOR_CARD_PRESSED 0x232a33
#define COLOR_SUB_TEXT 0x8d939b

#define JPEG_WORKBUF_SIZE 4096     /* TJpgDec 推荐的工作池大小 */

typedef struct {
    char name[NAME_LEN];
} photo_t;

/* ------------------------------ 页面状态 ------------------------------ */

static photo_t s_photos[PHOTO_MAX];
static int s_photo_count = 0;
static int s_page_count = 1;
static int s_page_index = 0;

static lv_obj_t *s_page = NULL;
static lv_obj_t *s_grid = NULL;
static lv_obj_t *s_page_label = NULL;
static lv_obj_t *s_count_label = NULL;
static lv_obj_t *s_empty_box = NULL;

/* 当前页缩略图缓冲；切页时整体释放，避免多页图片同时占内存 */
static lv_img_dsc_t s_thumbs[PER_PAGE];

/* 逐个加载缩略图的定时器，让界面先出来再慢慢填充 */
static lv_timer_t *s_load_timer = NULL;
static int s_load_slot = 0;

/* 大图查看层 */
static lv_obj_t *s_viewer = NULL;
static lv_obj_t *s_viewer_img = NULL;
static lv_obj_t *s_viewer_err = NULL;
static lv_obj_t *s_viewer_title = NULL;
static lv_obj_t *s_viewer_index = NULL;
static lv_obj_t *s_viewer_prev = NULL;
static lv_obj_t *s_viewer_next = NULL;
static lv_img_dsc_t s_viewer_dsc;
static int s_viewer_pos = -1;

static bool load_image(const char *name, int max_w, int max_h, lv_img_dsc_t *out);
static void page_show(int page);
static void viewer_open(int pos);

/* ------------------------------ 通用小工具 ------------------------------ */

/*
 * 等比缩放到不超过 max_w × max_h 的尺寸；原图比目标小时保持原尺寸（不放大）。
 */
static void fit_dims(int iw, int ih, int max_w, int max_h, int *ow, int *oh)
{
    if(iw <= max_w && ih <= max_h) {
        *ow = iw;
        *oh = ih;
        return;
    }

    if((int64_t)max_w * ih <= (int64_t)max_h * iw) {
        /* 宽度先顶到上限 */
        *ow = max_w;
        *oh = (int)((int64_t)ih * max_w / iw);
    } else {
        /* 高度先顶到上限 */
        *oh = max_h;
        *ow = (int)((int64_t)iw * max_h / ih);
    }

    if(*ow < 1) *ow = 1;
    if(*oh < 1) *oh = 1;
}

/* 后缀比较，忽略大小写 */
static bool has_ext(const char *name, const char *ext)
{
    size_t name_len = strlen(name);
    size_t ext_len = strlen(ext);

    return name_len >= ext_len && strcasecmp(name + name_len - ext_len, ext) == 0;
}

/* 释放我们自己生成的图像缓冲，并把描述符复位 */
static void free_dsc(lv_img_dsc_t *dsc)
{
    if(dsc->data) {
        lv_mem_free((void *)dsc->data);
        dsc->data = NULL;
    }

    dsc->data_size = 0;
    dsc->header.always_zero = 0;
    dsc->header.cf = LV_IMG_CF_UNKNOWN;
    dsc->header.w = 0;
    dsc->header.h = 0;
}

/* ------------------------------ 尺寸探测 ------------------------------ */

/* PNG：宽高在固定位置 [16..23]，大端 32 位 */
static bool probe_png_size(const char *fs_path, int *w, int *h)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    uint8_t buf[24];
    FILE *f = fopen(fs_path, "rb");

    if(f == NULL) {
        return false;
    }

    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    if(n < sizeof(buf) || memcmp(buf, sig, sizeof(sig)) != 0) {
        return false;
    }

    *w = (buf[16] << 24) | (buf[17] << 16) | (buf[18] << 8) | buf[19];
    *h = (buf[20] << 24) | (buf[21] << 16) | (buf[22] << 8) | buf[23];

    return *w > 0 && *h > 0;
}

/* BMP：宽高在文件头偏移 18/22，小端；这里只接受 24/32 位真彩色 */
static bool probe_bmp_size(const char *fs_path, int *w, int *h)
{
    uint8_t buf[30];
    FILE *f = fopen(fs_path, "rb");

    if(f == NULL) {
        return false;
    }

    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    if(n < sizeof(buf) || buf[0] != 'B' || buf[1] != 'M') {
        return false;
    }

    int32_t bw = (int32_t)((uint32_t)buf[18] | ((uint32_t)buf[19] << 8) |
                           ((uint32_t)buf[20] << 16) | ((uint32_t)buf[21] << 24));
    int32_t bh = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23] << 8) |
                           ((uint32_t)buf[24] << 16) | ((uint32_t)buf[25] << 24));
    uint16_t bpp = (uint16_t)(buf[28] | (buf[29] << 8));

    if(bh < 0) {
        bh = -bh;                  /* 高度为负表示自上而下存储 */
    }
    if(bpp != 24 && bpp != 32) {
        return false;
    }

    *w = bw;
    *h = bh;

    return *w > 0 && *h > 0;
}

/* ------------------------------ JPEG 解码 ------------------------------ */

typedef struct {
    lv_fs_file_t file;
    lv_img_dsc_t *out;
    int sw;                        /* tjpgd 降采样后的源尺寸 */
    int sh;
    int dw;                        /* 最终目标尺寸 */
    int dh;
} jpeg_ctx_t;

/* tjpgd 输入回调：直接读板子上的文件 */
static size_t jpeg_read_cb(JDEC *jd, uint8_t *buf, size_t len)
{
    jpeg_ctx_t *ctx = (jpeg_ctx_t *)jd->device;

    if(buf != NULL) {
        uint32_t rn = 0;
        if(lv_fs_read(&ctx->file, buf, (uint32_t)len, &rn) != LV_FS_RES_OK) {
            return 0;
        }
        return rn;
    }

    /* buf 为空表示跳过 len 字节 */
    uint32_t pos = 0;
    lv_fs_tell(&ctx->file, &pos);
    lv_fs_seek(&ctx->file, pos + (uint32_t)len, LV_FS_SEEK_SET);
    return len;
}

/* tjpgd 输出回调：把解码出来的 RGB888 像素按最近邻写进目标缓冲 */
static int jpeg_out_cb(JDEC *jd, void *data, JRECT *rect)
{
    jpeg_ctx_t *ctx = (jpeg_ctx_t *)jd->device;
    const uint8_t *src = (const uint8_t *)data;
    lv_color_t *dst = (lv_color_t *)ctx->out->data;
    int row_w = rect->right - rect->left + 1;

    for(int y = rect->top; y <= rect->bottom; y++) {
        int dy = (int)((int64_t)y * ctx->dh / ctx->sh);
        const uint8_t *p = src;

        if(dy >= ctx->dh) {
            dy = ctx->dh - 1;
        }

        for(int x = rect->left; x <= rect->right; x++) {
            int dx = (int)((int64_t)x * ctx->dw / ctx->sw);
            if(dx >= ctx->dw) {
                dx = ctx->dw - 1;
            }

            dst[(size_t)dy * (size_t)ctx->dw + (size_t)dx] =
                lv_color_make(p[0], p[1], p[2]);
            p += 3;
        }

        src += (size_t)row_w * 3;
    }

    return 1;                      /* 返回 0 会中断解码 */
}

static bool load_jpeg(const char *lv_path, int max_w, int max_h, lv_img_dsc_t *out)
{
    static uint8_t workbuf[JPEG_WORKBUF_SIZE];
    jpeg_ctx_t ctx;
    JDEC jd;

    memset(&ctx, 0, sizeof(ctx));
    if(lv_fs_open(&ctx.file, lv_path, LV_FS_MODE_RD) != LV_FS_RES_OK) {
        return false;
    }

    if(jd_prepare(&jd, jpeg_read_cb, workbuf, sizeof(workbuf), &ctx) != JDR_OK) {
        lv_fs_close(&ctx.file);
        return false;
    }

    int iw = jd.width;
    int ih = jd.height;
    int tw = 0;
    int th = 0;
    fit_dims(iw, ih, max_w, max_h, &tw, &th);

    /*
     * 选择最大的降采样比例（1/8、1/4、1/2），但降采样后的尺寸仍要
     * 不小于目标尺寸，保证后面只是缩小采样、不会放大变糊。
     */
    int scale = 0;
    for(int s = 3; s > 0; s--) {
        if((iw >> s) >= tw && (ih >> s) >= th) {
            scale = s;
            break;
        }
    }

    ctx.sw = iw >> scale;
    ctx.sh = ih >> scale;
    ctx.dw = tw;
    ctx.dh = th;
    if(ctx.sw < 1 || ctx.sh < 1) {
        lv_fs_close(&ctx.file);
        return false;
    }

    lv_color_t *pix = lv_mem_alloc((size_t)ctx.dw * (size_t)ctx.dh * sizeof(lv_color_t));
    if(pix == NULL) {
        lv_fs_close(&ctx.file);
        return false;
    }
    /* tjpgd 按 MCU 输出，边缘可能有一两个像素没被写到，先铺黑避免花屏 */
    memset(pix, 0, (size_t)ctx.dw * (size_t)ctx.dh * sizeof(lv_color_t));

    ctx.out = out;
    out->data = (const uint8_t *)pix;

    JRESULT rc = jd_decomp(&jd, jpeg_out_cb, (uint8_t)scale);
    lv_fs_close(&ctx.file);

    if(rc != JDR_OK) {
        lv_mem_free(pix);
        out->data = NULL;
        return false;
    }

    out->header.always_zero = 0;
    out->header.cf = LV_IMG_CF_TRUE_COLOR;
    out->header.w = (lv_coord_t)ctx.dw;
    out->header.h = (lv_coord_t)ctx.dh;
    out->data_size = (uint32_t)((size_t)ctx.dw * (size_t)ctx.dh * sizeof(lv_color_t));

    return true;
}

/* ------------------------------ PNG / BMP 解码 ------------------------------ */

/*
 * 用 LVGL 解码器打开图片，再按行采样缩放到目标尺寸。
 * iw/ih 必须传真实尺寸（11 位的 header 存不下大于 2047 的宽高）。
 */
static bool load_with_lvgl(const char *lv_path, int iw, int ih,
                           int max_w, int max_h, lv_img_dsc_t *out)
{
    lv_img_decoder_dsc_t dsc;
    int dw = 0;
    int dh = 0;

    if(iw < 1 || ih < 1) {
        return false;
    }

    if(lv_img_decoder_open(&dsc, lv_path, lv_color_white(), 0) != LV_RES_OK) {
        return false;
    }

    fit_dims(iw, ih, max_w, max_h, &dw, &dh);

    lv_color_t *pix = lv_mem_alloc((size_t)dw * (size_t)dh * sizeof(lv_color_t));
    if(pix == NULL) {
        lv_img_decoder_close(&dsc);
        return false;
    }
    memset(pix, 0, (size_t)dw * (size_t)dh * sizeof(lv_color_t));

    /*
     * 有的解码器（PNG）一次给出整幅数据，有的（BMP）只能逐行读。
     * 逐行读时准备一行 4 字节/像素的缓冲。
     */
    uint8_t *row = NULL;
    if(dsc.img_data == NULL) {
        row = lv_mem_alloc((size_t)iw * sizeof(lv_color_t));
        if(row == NULL) {
            lv_mem_free(pix);
            lv_img_decoder_close(&dsc);
            return false;
        }
    }

    bool ok = true;
    for(int y = 0; y < dh && ok; y++) {
        int sy = (int)((int64_t)y * ih / dh);
        const uint8_t *src_row;

        if(dsc.img_data != NULL) {
            src_row = dsc.img_data + (size_t)sy * (size_t)iw * sizeof(lv_color_t);
        } else {
            if(lv_img_decoder_read_line(&dsc, 0, (lv_coord_t)sy, (lv_coord_t)iw, row) != LV_RES_OK) {
                ok = false;
                break;
            }
            src_row = row;
        }

        lv_color_t *dst_row = pix + (size_t)y * (size_t)dw;
        for(int x = 0; x < dw; x++) {
            int sx = (int)((int64_t)x * iw / dw);
            memcpy(&dst_row[x], src_row + (size_t)sx * sizeof(lv_color_t), sizeof(lv_color_t));
        }
    }

    if(row != NULL) {
        lv_mem_free(row);
    }
    lv_img_decoder_close(&dsc);

    if(!ok) {
        lv_mem_free(pix);
        return false;
    }

    out->header.always_zero = 0;
    out->header.cf = LV_IMG_CF_TRUE_COLOR;
    out->header.w = (lv_coord_t)dw;
    out->header.h = (lv_coord_t)dh;
    out->data = (const uint8_t *)pix;
    out->data_size = (uint32_t)((size_t)dw * (size_t)dh * sizeof(lv_color_t));

    return true;
}

/* 按后缀选择解码器，把 name 对应的图片缩放到不超过 max_w × max_h */
static bool load_image(const char *name, int max_w, int max_h, lv_img_dsc_t *out)
{
    char fs_path[NAME_LEN + 16];
    char lv_path[NAME_LEN + 24];
    int iw = 0;
    int ih = 0;

    out->data = NULL;
    snprintf(fs_path, sizeof(fs_path), "%s/%s", PHOTO_DIR, name);
    snprintf(lv_path, sizeof(lv_path), "A:%s", fs_path);

    if(has_ext(name, ".jpg") || has_ext(name, ".jpeg")) {
        return load_jpeg(lv_path, max_w, max_h, out);
    }

    if(has_ext(name, ".png")) {
        if(!probe_png_size(fs_path, &iw, &ih)) {
            return false;
        }
    } else if(has_ext(name, ".bmp")) {
        if(!probe_bmp_size(fs_path, &iw, &ih)) {
            return false;
        }
    } else {
        return false;
    }

    return load_with_lvgl(lv_path, iw, ih, max_w, max_h, out);
}

/* ------------------------------ 目录扫描 ------------------------------ */

static int photo_cmp(const void *a, const void *b)
{
    return strcasecmp(((const photo_t *)a)->name, ((const photo_t *)b)->name);
}

static void scan_photos(void)
{
    s_photo_count = 0;
    s_page_count = 1;
    s_page_index = 0;

    DIR *dir = opendir(PHOTO_DIR);
    if(dir == NULL) {
        return;
    }

    struct dirent *de;
    while((de = readdir(dir)) != NULL && s_photo_count < PHOTO_MAX) {
        size_t name_len = strlen(de->d_name);

        /* 跳过 . / ..、隐藏文件，以及长到放不下的名字 */
        if(de->d_name[0] == '.' || name_len >= NAME_LEN) {
            continue;
        }

        if(!has_ext(de->d_name, ".png") && !has_ext(de->d_name, ".jpg") &&
           !has_ext(de->d_name, ".jpeg") && !has_ext(de->d_name, ".bmp")) {
            continue;
        }

        /* 只保留普通文件；手拼路径避免编译器报 snprintf 可能截断 */
        char fs_path[PHOTO_DIR_LEN + 1 + NAME_LEN];
        struct stat st;

        memcpy(fs_path, PHOTO_DIR, PHOTO_DIR_LEN);
        fs_path[PHOTO_DIR_LEN] = '/';
        memcpy(fs_path + PHOTO_DIR_LEN + 1, de->d_name, name_len + 1);

        if(stat(fs_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }

        memcpy(s_photos[s_photo_count].name, de->d_name, name_len + 1);
        s_photo_count++;
    }
    closedir(dir);

    qsort(s_photos, (size_t)s_photo_count, sizeof(photo_t), photo_cmp);

    if(s_photo_count > 0) {
        s_page_count = (s_photo_count + PER_PAGE - 1) / PER_PAGE;
    }
}

/* ------------------------------ 缩略图网格 ------------------------------ */

static void tile_clicked_cb(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if(index >= 0 && index < s_photo_count) {
        viewer_open(index);
    }
}

static void create_tile(int photo_index, int slot)
{
    lv_obj_t *tile = lv_obj_create(s_grid);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_CARD_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_radius(tile, 16, 0);
    lv_obj_set_style_pad_all(tile, 8, 0);
    lv_obj_add_event_cb(tile, tile_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)photo_index);

    /* 缩略图区域：固定 216×168，图片按比例缩放后居中 */
    lv_obj_t *area = lv_obj_create(tile);
    lv_obj_remove_style_all(area);
    lv_obj_set_size(area, THUMB_W, THUMB_H);
    lv_obj_set_pos(area, 0, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    /*
     * lv_obj 默认是可点击的，如果不清掉，点在图片上时事件会被这个容器吃掉，
     * 只有点卡片四周的留白才会触发整卡片的点击。清掉后点击可以穿透到 tile。
     */
    lv_obj_clear_flag(area, LV_OBJ_FLAG_CLICKABLE);

    if(load_image(s_photos[photo_index].name, THUMB_W, THUMB_H, &s_thumbs[slot])) {
        lv_obj_t *img = lv_img_create(area);
        lv_img_set_src(img, &s_thumbs[slot]);
        lv_obj_center(img);
    } else {
        lv_obj_t *icon = lv_label_create(area);
        lv_label_set_text(icon, LV_SYMBOL_IMAGE);
        lv_obj_set_style_text_font(icon, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(icon, lv_color_hex(0x4a515c), 0);
        lv_obj_center(icon);
    }

    /* 文件名：一行，超出显示省略号 */
    lv_obj_t *name = lv_label_create(tile);
    lv_label_set_text(name, s_photos[photo_index].name);
    lv_obj_set_width(name, THUMB_W);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0xb8bec6), 0);
    lv_obj_align(name, LV_ALIGN_BOTTOM_MID, 0, 0);
}

/* 每 15ms 解一张缩略图，避免一次性卡住界面 */
static void load_tick_cb(lv_timer_t *t)
{
    int first = s_page_index * PER_PAGE;
    int count = s_photo_count - first;

    if(count > PER_PAGE) {
        count = PER_PAGE;
    }

    if(s_grid == NULL || s_load_slot >= count) {
        lv_timer_del(t);
        s_load_timer = NULL;
        return;
    }

    create_tile(first + s_load_slot, s_load_slot);
    s_load_slot++;

    if(s_load_slot >= count) {
        lv_timer_del(t);
        s_load_timer = NULL;
    }
}

static void update_nav(void)
{
    if(s_photo_count == 0) {
        lv_label_set_text(s_page_label, "0 / 0");
        lv_label_set_text(s_count_label, "No photos");
        lv_obj_clear_flag(s_empty_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_label_set_text_fmt(s_page_label, "%d / %d", s_page_index + 1, s_page_count);
    lv_label_set_text_fmt(s_count_label, "%d photos", s_photo_count);
    lv_obj_add_flag(s_empty_box, LV_OBJ_FLAG_HIDDEN);
}

static void page_show(int page)
{
    if(page < 0) {
        page = 0;
    }
    if(page >= s_page_count) {
        page = s_page_count - 1;
    }
    s_page_index = page;

    if(s_load_timer != NULL) {
        lv_timer_del(s_load_timer);
        s_load_timer = NULL;
    }

    /* 先删掉引用旧缩略图的控件，再释放缓冲 */
    lv_obj_clean(s_grid);
    for(int i = 0; i < PER_PAGE; i++) {
        free_dsc(&s_thumbs[i]);
    }
    s_load_slot = 0;

    update_nav();

    if(s_photo_count == 0) {
        return;
    }

    s_load_timer = lv_timer_create(load_tick_cb, 15, NULL);
}

static void prev_page_cb(lv_event_t *e)
{
    (void)e;
    if(s_page_index > 0) {
        page_show(s_page_index - 1);
    }
}

static void next_page_cb(lv_event_t *e)
{
    (void)e;
    if(s_page_index < s_page_count - 1) {
        page_show(s_page_index + 1);
    }
}

/* ------------------------------ 大图查看 ------------------------------ */

static void viewer_show(int pos)
{
    if(s_viewer_img == NULL || pos < 0 || pos >= s_photo_count) {
        return;
    }

    s_viewer_pos = pos;

    /* 先隐藏控件（不再绘制旧图），再释放旧缓冲 */
    lv_obj_add_flag(s_viewer_img, LV_OBJ_FLAG_HIDDEN);
    free_dsc(&s_viewer_dsc);
    lv_obj_add_flag(s_viewer_err, LV_OBJ_FLAG_HIDDEN);

    lv_label_set_text(s_viewer_title, s_photos[pos].name);
    lv_label_set_text_fmt(s_viewer_index, "%d / %d", pos + 1, s_photo_count);

    if(pos <= 0) {
        lv_obj_add_state(s_viewer_prev, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_viewer_prev, LV_STATE_DISABLED);
    }

    if(pos >= s_photo_count - 1) {
        lv_obj_add_state(s_viewer_next, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_viewer_next, LV_STATE_DISABLED);
    }

    /* 预留顶部栏和左右按钮的空间，尽量把图放大 */
    if(load_image(s_photos[pos].name, 860, 496, &s_viewer_dsc)) {
        lv_img_set_src(s_viewer_img, &s_viewer_dsc);
        lv_obj_clear_flag(s_viewer_img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_viewer_err, LV_OBJ_FLAG_HIDDEN);
    }
}

static void viewer_nav_cb(lv_event_t *e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    viewer_show(s_viewer_pos + step);
}

static void viewer_close_cb(lv_event_t *e)
{
    (void)e;
    if(s_viewer != NULL) {
        lv_obj_del(s_viewer);
    }
}

static void viewer_deleted_cb(lv_event_t *e)
{
    (void)e;

    free_dsc(&s_viewer_dsc);
    s_viewer = NULL;
    s_viewer_img = NULL;
    s_viewer_err = NULL;
    s_viewer_title = NULL;
    s_viewer_index = NULL;
    s_viewer_prev = NULL;
    s_viewer_next = NULL;
    s_viewer_pos = -1;
}

/* 顶部栏用的小返回按钮（和文件页、天气页保持一致） */
static lv_obj_t *create_back_btn(lv_obj_t *parent, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 56, 56);
    lv_obj_align(btn, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *arrow = lv_label_create(btn);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    return btn;
}

/* 图片左右两侧的翻页按钮 */
static lv_obj_t *create_side_btn(lv_obj_t *parent, bool right, lv_event_cb_t cb, int step)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 56, 104);
    lv_obj_align(btn, right ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, right ? -8 : 8, 28);
    lv_obj_set_style_bg_color(btn, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_50, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_opa(btn, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)(intptr_t)step);

    lv_obj_t *arrow = lv_label_create(btn);
    lv_label_set_text(arrow, right ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    return btn;
}

static void viewer_open(int pos)
{
    if(s_viewer != NULL || pos < 0 || pos >= s_photo_count) {
        return;
    }

    /* 整屏遮罩层：盖住网格，同时吃掉对下层的点击 */
    s_viewer = lv_obj_create(s_page);
    lv_obj_remove_style_all(s_viewer);
    lv_obj_set_size(s_viewer, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_viewer, 0, 0);
    lv_obj_set_style_bg_color(s_viewer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_viewer, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_viewer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_viewer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_viewer, viewer_deleted_cb, LV_EVENT_DELETE, NULL);

    /* 顶部栏 */
    lv_obj_t *bar = lv_obj_create(s_viewer);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCREEN_W, 56);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x0d1014), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_90, 0);

    create_back_btn(bar, viewer_close_cb, NULL);

    s_viewer_title = lv_label_create(bar);
    lv_label_set_text(s_viewer_title, "");
    lv_obj_set_width(s_viewer_title, 640);
    lv_label_set_long_mode(s_viewer_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_viewer_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_viewer_title, lv_color_hex(0xe6e8ea), 0);
    lv_obj_align(s_viewer_title, LV_ALIGN_LEFT_MID, 72, 0);

    s_viewer_index = lv_label_create(bar);
    lv_label_set_text(s_viewer_index, "");
    lv_obj_set_style_text_font(s_viewer_index, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_viewer_index, lv_color_hex(COLOR_SUB_TEXT), 0);
    lv_obj_align(s_viewer_index, LV_ALIGN_RIGHT_MID, -20, 0);

    /* 图片本体与解码失败提示 */
    s_viewer_img = lv_img_create(s_viewer);
    lv_obj_align(s_viewer_img, LV_ALIGN_CENTER, 0, 28);
    lv_obj_add_flag(s_viewer_img, LV_OBJ_FLAG_HIDDEN);

    s_viewer_err = lv_label_create(s_viewer);
    lv_label_set_text(s_viewer_err, "Cannot display this image");
    lv_obj_set_style_text_font(s_viewer_err, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_viewer_err, lv_color_hex(COLOR_SUB_TEXT), 0);
    lv_obj_align(s_viewer_err, LV_ALIGN_CENTER, 0, 28);
    lv_obj_add_flag(s_viewer_err, LV_OBJ_FLAG_HIDDEN);

    s_viewer_prev = create_side_btn(s_viewer, false, viewer_nav_cb, -1);
    s_viewer_next = create_side_btn(s_viewer, true, viewer_nav_cb, 1);

    viewer_show(pos);
}

/* ------------------------------ 页面构建 ------------------------------ */

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_load_timer != NULL) {
        lv_timer_del(s_load_timer);
        s_load_timer = NULL;
    }

    for(int i = 0; i < PER_PAGE; i++) {
        free_dsc(&s_thumbs[i]);
    }

    s_page = NULL;
    s_grid = NULL;
    s_page_label = NULL;
    s_count_label = NULL;
    s_empty_box = NULL;
    s_viewer = NULL;
    s_load_slot = 0;
    s_photo_count = 0;
    s_page_index = 0;
}

static void back_btn_cb(lv_event_t *e)
{
    home_screen_close_app((lv_obj_t *)lv_event_get_user_data(e));
}

/* 顶部栏里的小翻页按钮 */
static lv_obj_t *create_page_btn(lv_obj_t *parent, const char *symbol,
                                 lv_event_cb_t cb, lv_align_t align, lv_coord_t x_ofs)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 48, 40);
    lv_obj_align(btn, align, x_ofs, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);

    return btn;
}

/* 主页角标：user_imgs 里的照片数量（只数文件名，不解码） */
const char *photos_page_badge(void)
{
    static char buf[8];
    int count = 0;

    DIR *dir = opendir(PHOTO_DIR);
    if(dir == NULL) {
        return NULL;
    }

    struct dirent *de;
    while((de = readdir(dir)) != NULL) {
        size_t name_len = strlen(de->d_name);
        if(de->d_name[0] == '.' || name_len >= NAME_LEN) {
            continue;
        }

        if(!has_ext(de->d_name, ".png") && !has_ext(de->d_name, ".jpg") &&
           !has_ext(de->d_name, ".jpeg") && !has_ext(de->d_name, ".bmp")) {
            continue;
        }

        char fs_path[PHOTO_DIR_LEN + 1 + NAME_LEN];
        struct stat st;
        memcpy(fs_path, PHOTO_DIR, PHOTO_DIR_LEN);
        fs_path[PHOTO_DIR_LEN] = '/';
        memcpy(fs_path + PHOTO_DIR_LEN + 1, de->d_name, name_len + 1);

        if(stat(fs_path, &st) == 0 && S_ISREG(st.st_mode)) {
            count++;
        }
    }
    closedir(dir);

    if(count <= 0) {
        return NULL;
    }

    snprintf(buf, sizeof(buf), "%d", count);
    return buf;
}

lv_obj_t *photos_page_create(const app_def_t *app)
{
    /* 重建页面时把上一次的残留状态清干净 */
    memset(s_thumbs, 0, sizeof(s_thumbs));
    memset(&s_viewer_dsc, 0, sizeof(s_viewer_dsc));
    s_viewer = NULL;
    s_viewer_img = NULL;
    s_viewer_err = NULL;
    s_viewer_pos = -1;
    s_load_timer = NULL;
    s_load_slot = 0;

    scan_photos();

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s_page = scr;
    lv_obj_add_event_cb(scr, page_deleted_cb, LV_EVENT_DELETE, NULL);

    /* 顶部同色标题条 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCREEN_W, HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    create_back_btn(bar, back_btn_cb, scr);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 右侧：照片数量 + 翻页 */
    s_count_label = lv_label_create(bar);
    lv_label_set_text(s_count_label, "");
    lv_obj_set_style_text_font(s_count_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_count_label, lv_color_hex(0xe6e8ea), 0);
    lv_obj_align(s_count_label, LV_ALIGN_RIGHT_MID, -208, 0);

    create_page_btn(bar, LV_SYMBOL_LEFT, prev_page_cb, LV_ALIGN_RIGHT_MID, -152);

    s_page_label = lv_label_create(bar);
    lv_label_set_text(s_page_label, "1 / 1");
    lv_obj_set_style_text_font(s_page_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_page_label, lv_color_white(), 0);
    lv_obj_align(s_page_label, LV_ALIGN_RIGHT_MID, -96, 0);

    create_page_btn(bar, LV_SYMBOL_RIGHT, next_page_cb, LV_ALIGN_RIGHT_MID, -16);

    /* 缩略图网格：宽度刚好放得下 4 个卡片，自动换行成 2 行 */
    const int grid_w = PER_PAGE / 2 * TILE_W + (PER_PAGE / 2 - 1) * GRID_GAP;
    const int grid_h = 2 * TILE_H + GRID_GAP;

    s_grid = lv_obj_create(scr);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_size(s_grid, grid_w, grid_h);
    lv_obj_set_pos(s_grid, (SCREEN_W - grid_w) / 2, HEADER_H + (SCREEN_H - HEADER_H - grid_h) / 2);
    lv_obj_clear_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_grid, GRID_GAP, 0);
    lv_obj_set_style_pad_column(s_grid, GRID_GAP, 0);

    /* 目录为空时的提示 */
    s_empty_box = lv_obj_create(scr);
    lv_obj_remove_style_all(s_empty_box);
    lv_obj_set_size(s_empty_box, 460, 240);
    lv_obj_align(s_empty_box, LV_ALIGN_CENTER, 0, 24);
    lv_obj_clear_flag(s_empty_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_empty_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_empty_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_empty_box, 14, 0);

    lv_obj_t *empty_icon = lv_label_create(s_empty_box);
    lv_label_set_text(empty_icon, LV_SYMBOL_IMAGE);
    lv_obj_set_style_text_font(empty_icon, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(empty_icon, lv_color_hex(0x4a515c), 0);

    lv_obj_t *empty_title = lv_label_create(s_empty_box);
    lv_label_set_text(empty_title, "No photos yet");
    lv_obj_set_style_text_font(empty_title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(empty_title, lv_color_white(), 0);

    lv_obj_t *empty_hint = lv_label_create(s_empty_box);
    lv_label_set_text(empty_hint, "Copy images into " PHOTO_DIR "/");
    lv_obj_set_style_text_font(empty_hint, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(empty_hint, lv_color_hex(COLOR_SUB_TEXT), 0);

    page_show(0);

    return scr;
}
