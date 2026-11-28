/**
 * @file home_screen.c
 * @brief 主页面布局：状态栏 + 天气主卡 + 应用网格
 *
 * 本文件只负责创建控件；事件、定时器、翻页和天气刷新都在 home_screen_event.c。
 * 布局（1024x600）：
 *   0   ~ 110 状态栏：时间/日期 + 锁屏按钮
 *   150 ~ 534 内容区：左侧天气主卡 444x384；右侧 2x2 应用卡 210x180
 *   552 ~ 572 页码点（多页时）；576 底部指示条（单页时）
 *
 * 分页规则：
 *   - 第 0 页：天气主卡 + 右侧 4 个 App
 *   - 第 1 页起：每页 8 个 App（4x2）
 */

#include "../include/home_screen.h"
#include "../include/files_page.h"
#include "../include/photos_page.h"
#include "../include/weather_page.h"
#include "../include/chat_page.h"
#include "../include/game_page.h"
#include "../include/music_page.h"
#include "../include/video_page.h"
#include "../include/ui_fonts.h"
#include "../include/ui_image.h"

#define SCREEN_W 1024

#define MARGIN_X 56
#define CONTENT_Y 150

#define TILE_W 210
#define TILE_H 180
#define GRID_GAP 24

/* 左侧天气主卡占 2x2 格 */
#define HERO_W (2 * TILE_W + GRID_GAP)   /* 444 */
#define HERO_H (2 * TILE_H + GRID_GAP)   /* 384 */

/* 右侧 2x2 的起始横坐标（相对内容区） */
#define RIGHT_X (2 * TILE_W + 2 * GRID_GAP)  /* 468 */

#define CONTENT_W (4 * TILE_W + 3 * GRID_GAP)  /* 912 */
#define CONTENT_H (2 * TILE_H + GRID_GAP)      /* 384 */

#define MAX_PAGES 16        /* 页码点数组上限（最多 128 个 App） */

/* 第 0 页除天气外还能放 4 个 App，其余页每页 8 个 */
#define FIRST_PAGE_APPS 4
#define REMAINING_APPS (APP_COUNT > (FIRST_PAGE_APPS + 1) ? (APP_COUNT - FIRST_PAGE_APPS - 1) : 0)
#define PAGE_COUNT (1 + (REMAINING_APPS + HOME_APPS_PER_PAGE - 1) / HOME_APPS_PER_PAGE)

/*
 * 应用图标表：新增 App 只需要在这里加一行。
 * create 为 NULL 时点击会打开统一的 Coming soon 占位页。
 */
static const app_def_t s_apps[] = {
    {"天气", LV_SYMBOL_TINT,      0x29b6f6, weather_page_create, weather_page_badge},
    {"文件", LV_SYMBOL_DIRECTORY, 0x66bb6a, files_page_create,   NULL},
    {"相册", LV_SYMBOL_IMAGE,     0xab47bc, photos_page_create,  photos_page_badge},
    {"音乐", LV_SYMBOL_AUDIO,     0xef5350, music_page_create, NULL},
    {"游戏", LV_SYMBOL_PLAY,      0x26a69a, game_page_create, NULL},
    {"聊天", LV_SYMBOL_ENVELOPE, 0x26c6da, chat_page_create, NULL},
    // {"设置", LV_SYMBOL_SETTINGS,  0x78909c, NULL, NULL},
    {"视频", LV_SYMBOL_VIDEO,     0x5c6bc0, video_page_create, NULL},
};

#define APP_COUNT ((int)(sizeof(s_apps) / sizeof(s_apps[0])))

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

/*
 * 统一卡片材质：
 *   表面整体提亮，渐变只保留很轻的上下差，避免下半部发沉；
 *   投影改成“大而淡、少偏移”的环境影，让卡片浮起来而不是压下去；
 *   再加一条顶部高光，强调光从上方来。
 * glow 为主卡使用：更浓的主题色边 + 同色光晕。
 */
