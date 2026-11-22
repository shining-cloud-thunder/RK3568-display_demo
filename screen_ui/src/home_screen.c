/**
 * @file home_screen.c
 * @brief 主页面布局：顶部状态栏 + 分页应用网格
 *
 * 本文件只负责创建控件；事件、定时器、翻页和天气刷新都在 home_screen_event.c。
 * 布局（1024x600）：
 *   0   ~ 100 状态栏：时间/日期 + 天气胶囊 + 锁屏按钮
 *   150 ~ 534 应用网格：4 列 × 2 行，每页 8 个
 *   552 ~ 572 页码点（只有多页时显示）
 */

#include "../include/home_screen.h"
#include "../include/files_page.h"
#include "../include/photos_page.h"
#include "../include/weather_page.h"

#define SCREEN_W 1024

#define TILE_W 210
#define TILE_H 180
#define GRID_GAP 24
#define GRID_X 56
#define GRID_Y 150
#define MAX_PAGES 16        /* 页码点数组上限（最多 128 个 App） */

/*
 * 应用图标表：新增 App 只需要在这里加一行。
 * create 为 NULL 时点击会打开统一的 Coming soon 占位页。
 */
static const app_def_t s_apps[] = {
    {"Weather",  LV_SYMBOL_TINT,      0x29b6f6, weather_page_create, weather_page_badge},
    {"Files",    LV_SYMBOL_DIRECTORY, 0x66bb6a, files_page_create,   NULL},
    {"Photos",   LV_SYMBOL_IMAGE,     0xab47bc, photos_page_create,  photos_page_badge},
    {"Music",    LV_SYMBOL_AUDIO,     0xef5350, NULL, NULL},
    {"Games",    LV_SYMBOL_PLAY,      0x26a69a, NULL, NULL},
    {"Clock",    LV_SYMBOL_BELL,      0xffa726, NULL, NULL},
    {"Settings", LV_SYMBOL_SETTINGS,  0x78909c, NULL, NULL},
    {"Video",    LV_SYMBOL_VIDEO,     0x5c6bc0, NULL, NULL},
};

#define APP_COUNT ((int)(sizeof(s_apps) / sizeof(s_apps[0])))
#define PAGE_COUNT ((APP_COUNT + HOME_APPS_PER_PAGE - 1) / HOME_APPS_PER_PAGE)

static lv_obj_t *s_dots[MAX_PAGES];
static int s_dot_count = 0;

int home_screen_page_count(void)
{
    return PAGE_COUNT;
}

/* ------------------------------ 小工具 ------------------------------ */

static lv_obj_t *glass_panel(lv_obj_t *parent, int x, int y, int w, int h, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_10, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, lv_color_white(), 0);
    lv_obj_set_style_border_opa(o, LV_OPA_20, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* ------------------------------ 应用卡片 ------------------------------ */

static void create_app_tile(lv_obj_t *parent, const app_def_t *app)
{
    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    /* 手势需要冒泡到主页根对象，翻页事件统一在事件模块处理 */
    lv_obj_add_flag(tile, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_style_bg_color(tile, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_10, 0);
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_border_color(tile, lv_color_white(), 0);
    lv_obj_set_style_border_opa(tile, LV_OPA_20, 0);
    lv_obj_set_style_radius(tile, 22, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_20, LV_STATE_PRESSED);

    lv_obj_add_event_cb(tile, home_screen_app_clicked_cb, LV_EVENT_CLICKED, (void *)app);

    /* 图标符号：用 App 自己的主题色，不再铺整块实心色 */
    lv_obj_t *icon = lv_label_create(tile);
    lv_label_set_text(icon, app->symbol);
    lv_obj_set_width(icon, TILE_W);
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(app->color), 0);
    lv_obj_set_pos(icon, 0, 18);

    /* 应用名 */
    lv_obj_t *name = lv_label_create(tile);
    lv_label_set_text(name, app->name);
    lv_obj_set_width(name, TILE_W);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0xe6e8ea), 0);
    lv_obj_set_pos(name, 0, 104);

    /* 可选角标：天气温度、照片数量等 */
    const char *badge_text = (app->badge != NULL) ? app->badge() : NULL;
    if(badge_text != NULL) {
        lv_obj_t *pill = lv_obj_create(tile);
        lv_obj_remove_style_all(pill);
        lv_obj_set_pos(pill, TILE_W - 64, 12);
        lv_obj_set_size(pill, 54, 24);
        lv_obj_set_style_bg_color(pill, lv_color_hex(app->color), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_40, 0);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *label = lv_label_create(pill);
        lv_label_set_text(label, badge_text);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_center(label);
    }
}

