/**
 * @file home_screen_event.c
 * @brief 主页面事件回调：点击 App 图标后的"同色扩展 + 内容淡入"转场
 */

#include "../include/home_screen.h"
#include "../include/lock_screen.h"
#include "../include/weather_service.h"
#include "../include/ui_fonts.h"

#include <stdio.h>
#include <time.h>

/* ------------------------------ App 打开转场 ------------------------------ */

#define TRANS_EXPAND_MS 220   /* 图标颜色扩展铺满全屏的时长 (ms) */
#define TRANS_FADE_MS   140   /* 遮罩淡出、露出新页面的时长 (ms) */
#define TRANS_RADIUS    22    /* 与卡片圆角保持一致，扩展时圆角收为 0 */

/* 转场期间的临时状态；同一时刻只允许一个转场，所以用静态变量就够了 */
static lv_obj_t     *s_mask = NULL;          /* 盖在最上层的纯色遮罩 */
static lv_area_t     s_icon_area;            /* 被点图标在屏幕上的绝对坐标 */
static const app_def_t *s_target_app = NULL; /* 本次要打开的应用 */
static lv_obj_t     *s_home_scr = NULL;      /* 打开 App 前的主页屏幕，返回时切回 */
static bool          s_busy = false;         /* 动画期间禁止重复进入 */

/* 动画回调只传 0~1000 的进度，这里手动做线性插值 */
static int32_t lerp_i32(int32_t from, int32_t to, int32_t p)
{
    return from + (to - from) * p / 1000;
}

/*
 * 新建目标 App 页面。
 * 页面创建函数由应用表 s_apps 提供；没实现的 App 用统一的 Coming soon 占位页。
 */
static lv_obj_t *app_page_create(const app_def_t *app)
{
    if(app->create != NULL) {
        return app->create(app);
    }

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f1115), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部色条：用图标同色，强化"从这个图标长出来"的连续性 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, lv_pct(100), 72);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    /* 页面标题 */
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 28, 22);

    /* 占位内容 */
    lv_obj_t *tip = lv_label_create(scr);
    lv_label_set_text(tip, "敬请期待");
    lv_obj_set_style_text_font(tip, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(tip, lv_color_hex(0x9aa0a6), 0);
    lv_obj_center(tip);

    return scr;
}

/* 阶段一：遮罩从图标矩形逐步扩展到全屏，圆角同时从 26 收到 0 */
static void trans_expand_exec_cb(void *var, int32_t p)
{
    lv_obj_t *mask = (lv_obj_t *)var;

    /* layer_top 覆盖整个屏幕，用它的坐标作为"全屏矩形"的目标值 */
    lv_area_t full;
    lv_obj_get_coords(lv_layer_top(), &full);

    /* 起点 s_icon_area、终点 full，按进度 p 插值出当前矩形 */
    lv_area_t cur;
    cur.x1 = lerp_i32(s_icon_area.x1, full.x1, p);
    cur.y1 = lerp_i32(s_icon_area.y1, full.y1, p);
    cur.x2 = lerp_i32(s_icon_area.x2, full.x2, p);
    cur.y2 = lerp_i32(s_icon_area.y2, full.y2, p);

    lv_obj_set_pos(mask, cur.x1, cur.y1);
    lv_obj_set_size(mask, lv_area_get_width(&cur), lv_area_get_height(&cur));
    lv_obj_set_style_radius(mask, lerp_i32(TRANS_RADIUS, 0, p), 0);
}