static void apply_card_surface(lv_obj_t *card, uint32_t color, lv_opa_t tint, bool glow)
{
    /*
     * lv_color_mix(c1, c2, mix) 的语义：mix=0 取 c2，mix=255 取 c1。
     * 所以这里把“主题色”放 c1、“基色”放 c2，tint 很小时得到的是
     * 以基色为主的表面，只带一点点主题色。
     */
    lv_color_t accent = lv_color_hex(color);
    lv_color_t top = lv_color_mix(accent, lv_color_hex(0x2a3039), tint);
    lv_color_t bottom = lv_color_mix(accent, lv_color_hex(0x1c222a), (lv_opa_t)(tint / 2));

    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, top, 0);
    lv_obj_set_style_bg_grad_color(card, bottom, 0);
    lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);

    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, glow ? accent : lv_color_white(), 0);
    lv_obj_set_style_border_opa(card, glow ? LV_OPA_40 : 10, 0);

    lv_obj_set_style_shadow_width(card, glow ? 34 : 30, 0);
    lv_obj_set_style_shadow_color(card, glow ? accent : lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(card, glow ? LV_OPA_40 : 16, 0);
    lv_obj_set_style_shadow_ofs_x(card, 0, 0);
    lv_obj_set_style_shadow_ofs_y(card, glow ? 6 : 4, 0);
    lv_obj_set_style_shadow_spread(card, 0, 0);

    lv_obj_set_style_bg_color(card, lv_color_lighten(top, 20), LV_STATE_PRESSED);
}