void home_screen_build_tiles(lv_obj_t *grid, int page)
{
    if(grid == NULL) {
        return;
    }

    lv_obj_clean(grid);

    int first = page * HOME_APPS_PER_PAGE;
    for(int i = 0; i < HOME_APPS_PER_PAGE && first + i < APP_COUNT; i++) {
        create_app_tile(grid, &s_apps[first + i]);
    }
}

/* ------------------------------ 页码点 ------------------------------ */

static void create_dots(lv_obj_t *parent)
{
    s_dot_count = PAGE_COUNT;
    if(s_dot_count > MAX_PAGES) {
        s_dot_count = MAX_PAGES;
    }

    int total = s_dot_count * 20 + (s_dot_count - 1) * 4;
    int x0 = (SCREEN_W - total) / 2;

    for(int i = 0; i < s_dot_count; i++) {
        /* 20x20 的透明命中区，比 6px 的圆点好点；点击事件由事件模块注册 */
        lv_obj_t *hit = lv_obj_create(parent);
        lv_obj_remove_style_all(hit);
        lv_obj_set_pos(hit, x0 + i * 24, 552);
        lv_obj_set_size(hit, 20, 20);
        lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *dot = lv_obj_create(hit);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 6, 6);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_white(), 0);
        lv_obj_center(dot);

        s_dots[i] = dot;
    }
}

/* ------------------------------ 页面构建 ------------------------------ */

static void home_page_deleted_cb(lv_event_t *e)
{
    (void)e;
    home_screen_event_deinit();
    s_dot_count = 0;
}

void home_screen_show(void)
{
    /* 重建主页时清掉可能残留的转场状态 */
    home_screen_event_reset();

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x141a22), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(0x0b0e12), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 时间 / 日期 */
    lv_obj_t *time_label = lv_label_create(scr);
    lv_label_set_text(time_label, "--:--");
    lv_obj_set_style_text_font(time_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(time_label, lv_color_white(), 0);
    lv_obj_set_pos(time_label, 40, 18);

    lv_obj_t *date_label = lv_label_create(scr);
    lv_label_set_text(date_label, "---, --- --");
    lv_obj_set_style_text_font(date_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(date_label, lv_color_hex(0x8d939b), 0);
    lv_obj_set_pos(date_label, 42, 56);

    /* 天气胶囊 */
    lv_obj_t *chip = glass_panel(scr, 520, 24, 360, 40, 20);
    lv_obj_t *chip_icon = lv_label_create(chip);
    lv_label_set_text(chip_icon, LV_SYMBOL_TINT);
    lv_obj_set_style_text_font(chip_icon, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(chip_icon, lv_color_hex(0x29b6f6), 0);
    lv_obj_set_pos(chip_icon, 16, 12);

    lv_obj_t *weather_temp = lv_label_create(chip);
    lv_label_set_text(weather_temp, "--°C");
    lv_obj_set_style_text_font(weather_temp, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(weather_temp, lv_color_white(), 0);
    lv_obj_set_pos(weather_temp, 40, 10);

    lv_obj_t *weather_desc = lv_label_create(chip);
    lv_label_set_text(weather_desc, "Waiting for weather");
    lv_obj_set_style_text_font(weather_desc, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(weather_desc, lv_color_hex(0x9aa0a6), 0);
    lv_obj_set_pos(weather_desc, 92, 12);

    /* 右上角锁屏按钮 */
    lv_obj_t *lock_btn = glass_panel(scr, 0, 0, 44, 44, LV_RADIUS_CIRCLE);
    lv_obj_align(lock_btn, LV_ALIGN_TOP_RIGHT, -40, 24);
    lv_obj_add_flag(lock_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lock_btn, home_screen_lock_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lock_icon = lv_label_create(lock_btn);
    lv_label_set_text(lock_icon, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(lock_icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lock_icon, lv_color_hex(0xe6e8ea), 0);
    lv_obj_center(lock_icon);

    /* 应用网格 */
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_pos(grid, GRID_X, GRID_Y);
    lv_obj_set_size(grid, 4 * TILE_W + 3 * GRID_GAP, 2 * TILE_H + GRID_GAP);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_CLICKABLE);
    /* 让卡片上的滑动手势继续冒泡到屏幕 */
    lv_obj_add_flag(grid, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, GRID_GAP, 0);
    lv_obj_set_style_pad_column(grid, GRID_GAP, 0);

    /* 只有多页时才显示页码点 */
    s_dot_count = 0;
    if(PAGE_COUNT > 1) {
        create_dots(scr);
    }

    /* 控件建好后交给事件模块：绑定、注册、定时器、首屏 */
    home_screen_event_init(scr, grid, time_label, date_label,
                           weather_temp, weather_desc, s_dots, s_dot_count);

    lv_obj_add_event_cb(scr, home_page_deleted_cb, LV_EVENT_DELETE, NULL);

    /* auto_del：解锁进来后自动释放已不可见的锁屏，避免屏幕和定时器堆积 */
    lv_scr_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}
