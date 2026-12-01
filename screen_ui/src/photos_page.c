/**
 * @file photos_page.c
 * @brief 相册页布局：缩略图网格 + 大图查看层
 *
 * 本文件只负责创建控件；扫描、解码、翻页和查看器状态都在 photos_page_event.c。
 *
 * 布局（1024x600）：
 *   0   ~ 72  顶部同色标题条（返回 + Photos + 照片数 + 翻页）
 *   72  ~ 600 缩略图网格（4 列 × 2 行，每页 8 张）
 */

#include "../include/photos_page.h"
#include "../include/ui_fonts.h"

#include <string.h>

#define SCREEN_W 1024
#define SCREEN_H 600

#define HEADER_H 72
#define GRID_GAP 16
#define TILE_W 232
#define TILE_H 206

#define COLOR_BG 0x0f1115
#define COLOR_CARD 0x1b1f26
#define COLOR_CARD_PRESSED 0x232a33
#define COLOR_SUB_TEXT 0x8d939b

/* 顶部栏用的小返回按钮（和文件页、天气页保持一致） */
static lv_obj_t *create_back_btn(lv_obj_t *parent)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 56, 56);
    lv_obj_align(btn, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *arrow = lv_label_create(btn);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    return btn;
}

/* 顶部栏里的小翻页按钮 */
static lv_obj_t *create_page_btn(lv_obj_t *parent, const char *symbol,
                                 lv_align_t align, lv_coord_t x_ofs)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 48, 40);
    lv_obj_align(btn, align, x_ofs, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);

    return btn;
}

/* 图片左右两侧的翻页按钮 */
static lv_obj_t *create_side_btn(lv_obj_t *parent, bool right)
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

    lv_obj_t *arrow = lv_label_create(btn);
    lv_label_set_text(arrow, right ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    return btn;
}

/* ------------------------------ 缩略图卡片 ------------------------------ */