/* 遮罩透明度动画（LVGL 的动画回调是二参数签名，这里包装一下） */
static void trans_opa_exec_cb(void *var, int32_t v)
{
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

/* 淡出结束：遮罩已经不可见，可以安全删除 */
static void trans_fade_ready_cb(lv_anim_t *a)
{
    (void)a;
    if(s_mask) {
        lv_obj_del(s_mask);
        s_mask = NULL;
    }
    s_busy = false;
}

/*
 * 阶段二：遮罩已经铺满全屏。
 * 这个瞬间整屏都是纯色，正好用来切页，切页时的闪烁/撕裂都被盖住；
 * 随后让遮罩淡出，看起来就是新页面的内容淡入。
 */
static void trans_expand_ready_cb(lv_anim_t *a)
{
    (void)a;

    /* 1. 创建并加载目标页面（旧主页暂时保留，方便以后做返回） */
    lv_scr_load(app_page_create(s_target_app));

    /* 2. 遮罩从全不透明淡出到全透明，露出下面的新页面 */
    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, s_mask);
    lv_anim_set_values(&fade, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_time(&fade, TRANS_FADE_MS);
    lv_anim_set_exec_cb(&fade, trans_opa_exec_cb);
    lv_anim_set_ready_cb(&fade, trans_fade_ready_cb);
    lv_anim_start(&fade);
}

/*
 * 点击应用图标：
 *   1) 在 layer_top 上盖一个和图标同色、同位置、同圆角的矩形
 *   2) 220ms 内把它扩展到全屏
 *   3) 铺满时切换页面，再淡出遮罩，露出 App 页面
 * layer_top 独立于屏幕，切换页面时遮罩不会被一起销毁。
 */
void home_screen_app_clicked_cb(lv_event_t *e)
{
    if(s_busy) return;  /* 上一段转场还没结束，忽略这次点击 */

    s_target_app = (const app_def_t *)lv_event_get_user_data(e);
    lv_obj_get_coords(lv_event_get_target(e), &s_icon_area);
    s_home_scr = lv_scr_act();
    s_busy = true;

    s_mask = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_mask);
    lv_obj_set_pos(s_mask, s_icon_area.x1, s_icon_area.y1);
    lv_obj_set_size(s_mask, lv_area_get_width(&s_icon_area), lv_area_get_height(&s_icon_area));
    lv_obj_set_style_radius(s_mask, TRANS_RADIUS, 0);
    lv_obj_set_style_bg_color(s_mask, lv_color_hex(s_target_app->color), 0);
    lv_obj_set_style_bg_opa(s_mask, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_mask, LV_OBJ_FLAG_CLICKABLE);  /* 吃掉动画期间的点击，防止连点 */

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, s_mask);
    lv_anim_set_values(&anim, 0, 1000);
    lv_anim_set_time(&anim, TRANS_EXPAND_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&anim, trans_expand_exec_cb);
    lv_anim_set_ready_cb(&anim, trans_expand_ready_cb);
    lv_anim_start(&anim);
}

/*
 * 清理转场残留：先停掉挂在遮罩上的动画，再删遮罩，避免动画回调访问已释放对象。
 */
void home_screen_event_reset(void)
{
    if(s_mask) {
        lv_anim_del(s_mask, NULL);
        lv_obj_del(s_mask);
        s_mask = NULL;
    }
    s_target_app = NULL;
    s_home_scr = NULL;
    s_busy = false;
}

/* ------------------------------ App 返回转场 ------------------------------ */

/* 阶段一（逆向）：遮罩从全屏收缩回图标矩形，圆角从 0 回到 26 */
static void trans_collapse_exec_cb(void *var, int32_t p)
{
    lv_obj_t *mask = (lv_obj_t *)var;

    lv_area_t full;
    lv_obj_get_coords(lv_layer_top(), &full);

    lv_area_t cur;
    cur.x1 = lerp_i32(full.x1, s_icon_area.x1, p);
    cur.y1 = lerp_i32(full.y1, s_icon_area.y1, p);
    cur.x2 = lerp_i32(full.x2, s_icon_area.x2, p);
    cur.y2 = lerp_i32(full.y2, s_icon_area.y2, p);

    lv_obj_set_pos(mask, cur.x1, cur.y1);
    lv_obj_set_size(mask, lv_area_get_width(&cur), lv_area_get_height(&cur));
    lv_obj_set_style_radius(mask, lerp_i32(0, TRANS_RADIUS, p), 0);
}

