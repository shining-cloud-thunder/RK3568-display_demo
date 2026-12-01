/**
 * @file photos_page_event.c
 * @brief 相册页事件：目录扫描、缩略图解码、翻页、大图查看
 *
 * 布局和控件创建在 photos_page.c；这里只负责数据、定时器和交互。
 * 解码结果统一转成 LV_IMG_CF_TRUE_COLOR 的 lv_img_dsc_t：
 *   - jpg/jpeg：tjpgd 按 1/8 ~ 1/1 降采样，内存只与目标尺寸有关；
 *   - png/bmp：LVGL 解码器逐行/整幅读取后最近邻缩放。
 * 图片真实尺寸自行读文件头，避开 lv_img_header_t 11 位宽高截断。
 */

#include "../include/photos_page.h"
#include "../include/ui_fonts.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/src/extra/libs/sjpg/tjpgd.h"

#define PHOTO_DIR "user_imgs"
#define PHOTO_DIR_LEN (sizeof(PHOTO_DIR) - 1)
#define PHOTO_MAX 64
#define NAME_LEN 160
#define JPEG_WORKBUF_SIZE 4096
#define PER_PAGE PHOTOS_PER_PAGE

typedef struct {
    char name[NAME_LEN];
} photo_t;

/* ------------------------------ 页面状态 ------------------------------ */

static photo_t s_photos[PHOTO_MAX];
static int s_photo_count = 0;
static int s_page_count = 1;
static int s_page_index = 0;

static photos_page_ui_t s_ui;
static lv_img_dsc_t s_thumbs[PHOTOS_PER_PAGE];
static lv_timer_t *s_load_timer = NULL;
static int s_load_slot = 0;

static photos_page_viewer_ui_t s_viewer_ui;
static lv_img_dsc_t s_viewer_dsc;
static int s_viewer_pos = -1;

/* 删除确认框与操作提示 */
static lv_obj_t *s_confirm;
static lv_obj_t *s_toast_label;
static lv_timer_t *s_toast_timer;

static void viewer_open(int pos);
static void confirm_close(void);
static void toast_show(const char *msg);
static void delete_btn_cb(lv_event_t *e);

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

/*
 * 判断一个目录项是不是可用的图片文件：
 * 跳过 . / ..、隐藏文件、超长文件名、非图片后缀、非普通文件。
 * 列表扫描和角标统计共用，避免两处过滤规则不一致。
 */
static bool is_photo_file(const struct dirent *de)
{
    size_t name_len = strlen(de->d_name);

    if(de->d_name[0] == '.' || name_len >= NAME_LEN) {
        return false;
    }

    if(!has_ext(de->d_name, ".png") && !has_ext(de->d_name, ".jpg") &&
       !has_ext(de->d_name, ".jpeg") && !has_ext(de->d_name, ".bmp")) {
        return false;
    }

    /* 手拼路径避免编译器报 snprintf 可能截断 */
    char fs_path[PHOTO_DIR_LEN + 1 + NAME_LEN];
    struct stat st;

    memcpy(fs_path, PHOTO_DIR, PHOTO_DIR_LEN);
    fs_path[PHOTO_DIR_LEN] = '/';
    memcpy(fs_path + PHOTO_DIR_LEN + 1, de->d_name, name_len + 1);

    return stat(fs_path, &st) == 0 && S_ISREG(st.st_mode);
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
        if(!is_photo_file(de)) {
            continue;
        }

        memcpy(s_photos[s_photo_count].name, de->d_name, strlen(de->d_name) + 1);
        s_photo_count++;
    }
    closedir(dir);

    qsort(s_photos, (size_t)s_photo_count, sizeof(photo_t), photo_cmp);

    if(s_photo_count > 0) {
        s_page_count = (s_photo_count + PER_PAGE - 1) / PER_PAGE;
    }
}

/* ------------------------------ 主页角标 ------------------------------ */