lv_obj_t *photos_page_ui_add_tile(lv_obj_t *grid, const char *name, const lv_img_dsc_t *thumb)
{
    lv_obj_t *tile = lv_obj_create(grid);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_CARD_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_radius(tile, 16, 0);
    lv_obj_set_style_pad_all(tile, 8, 0);

    /* 缩略图区域：固定 216×168，图片按比例缩放后居中 */
    lv_obj_t *area = lv_obj_create(tile);
    lv_obj_remove_style_all(area);
    lv_obj_set_size(area, PHOTOS_THUMB_W, PHOTOS_THUMB_H);
    lv_obj_set_pos(area, 0, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    /* 容器不可点击，点击可以穿透到整张卡片 */
    lv_obj_clear_flag(area, LV_OBJ_FLAG_CLICKABLE);

    if(thumb != NULL) {
        lv_obj_t *img = lv_img_create(area);
        lv_img_set_src(img, thumb);
        lv_obj_center(img);
    } else {
        lv_obj_t *icon = lv_label_create(area);
        lv_label_set_text(icon, LV_SYMBOL_IMAGE);
        lv_obj_set_style_text_font(icon, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(icon, lv_color_hex(0x4a515c), 0);
        lv_obj_center(icon);
    }

    /* 文件名：一行，超出显示省略号 */
    lv_obj_t *name_label = lv_label_create(tile);
    lv_label_set_text(name_label, name);
    lv_obj_set_width(name_label, PHOTOS_THUMB_W);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(name_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(name_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(name_label, lv_color_hex(0xb8bec6), 0);
    lv_obj_align(name_label, LV_ALIGN_BOTTOM_MID, 0, 0);

    return tile;
}

/* ------------------------------ 大图查看层 ------------------------------ */

void photos_page_ui_viewer_create(lv_obj_t *parent, photos_page_viewer_ui_t *viewer)
{
    memset(viewer, 0, sizeof(*viewer));

    /* 整屏遮罩层：盖住网格，同时吃掉对下层的点击 */
    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    viewer->root = root;

    /* 顶部栏 */
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCREEN_W, 56);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x0d1014), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_90, 0);

    viewer->back = create_back_btn(bar);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, "");
    lv_obj_set_width(title, 640);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xe6e8ea), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 72, 0);
    viewer->title = title;

    lv_obj_t *index = lv_label_create(bar);
    lv_label_set_text(index, "");
    lv_obj_set_style_text_font(index, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(index, lv_color_hex(COLOR_SUB_TEXT), 0);
    lv_obj_align(index, LV_ALIGN_RIGHT_MID, -108, 0);
    viewer->index = index;

    /* 删除按钮：点了先弹确认框，确认后才删文件 */
    lv_obj_t *del = lv_btn_create(bar);
    lv_obj_remove_style_all(del);
    lv_obj_set_size(del, 76, 40);
    lv_obj_align(del, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_style_bg_color(del, lv_color_hex(0xe74c3c), 0);
    lv_obj_set_style_bg_opa(del, LV_OPA_40, 0);
    lv_obj_set_style_bg_opa(del, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_set_style_radius(del, 10, 0);
    lv_obj_set_style_shadow_width(del, 0, 0);

    lv_obj_t *del_label = lv_label_create(del);
    lv_label_set_text(del_label, "删除");
    lv_obj_set_style_text_font(del_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(del_label, lv_color_white(), 0);
    lv_obj_center(del_label);
    viewer->del = del;

    /* 图片本体与解码失败提示 */
    lv_obj_t *img = lv_img_create(root);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, 28);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
    viewer->img = img;

    lv_obj_t *err = lv_label_create(root);
    lv_label_set_text(err, "无法显示这张图片");
    lv_obj_set_style_text_font(err, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(err, lv_color_hex(COLOR_SUB_TEXT), 0);
    lv_obj_align(err, LV_ALIGN_CENTER, 0, 28);
    lv_obj_add_flag(err, LV_OBJ_FLAG_HIDDEN);
    viewer->err = err;

    viewer->prev = create_side_btn(root, false);
    viewer->next = create_side_btn(root, true);
}

/* ------------------------------ 页面构建 ------------------------------ */

lv_obj_t *photos_page_create(const app_def_t *app)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部同色标题条 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCREEN_W, HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *back = create_back_btn(bar);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 右侧：照片数量 + 翻页 */
    lv_obj_t *count_label = lv_label_create(bar);
    lv_label_set_text(count_label, "");
    lv_obj_set_style_text_font(count_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(count_label, lv_color_hex(0xe6e8ea), 0);
    lv_obj_align(count_label, LV_ALIGN_RIGHT_MID, -208, 0);

    lv_obj_t *prev_btn = create_page_btn(bar, LV_SYMBOL_LEFT, LV_ALIGN_RIGHT_MID, -152);

    lv_obj_t *page_label = lv_label_create(bar);
    lv_label_set_text(page_label, "1 / 1");
    lv_obj_set_style_text_font(page_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(page_label, lv_color_white(), 0);
    lv_obj_align(page_label, LV_ALIGN_RIGHT_MID, -96, 0);

    lv_obj_t *next_btn = create_page_btn(bar, LV_SYMBOL_RIGHT, LV_ALIGN_RIGHT_MID, -16);

    /* 缩略图网格：4 列 × 2 行 */
    const int grid_w = 4 * TILE_W + 3 * GRID_GAP;
    const int grid_h = 2 * TILE_H + GRID_GAP;

    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, grid_w, grid_h);
    lv_obj_set_pos(grid, (SCREEN_W - grid_w) / 2, HEADER_H + (SCREEN_H - HEADER_H - grid_h) / 2);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, GRID_GAP, 0);
    lv_obj_set_style_pad_column(grid, GRID_GAP, 0);

    /* 目录为空时的提示 */
    lv_obj_t *empty_box = lv_obj_create(scr);
    lv_obj_remove_style_all(empty_box);
    lv_obj_set_size(empty_box, 460, 240);
    lv_obj_align(empty_box, LV_ALIGN_CENTER, 0, 24);
    lv_obj_clear_flag(empty_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(empty_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(empty_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(empty_box, 14, 0);

    lv_obj_t *empty_icon = lv_label_create(empty_box);
    lv_label_set_text(empty_icon, LV_SYMBOL_IMAGE);
    lv_obj_set_style_text_font(empty_icon, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(empty_icon, lv_color_hex(0x4a515c), 0);

    lv_obj_t *empty_title = lv_label_create(empty_box);
    lv_label_set_text(empty_title, "还没有照片");
    lv_obj_set_style_text_font(empty_title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(empty_title, lv_color_white(), 0);

    lv_obj_t *empty_hint = lv_label_create(empty_box);
    lv_label_set_text(empty_hint, "把图片放到 user_imgs/ 目录");
    lv_obj_set_style_text_font(empty_hint, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(empty_hint, lv_color_hex(COLOR_SUB_TEXT), 0);

    photos_page_ui_t ui;
    ui.screen = scr;
    ui.grid = grid;
    ui.empty_box = empty_box;
    ui.page_label = page_label;
    ui.count_label = count_label;
    ui.prev_btn = prev_btn;
    ui.next_btn = next_btn;
    ui.back_btn = back;

    photos_page_event_init(&ui);

    return scr;
}