/* 图标容器：同色淡底 + 圆角，避免图标直接“飘”在卡片上 */
static lv_obj_t *create_icon_box(lv_obj_t *parent, const app_def_t *app,
                                 int size, int radius, const lv_font_t *font)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, size, size);
    lv_obj_set_style_radius(box, radius, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(box, 22, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *icon = lv_label_create(box);
    lv_label_set_text(icon, app->symbol);
    lv_obj_set_style_text_font(icon, font, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(app->color), 0);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(icon);

    return box;
}

/* 可选角标：天气温度、照片数量等 */
static void add_badge(lv_obj_t *tile, const app_def_t *app, int x, int y)
{
    const char *text = (app->badge != NULL) ? app->badge() : NULL;
    if(text == NULL) {
        return;
    }

    lv_obj_t *pill = lv_obj_create(tile);
    lv_obj_remove_style_all(pill);
    lv_obj_set_pos(pill, x, y);
    lv_obj_set_size(pill, 44, 22);
    lv_obj_set_style_bg_color(pill, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(pill, 28, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(pill);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(label);
}

/* ------------------------------ 应用卡片 ------------------------------ */

static void create_app_tile(lv_obj_t *parent, const app_def_t *app, int x, int y)
{
    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_remove_style_all(tile);
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    /* 手势需要冒泡到主页根对象，翻页事件统一在事件模块处理 */
    lv_obj_add_flag(tile, LV_OBJ_FLAG_EVENT_BUBBLE);

    /*
     * 普通卡片保留很轻的 App 基色（约 4%），
     * 既不会变成纯色块，也不会完全丢掉各自的颜色身份。
     */
    apply_card_surface(tile, app->color, 10, false);
    lv_obj_add_event_cb(tile, home_screen_app_clicked_cb, LV_EVENT_CLICKED, (void *)app);

    /*
     * 图标 + 名字放进一个纵向 flex 容器，让它们作为一个整体在卡片里居中。
     * 不再分别按坐标摆，避免文字行盒的上下留白把视觉重心拉低。
     */
    lv_obj_t *content = lv_obj_create(tile);
    lv_obj_remove_style_all(content);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(content, TILE_W, 100);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(content, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(content, 12, 0);
    lv_obj_align(content, LV_ALIGN_CENTER, 0, -6);

    create_icon_box(content, app, 60, 16, &lv_font_montserrat_28);

    lv_obj_t *name = lv_label_create(content);
    lv_label_set_text(name, app->name);
    lv_obj_set_style_text_font(name, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0xf0f2f4), 0);
    lv_obj_clear_flag(name, LV_OBJ_FLAG_CLICKABLE);

    add_badge(tile, app, TILE_W - 56, 14);
}

/*
 * 天气主卡：独立于网格，翻页时不会被清掉。
 * 温度和描述两个 label 交给事件模块更新（与原来的天气胶囊一致），
 * 所以这里能显示实时天气，而不用改任何事件代码。
 */
static lv_obj_t *create_weather_hero(lv_obj_t *parent, const app_def_t *app,
                                     lv_obj_t **temp_label, lv_obj_t **desc_label)
{
    lv_obj_t *hero = lv_obj_create(parent);
    lv_obj_remove_style_all(hero);
    lv_obj_set_pos(hero, MARGIN_X, 0);
    lv_obj_set_size(hero, HERO_W, HERO_H);
    lv_obj_clear_flag(hero, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hero, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(hero, LV_OBJ_FLAG_EVENT_BUBBLE);

    apply_card_surface(hero, app->color, 44, true);
    lv_obj_add_event_cb(hero, home_screen_app_clicked_cb, LV_EVENT_CLICKED, (void *)app);

    /* 右下角的同色光晕，向右下溢出，被卡片圆角裁成一段弧 */
    lv_obj_t *halo = lv_obj_create(hero);
    lv_obj_remove_style_all(halo);
    lv_obj_set_size(halo, 200, 200);
    lv_obj_set_style_radius(halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(halo, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(halo, 18, 0);
    lv_obj_clear_flag(halo, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(halo, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(halo, LV_ALIGN_BOTTOM_RIGHT, 56, 56);

    lv_obj_t *tag = lv_label_create(hero);
    lv_label_set_text(tag, app->name);
    lv_obj_set_style_text_font(tag, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(tag, lv_color_hex(0xdfe7ee), 0);
    lv_obj_clear_flag(tag, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(tag, 32, 28);

    lv_obj_t *icon = ui_image_create_sized(hero, "weather_icons/weather_app.png", 52);
    if(icon != NULL) {
        lv_obj_align(icon, LV_ALIGN_TOP_RIGHT, -32, 24);
    } else {
        /* 图标文件缺失时退回原来的符号 */
        lv_obj_t *fallback = lv_label_create(hero);
        lv_label_set_text(fallback, app->symbol);
        lv_obj_set_style_text_font(fallback, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(fallback, lv_color_hex(app->color), 0);
        lv_obj_clear_flag(fallback, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(fallback, HERO_W - 32 - 48, 24);
    }

    lv_obj_t *temp = lv_label_create(hero);
    lv_label_set_text(temp, "--°C");
    lv_obj_set_style_text_font(temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(temp, lv_color_white(), 0);
    lv_obj_clear_flag(temp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(temp, 32, 140);

    /* 一条很淡的分隔线，把温度和描述分开 */
    lv_obj_t *line = lv_obj_create(hero);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, 32, 206);
    lv_obj_set_size(line, HERO_W - 64, 1);
    lv_obj_set_style_bg_color(line, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(line, 12, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *desc = lv_label_create(hero);
    lv_label_set_text(desc, "等待天气数据");
    lv_obj_set_style_text_font(desc, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(desc, lv_color_hex(0xb6c0ca), 0);
    lv_obj_clear_flag(desc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(desc, 32, 222);

    *temp_label = temp;
    *desc_label = desc;

    return hero;
}

void home_screen_build_tiles(lv_obj_t *grid, int page)
{
    if(grid == NULL) {
        return;
    }

    lv_obj_clean(grid);

    if(page == 0) {
        /* 第一页：左侧天气主卡，右侧 2x2 放 4 个 App */
        for(int i = 0; i < FIRST_PAGE_APPS; i++) {
            int idx = 1 + i;
            if(idx >= APP_COUNT) {
                break;
            }

            int col = i % 2;
            int row = i / 2;
            create_app_tile(grid, &s_apps[idx],
                            MARGIN_X + RIGHT_X + col * (TILE_W + GRID_GAP),
                            row * (TILE_H + GRID_GAP));
        }
        return;
    }

    /* 其他页：均匀 4x2，每页 8 个 */
    if(page < 1) {
        return;
    }

    int start = 1 + FIRST_PAGE_APPS + (page - 1) * HOME_APPS_PER_PAGE;
    for(int i = 0; i < HOME_APPS_PER_PAGE; i++) {
        int idx = start + i;
        if(idx >= APP_COUNT) {
            break;
        }

        int col = i % 4;
        int row = i / 4;
        create_app_tile(grid, &s_apps[idx],
                        MARGIN_X + col * (TILE_W + GRID_GAP),
                        row * (TILE_H + GRID_GAP));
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
        /* 20x20 的透明命中区，比 8px 的圆点好点；点击事件由事件模块注册 */
        lv_obj_t *hit = lv_obj_create(parent);
        lv_obj_remove_style_all(hit);
        lv_obj_set_pos(hit, x0 + i * 24, 552);
        lv_obj_set_size(hit, 20, 20);
        lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *dot = lv_obj_create(hit);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_white(), 0);
        /* 当前页由事件模块把透明度提到 100%，其余 30% */
        lv_obj_set_style_bg_opa(dot, LV_OPA_30, 0);
        lv_obj_center(dot);

        s_dots[i] = dot;
    }
}

/*
 * 单页时底部没有页码点，用一条很淡的指示条收尾，
 * 避免网格下方出现一块没有着落的空白。
 */
static void create_home_indicator(lv_obj_t *parent)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 120, 4);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_bg_color(bar, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_10, 0);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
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

    /* 时间 / 日期：与内容区共用 56 的左边线 */
    lv_obj_t *time_label = lv_label_create(scr);
    lv_label_set_text(time_label, "--:--");
    lv_obj_set_style_text_font(time_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(time_label, lv_color_white(), 0);
    lv_obj_set_pos(time_label, MARGIN_X, 10);

    lv_obj_t *date_label = lv_label_create(scr);
    lv_label_set_text(date_label, "---, --- --");
    lv_obj_set_style_text_font(date_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(date_label, lv_color_hex(0x8d939b), 0);
    lv_obj_set_pos(date_label, MARGIN_X, 72);

    /* 右上角锁屏按钮：右边缘与内容区对齐 */
    lv_obj_t *lock_btn = glass_panel(scr, 0, 0, 44, 44, LV_RADIUS_CIRCLE);
    lv_obj_align(lock_btn, LV_ALIGN_TOP_RIGHT, -MARGIN_X, 24);
    lv_obj_add_flag(lock_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lock_btn, home_screen_lock_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lock_icon = lv_label_create(lock_btn);
    lv_label_set_text(lock_icon, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(lock_icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lock_icon, lv_color_hex(0xe6e8ea), 0);
    lv_obj_center(lock_icon);

    /*
     * 横向滚动容器：手指拖动时内容跟手移动，松手按页吸附。
     * 每一页是一个 1024 宽的容器，页内再放天气主卡/应用卡。
     */
    lv_obj_t *viewport = lv_obj_create(scr);
    lv_obj_remove_style_all(viewport);
    lv_obj_set_pos(viewport, 0, CONTENT_Y);
    lv_obj_set_size(viewport, SCREEN_W, CONTENT_H);
    lv_obj_set_scroll_dir(viewport, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(viewport, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_snap_x(viewport, LV_SCROLL_SNAP_START);
    lv_obj_clear_flag(viewport, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_flex_flow(viewport, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(viewport, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(viewport, 0, 0);
    lv_obj_set_style_pad_column(viewport, 0, 0);

    lv_obj_t *weather_temp = NULL;
    lv_obj_t *weather_desc = NULL;

    for(int p = 0; p < PAGE_COUNT; p++) {
        lv_obj_t *page = lv_obj_create(viewport);
        lv_obj_remove_style_all(page);
        lv_obj_set_size(page, SCREEN_W, CONTENT_H);
        lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(page, LV_OBJ_FLAG_CLICKABLE);

        home_screen_build_tiles(page, p);

        /* 天气主卡只属于第一页，跟着页面一起滚动 */
        if(p == 0) {
            create_weather_hero(page, &s_apps[0], &weather_temp, &weather_desc);
        }
    }

    /* 多页显示页码点；单页用一条底部指示条收尾 */
    s_dot_count = 0;
    if(PAGE_COUNT > 1) {
        create_dots(scr);
    } else {
        create_home_indicator(scr);
    }

    /* 控件建好后交给事件模块：绑定、注册、定时器、首屏 */
    home_screen_event_init(scr, viewport, time_label, date_label,
                           weather_temp, weather_desc, s_dots, s_dot_count);

    lv_obj_add_event_cb(scr, home_page_deleted_cb, LV_EVENT_DELETE, NULL);

    /* auto_del：解锁进来后自动释放已不可见的锁屏，避免屏幕和定时器堆积 */
    lv_scr_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}