const char *photos_page_badge(void)
{
    static char buf[16];
    int count = 0;

    DIR *dir = opendir(PHOTO_DIR);
    if(dir == NULL) {
        return NULL;
    }

    struct dirent *de;
    while((de = readdir(dir)) != NULL) {
        if(is_photo_file(de)) {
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

/* ------------------------------ 缩略图网格 ------------------------------ */

static void tile_clicked_cb(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if(index >= 0 && index < s_photo_count) {
        viewer_open(index);
    }
}

/* 每 15ms 解一张缩略图，卡片由 UI 模块创建 */
static void load_tick_cb(lv_timer_t *t)
{
    int first = s_page_index * PER_PAGE;
    int count = s_photo_count - first;

    if(count > PER_PAGE) {
        count = PER_PAGE;
    }

    if(s_ui.grid == NULL || s_load_slot >= count) {
        lv_timer_del(t);
        s_load_timer = NULL;
        return;
    }

    int index = first + s_load_slot;
    bool ok = load_image(s_photos[index].name, PHOTOS_THUMB_W, PHOTOS_THUMB_H,
                         &s_thumbs[s_load_slot]);

    lv_obj_t *tile = photos_page_ui_add_tile(s_ui.grid, s_photos[index].name,
                                             ok ? &s_thumbs[s_load_slot] : NULL);
    if(tile != NULL) {
        lv_obj_add_event_cb(tile, tile_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    }

    s_load_slot++;

    if(s_load_slot >= count) {
        lv_timer_del(t);
        s_load_timer = NULL;
    }
}

static void update_nav(void)
{
    if(s_photo_count == 0) {
        lv_label_set_text(s_ui.page_label, "0 / 0");
        lv_label_set_text(s_ui.count_label, "暂无照片");
        lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_label_set_text_fmt(s_ui.page_label, "%d / %d", s_page_index + 1, s_page_count);
    lv_label_set_text_fmt(s_ui.count_label, "%d 张照片", s_photo_count);
    lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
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
    lv_obj_clean(s_ui.grid);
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
    if(s_viewer_ui.img == NULL || pos < 0 || pos >= s_photo_count) {
        return;
    }

    s_viewer_pos = pos;

    /* 先隐藏控件（不再绘制旧图），再释放旧缓冲 */
    lv_obj_add_flag(s_viewer_ui.img, LV_OBJ_FLAG_HIDDEN);
    free_dsc(&s_viewer_dsc);
    lv_obj_add_flag(s_viewer_ui.err, LV_OBJ_FLAG_HIDDEN);

    lv_label_set_text(s_viewer_ui.title, s_photos[pos].name);
    lv_label_set_text_fmt(s_viewer_ui.index, "%d / %d", pos + 1, s_photo_count);

    if(pos <= 0) {
        lv_obj_add_state(s_viewer_ui.prev, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_viewer_ui.prev, LV_STATE_DISABLED);
    }

    if(pos >= s_photo_count - 1) {
        lv_obj_add_state(s_viewer_ui.next, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_viewer_ui.next, LV_STATE_DISABLED);
    }

    /* 预留顶部栏和左右按钮的空间，尽量把图放大 */
    if(load_image(s_photos[pos].name, 860, 496, &s_viewer_dsc)) {
        lv_img_set_src(s_viewer_ui.img, &s_viewer_dsc);
        lv_obj_clear_flag(s_viewer_ui.img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_viewer_ui.err, LV_OBJ_FLAG_HIDDEN);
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
    confirm_close();

    if(s_viewer_ui.root != NULL) {
        lv_obj_del(s_viewer_ui.root);
    }
}

static void viewer_deleted_cb(lv_event_t *e)
{
    (void)e;

    /*
     * 随页面一起销毁时不要再删确认框：它也是页面的子对象，
     * 会被父级统一回收，这里只释放查看器自己的图像缓冲。
     */
    free_dsc(&s_viewer_dsc);
    memset(&s_viewer_ui, 0, sizeof(s_viewer_ui));
    s_viewer_pos = -1;
}

static void viewer_open(int pos)
{
    if(s_viewer_ui.root != NULL || pos < 0 || pos >= s_photo_count) {
        return;
    }

    photos_page_ui_viewer_create(s_ui.screen, &s_viewer_ui);

    lv_obj_add_event_cb(s_viewer_ui.root, viewer_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(s_viewer_ui.back, viewer_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_viewer_ui.prev, viewer_nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_add_event_cb(s_viewer_ui.next, viewer_nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_add_event_cb(s_viewer_ui.del, delete_btn_cb, LV_EVENT_CLICKED, NULL);

    viewer_show(pos);
}

/* ------------------------------ 删除照片 ------------------------------ */

static void toast_timer_cb(lv_timer_t *t)
{
    lv_timer_del(t);
    s_toast_timer = NULL;

    if(s_toast_label != NULL) {
        lv_obj_add_flag(s_toast_label, LV_OBJ_FLAG_HIDDEN);
    }
}

static void toast_show(const char *msg)
{
    if(s_ui.screen == NULL || msg == NULL) {
        return;
    }

    if(s_toast_label == NULL) {
        s_toast_label = lv_label_create(s_ui.screen);
        lv_obj_set_style_bg_color(s_toast_label, lv_color_hex(0x2a2f36), 0);
        lv_obj_set_style_bg_opa(s_toast_label, LV_OPA_90, 0);
        lv_obj_set_style_radius(s_toast_label, 10, 0);
        lv_obj_set_style_pad_ver(s_toast_label, 10, 0);
        lv_obj_set_style_pad_hor(s_toast_label, 18, 0);
        lv_obj_set_style_text_font(s_toast_label, &SourceHanSansCN_Medium_14, 0);
        lv_obj_set_style_text_color(s_toast_label, lv_color_white(), 0);
        lv_obj_align(s_toast_label, LV_ALIGN_BOTTOM_MID, 0, -24);
    }

    lv_obj_set_width(s_toast_label, LV_SIZE_CONTENT);
    lv_label_set_text(s_toast_label, msg);
    lv_obj_clear_flag(s_toast_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast_label);

    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    s_toast_timer = lv_timer_create(toast_timer_cb, 2200, NULL);
}

static void confirm_close(void)
{
    if(s_confirm != NULL) {
        lv_obj_del(s_confirm);
        s_confirm = NULL;
    }
}

/* 真正删除文件并更新列表 / 查看器 */
static void photo_delete_current(void)
{
    confirm_close();

    if(s_viewer_pos < 0 || s_viewer_pos >= s_photo_count) {
        return;
    }

    char name[NAME_LEN];
    snprintf(name, sizeof(name), "%s", s_photos[s_viewer_pos].name);

    char path[PHOTO_DIR_LEN + NAME_LEN + 8];
    snprintf(path, sizeof(path), "%s/%s", PHOTO_DIR, name);

    if(unlink(path) != 0) {
        toast_show("删除失败，请检查文件权限");
        return;
    }

    /* 重新扫描，尽量停在原来的页码上 */
    int page = s_page_index;
    scan_photos();
    if(page >= s_page_count) {
        page = s_page_count - 1;
    }
    if(page < 0) {
        page = 0;
    }
    page_show(page);

    if(s_photo_count == 0) {
        /* 最后一张被删掉：关掉查看层，回到空相册提示 */
        if(s_viewer_ui.root != NULL) {
            lv_obj_del(s_viewer_ui.root);
        }
        toast_show("已删除最后一张照片");
        return;
    }

    int pos = s_viewer_pos;
    if(pos >= s_photo_count) {
        pos = s_photo_count - 1;
    }
    viewer_show(pos);

    char msg[NAME_LEN + 16];
    snprintf(msg, sizeof(msg), "已删除 %s", name);
    toast_show(msg);
}

static void confirm_delete_cb(lv_event_t *e)
{
    (void)e;
    photo_delete_current();
}

static void confirm_cancel_cb(lv_event_t *e)
{
    (void)e;
    confirm_close();
}

static void confirm_open(void)
{
    if(s_confirm != NULL || s_viewer_pos < 0 || s_viewer_pos >= s_photo_count ||
       s_ui.screen == NULL) {
        return;
    }

    /* 半透明遮罩：吃掉下层点击，避免误触图片 */
    lv_obj_t *root = lv_obj_create(s_ui.screen);
    lv_obj_remove_style_all(root);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_size(root, 1024, 600);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_60, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = lv_obj_create(root);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 440, 236);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1b1f26), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "删除这张照片？");
    /* 中文字体是按字号做的子集，24px 里没有“删除”，这里统一用 16px */
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 30);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, s_photos[s_viewer_pos].name);
    lv_obj_set_width(name, 380);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(name, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0xb8bec6), 0);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 74);

    lv_obj_t *tip = lv_label_create(card);
    lv_label_set_text(tip, "文件将从 user_imgs/ 中删除，无法恢复");
    lv_obj_set_style_text_font(tip, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(tip, lv_color_hex(0x6c727a), 0);
    lv_obj_align(tip, LV_ALIGN_TOP_MID, 0, 108);

    lv_obj_t *cancel = lv_btn_create(card);
    lv_obj_remove_style_all(cancel);
    lv_obj_set_size(cancel, 150, 46);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 24, -24);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(0x2a2f36), 0);
    lv_obj_set_style_bg_opa(cancel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(cancel, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_radius(cancel, 12, 0);
    lv_obj_set_style_shadow_width(cancel, 0, 0);

    lv_obj_t *cancel_label = lv_label_create(cancel);
    lv_label_set_text(cancel_label, "取消");
    lv_obj_set_style_text_font(cancel_label, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(cancel_label, lv_color_white(), 0);
    lv_obj_center(cancel_label);

    lv_obj_t *del = lv_btn_create(card);
    lv_obj_remove_style_all(del);
    lv_obj_set_size(del, 150, 46);
    lv_obj_align(del, LV_ALIGN_BOTTOM_RIGHT, -24, -24);
    lv_obj_set_style_bg_color(del, lv_color_hex(0xc0392b), 0);
    lv_obj_set_style_bg_opa(del, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(del, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_radius(del, 12, 0);
    lv_obj_set_style_shadow_width(del, 0, 0);

    lv_obj_t *del_label = lv_label_create(del);
    lv_label_set_text(del_label, "删除");
    lv_obj_set_style_text_font(del_label, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(del_label, lv_color_white(), 0);
    lv_obj_center(del_label);

    lv_obj_add_event_cb(cancel, confirm_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(del, confirm_delete_cb, LV_EVENT_CLICKED, NULL);

    s_confirm = root;
}

static void delete_btn_cb(lv_event_t *e)
{
    (void)e;
    confirm_open();
}

/* ------------------------------ 初始化 ------------------------------ */

static void back_btn_cb(lv_event_t *e)
{
    home_screen_close_app((lv_obj_t *)lv_event_get_user_data(e));
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_load_timer != NULL) {
        lv_timer_del(s_load_timer);
        s_load_timer = NULL;
    }
    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }

    for(int i = 0; i < PER_PAGE; i++) {
        free_dsc(&s_thumbs[i]);
    }

    /* 大图缓冲由查看层的 DELETE 回调释放，这里不重复释放 */
    s_viewer_ui.root = NULL;
    s_confirm = NULL;       /* 随页面一起被删除 */
    s_toast_label = NULL;
    s_load_slot = 0;
    s_photo_count = 0;
    s_page_index = 0;
    s_page_count = 1;
}

void photos_page_event_init(const photos_page_ui_t *ui)
{
    s_ui = *ui;

    memset(s_thumbs, 0, sizeof(s_thumbs));
    memset(&s_viewer_dsc, 0, sizeof(s_viewer_dsc));
    memset(&s_viewer_ui, 0, sizeof(s_viewer_ui));
    s_viewer_pos = -1;
    s_load_timer = NULL;
    s_load_slot = 0;
    s_confirm = NULL;
    s_toast_label = NULL;
    s_toast_timer = NULL;

    scan_photos();

    lv_obj_add_event_cb(s_ui.back_btn, back_btn_cb, LV_EVENT_CLICKED, s_ui.screen);
    lv_obj_add_event_cb(s_ui.prev_btn, prev_page_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.next_btn, next_page_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    page_show(0);
}