/* 收缩结束：遮罩正好盖住图标，删掉后看到的就是主页本身 */
static void trans_collapse_ready_cb(lv_anim_t *a)
{
    (void)a;
    if(s_mask) {
        lv_obj_del(s_mask);
        s_mask = NULL;
    }
    s_busy = false;
}

/*
 * 关闭当前 App，逆向播放"同色遮罩收缩回图标"的转场。
 * 调用方把自己的页面对象传进来，函数内部负责切回主页并释放该页面。
 */
void home_screen_close_app(lv_obj_t *app_page)
{
    if(s_busy || s_target_app == NULL || s_home_scr == NULL) {
        /* 没有转场信息（理论上不会发生）：直接切回主页 */
        if(s_home_scr) {
            lv_scr_load(s_home_scr);
        }
        if(app_page) {
            lv_obj_del(app_page);
        }
        return;
    }

    s_busy = true;

    /* 1) 铺一张和 App 同色的全屏遮罩 */
    s_mask = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_mask);

    lv_area_t full;
    lv_obj_get_coords(lv_layer_top(), &full);
    lv_obj_set_pos(s_mask, full.x1, full.y1);
    lv_obj_set_size(s_mask, lv_area_get_width(&full), lv_area_get_height(&full));
    lv_obj_set_style_radius(s_mask, 0, 0);
    lv_obj_set_style_bg_color(s_mask, lv_color_hex(s_target_app->color), 0);
    lv_obj_set_style_bg_opa(s_mask, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_mask, LV_OBJ_FLAG_CLICKABLE);  /* 动画期间吃掉点击 */

    /* 2) 遮罩已经铺满，立刻切回主页并释放 App 页面 */
    lv_scr_load(s_home_scr);
    if(app_page) {
        lv_obj_del(app_page);
    }

    /* 3) 遮罩从全屏收缩回图标位置 */
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, s_mask);
    lv_anim_set_values(&anim, 0, 1000);
    lv_anim_set_time(&anim, TRANS_EXPAND_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&anim, trans_collapse_exec_cb);
    lv_anim_set_ready_cb(&anim, trans_collapse_ready_cb);
    lv_anim_start(&anim);
}

/* ------------------------------ 主页状态与翻页 ------------------------------ */

static lv_obj_t *s_pg_grid = NULL;
static lv_obj_t *s_pg_time = NULL;
static lv_obj_t *s_pg_date = NULL;
static lv_obj_t *s_pg_wtemp = NULL;
static lv_obj_t *s_pg_wdesc = NULL;
static lv_obj_t **s_pg_dots = NULL;
static int s_pg_dot_count = 0;
static int s_pg_index = 0;
static lv_timer_t *s_pg_timer = NULL;
static unsigned s_pg_weather_ver = 0xFFFFFFFFu;

/* 切换页码：重建网格 + 更新页码点颜色 */
static void home_show_page(int page)
{
    if(s_pg_grid == NULL) {
        return;
    }

    int pages = home_screen_page_count();
    if(pages < 1) {
        pages = 1;
    }
    if(page < 0) {
        page = 0;
    }
    if(page >= pages) {
        page = pages - 1;
    }
    s_pg_index = page;

    home_screen_build_tiles(s_pg_grid, page);

    for(int i = 0; i < s_pg_dot_count; i++) {
        if(s_pg_dots[i] == NULL) {
            continue;
        }
        lv_obj_set_style_bg_opa(s_pg_dots[i], i == page ? LV_OPA_COVER : LV_OPA_30, 0);
    }
}

/* 左右滑动翻页：延后到事件处理结束再切页，避免在事件回调里删除当前目标 */
static void home_async_page(void *p)
{
    home_show_page((int)(intptr_t)p);
}

static void home_gesture_cb(lv_event_t *e)
{
    (void)e;

    int pages = home_screen_page_count();
    if(pages <= 1) {
        return;
    }

    lv_indev_t *indev = lv_indev_get_act();
    if(indev == NULL) {
        return;
    }

    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    int target = s_pg_index;
    if(dir == LV_DIR_LEFT) {
        target = s_pg_index + 1;
    }
    else if(dir == LV_DIR_RIGHT) {
        target = s_pg_index - 1;
    }
    else {
        return;
    }

    if(target < 0) {
        target = 0;
    }
    if(target >= pages) {
        target = pages - 1;
    }

    if(target != s_pg_index) {
        lv_async_call(home_async_page, (void *)(intptr_t)target);
    }
}

static void home_dot_clicked_cb(lv_event_t *e)
{
    int page = (int)(intptr_t)lv_event_get_user_data(e);
    home_show_page(page);
}

/* 时间/日期 + 天气胶囊刷新；天气按版本号避免每秒重刷 */
static void home_update_header(void)
{
    if(s_pg_time == NULL || s_pg_date == NULL) {
        return;
    }

    time_t now = time(NULL);
    struct tm *tm_now = localtime(&now);

    char buf[64];
    if(tm_now != NULL) {
        strftime(buf, sizeof(buf), "%H:%M", tm_now);
        lv_label_set_text(s_pg_time, buf);
        snprintf(buf, sizeof(buf), "%d月%d日", tm_now->tm_mon + 1, tm_now->tm_mday);
        lv_label_set_text(s_pg_date, buf);
    }

    unsigned version = weather_service_page_version();
    if(version == s_pg_weather_ver) {
        return;
    }

    weather_info_t info;
    if(!weather_service_page_get(&info)) {
        return;
    }
    s_pg_weather_ver = version;

    if(s_pg_wtemp != NULL) {
        snprintf(buf, sizeof(buf), "%d°C", info.temperature);
        lv_label_set_text(s_pg_wtemp, buf);
    }
    if(s_pg_wdesc != NULL) {
        snprintf(buf, sizeof(buf), "%s · %s",
                 info.description ? info.description : "--",
                 weather_service_city_display(info.city));
        lv_label_set_text(s_pg_wdesc, buf);
    }
}

static void home_tick_cb(lv_timer_t *t)
{
    (void)t;
    home_update_header();
}

void home_screen_lock_btn_cb(lv_event_t *e)
{
    (void)e;
    lock_screen_show(home_screen_show);
}

void home_screen_event_init(lv_obj_t *screen, lv_obj_t *grid,
                            lv_obj_t *time_label, lv_obj_t *date_label,
                            lv_obj_t *weather_temp, lv_obj_t *weather_desc,
                            lv_obj_t **dots, int dot_count)
{
    s_pg_grid = grid;
    s_pg_time = time_label;
    s_pg_date = date_label;
    s_pg_wtemp = weather_temp;
    s_pg_wdesc = weather_desc;
    s_pg_dots = dots;
    s_pg_dot_count = dot_count;
    s_pg_index = 0;
    s_pg_weather_ver = 0xFFFFFFFFu;

    /* 卡片和网格都开了 EVENT_BUBBLE，滑动手势最终冒泡到屏幕 */
    lv_obj_add_event_cb(screen, home_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* 页码点：事件挂在 20x20 的命中区（圆点的父对象）上 */
    for(int i = 0; i < dot_count; i++) {
        if(dots[i] == NULL) {
            continue;
        }
        lv_obj_t *hit = lv_obj_get_parent(dots[i]);
        if(hit != NULL) {
            lv_obj_add_event_cb(hit, home_dot_clicked_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)i);
        }
    }

    home_show_page(0);
    home_update_header();

    if(s_pg_timer != NULL) {
        lv_timer_del(s_pg_timer);
        s_pg_timer = NULL;
    }
    s_pg_timer = lv_timer_create(home_tick_cb, 1000, NULL);
}

void home_screen_event_deinit(void)
{
    if(s_pg_timer != NULL) {
        lv_timer_del(s_pg_timer);
        s_pg_timer = NULL;
    }

    s_pg_grid = NULL;
    s_pg_time = NULL;
    s_pg_date = NULL;
    s_pg_wtemp = NULL;
    s_pg_wdesc = NULL;
    s_pg_dots = NULL;
    s_pg_dot_count = 0;
    s_pg_index = 0;
    s_pg_weather_ver = 0xFFFFFFFFu;
}
