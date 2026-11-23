/**
 * @file lock_screen_event.c
 * @brief 锁屏事件回调：滑块解锁判定、回弹动画、时间刷新
 */

#include "../include/lock_screen.h"
#include "../include/weather_page.h"
#include "../include/ui_image.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

/* 解锁完成后不再重复触发 */
static bool s_unlocked = false;

/* 锁屏界面上的控件，由 lock_screen_event_init() 在创建后绑定 */
static lv_obj_t *s_slider = NULL;
static lv_obj_t *s_hint_label = NULL;
static lv_obj_t *s_time_label = NULL;
static lv_obj_t *s_date_label = NULL;
static lv_obj_t *s_weather_icon = NULL;
static lv_obj_t *s_weather_temp = NULL;
static lv_obj_t *s_weather_city = NULL;
static lv_obj_t *s_weather_desc = NULL;

static void (*s_on_unlock)(void) = NULL;

/* 时间刷新定时器，锁屏销毁时要删掉，否则会访问已释放的 label */
static lv_timer_t *s_time_timer = NULL;

/* 回弹动画：把滑块当前值平滑拉回到 0 */
static void slider_anim_exec_cb(void *var, int32_t v)
{
    lv_slider_set_value((lv_obj_t *)var, v, LV_ANIM_OFF);
}

/* ------------------------------ 待机提示动画 ------------------------------ */

#define HINT_NUDGE_MAX 10        /* 轻推幅度：范围 0~1000，20 约等于 2%（约 13px） */
#define HINT_NUDGE_SWAYS 3       /* 每轮连续摆动几下 */
#define HINT_NUDGE_GAP_MS 5000   /* 两轮提示之间的间隔 */

/* true 表示当前是“待机轻推”在改滑块值，此时不要淡出提示文字 */
static bool s_hint_anim_active = false;
static lv_timer_t *s_nudge_timer = NULL;

static void hint_burst_start(void);

/* 一轮摆动结束后，隔 5 秒再开始下一轮（一次性定时器，触发后自动删除） */
static void hint_gap_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_nudge_timer = NULL;
    hint_burst_start();
}

static void hint_nudge_exec_cb(void *var, int32_t v)
{
    lv_slider_set_value((lv_obj_t *)var, v, LV_ANIM_OFF);
}

static void hint_burst_ready_cb(lv_anim_t *a)
{
    (void)a;
    s_hint_anim_active = false;

    if(s_slider == NULL || s_unlocked) {
        return;
    }

    s_nudge_timer = lv_timer_create(hint_gap_timer_cb, HINT_NUDGE_GAP_MS, NULL);
    if(s_nudge_timer != NULL) {
        lv_timer_set_repeat_count(s_nudge_timer, 1);
    }
}

/* 一轮提示：在 0~20 之间连续来回摆 HINT_NUDGE_SWAYS 下 */
static void hint_burst_start(void)
{
    if(s_slider == NULL || s_unlocked) {
        return;
    }

    if(s_nudge_timer != NULL) {
        lv_timer_del(s_nudge_timer);
        s_nudge_timer = NULL;
    }
    /* 防御：万一有残留的同名动画，先清掉，避免多个动画同时改值 */
    lv_anim_del(s_slider, hint_nudge_exec_cb);

    s_hint_anim_active = true;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_slider);
    lv_anim_set_exec_cb(&a, hint_nudge_exec_cb);
    // 轻推幅度：范围 0~20，20 约等于 2%（约 13px）
    lv_anim_set_values(&a, 0, HINT_NUDGE_MAX);
    lv_anim_set_time(&a, 450);
    lv_anim_set_playback_time(&a, 450);
    lv_anim_set_repeat_count(&a, HINT_NUDGE_SWAYS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_ready_cb(&a, hint_burst_ready_cb);
    lv_anim_start(&a);
}

static void hint_nudge_stop(void)
{
    s_hint_anim_active = false;

    if(s_slider != NULL) {
        lv_anim_del(s_slider, hint_nudge_exec_cb);
    }
    if(s_nudge_timer != NULL) {
        lv_timer_del(s_nudge_timer);
        s_nudge_timer = NULL;
    }
}

/* 旋钮光晕呼吸：阴影透明度在 60~120 之间循环 */
static void knob_glow_exec_cb(void *var, int32_t v)
{
    lv_obj_set_style_shadow_opa((lv_obj_t *)var, (lv_opa_t)(60 + v * 60 / 100), LV_PART_KNOB);
}

static void knob_glow_start(void)
{
    if(s_slider == NULL) {
        return;
    }

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_slider);
    lv_anim_set_exec_cb(&a, knob_glow_exec_cb);
    lv_anim_set_values(&a, 0, 100);
    lv_anim_set_time(&a, 1800);
    lv_anim_set_playback_time(&a, 1800);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

/* 一按下就停掉轻推提示，把控制权交还给用户 */
static void slider_pressed_cb(lv_event_t *e)
{
    (void)e;
    hint_nudge_stop();
}

/* 回弹结束后重新开始一轮提示 */
static void hint_resume_ready_cb(lv_anim_t *a)
{
    (void)a;
    hint_burst_start();
}

/* 滑块松手事件：判定解锁 or 回弹 */
void lock_screen_slider_released_cb(lv_event_t *e)
{
    if(s_unlocked) {
        return;
    }

    lv_obj_t *slider = lv_event_get_target(e);
    int32_t v = lv_slider_get_value(slider);

    if(v >= 1000) {
        /* 滑到最右：解锁 */
        s_unlocked = true;
        lv_slider_set_value(slider, 1000, LV_ANIM_ON);
        lv_label_set_text(s_hint_label, "已解锁");

        if(s_on_unlock) {
            s_on_unlock();
        }
    }
    else if(v > 0) {
        /* 未到位：回弹到起点，回弹结束后恢复提示 */
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, slider);
        lv_anim_set_exec_cb(&a, slider_anim_exec_cb);
        lv_anim_set_values(&a, v, 0);
        lv_anim_set_time(&a, 200);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_ready_cb(&a, hint_resume_ready_cb);
        lv_anim_start(&a);
    }
    else {
        /* 用户只是点了一下没拖动，直接恢复提示 */
        hint_burst_start();
    }
}

/* 每秒刷新时间和日期 */
void lock_screen_update_time_cb(lv_timer_t *t)
{
    (void)t;

    if(s_time_label == NULL || s_date_label == NULL) {
        return;
    }

    time_t now = time(NULL);
    struct tm *tm_now = localtime(&now);

    char buf[32];
    strftime(buf, sizeof(buf), "%H:%M", tm_now);
    lv_label_set_text(s_time_label, buf);

    strftime(buf, sizeof(buf), "%Y-%m-%d", tm_now);
    lv_label_set_text(s_date_label, buf);
}

/* 拖动时让槽内提示文字逐渐淡出：滑到 40% 就完全消失 */
void lock_screen_slider_value_cb(lv_event_t *e)
{
    if(s_hint_label == NULL) {
        return;
    }

    /* 已解锁时保留 "已解锁" 文案，不再淡出 */
    if(s_unlocked) {
        lv_obj_set_style_text_opa(s_hint_label, LV_OPA_COVER, 0);
        return;
    }

    /* 待机轻推动画引起的值变化，不参与提示文字淡出 */
    if(s_hint_anim_active) {
        return;
    }

    lv_obj_t *slider = lv_event_get_target(e);
    int32_t v = lv_slider_get_value(slider);
    if(v < 0) {
        v = 0;
    }
    if(v > 400) {
        v = 400;
    }

    lv_opa_t opa = (lv_opa_t)((int32_t)LV_OPA_90 - (int32_t)LV_OPA_90 * v / 400);
    lv_obj_set_style_text_opa(s_hint_label, opa, 0);
}

/* 当前卡片上显示的锁屏城市 id，用于判断是否已经跟上位置变化 */
static char s_lock_city_id[32];

static void weather_show_empty(void)
{
    lv_label_set_text(s_weather_temp, "--°C");
    lv_label_set_text(s_weather_desc, "");
    lv_obj_add_flag(s_weather_icon, LV_OBJ_FLAG_HIDDEN);
}

static void weather_show_values(const weather_info_t *info)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%d°C", info->temperature);
    lv_label_set_text(s_weather_temp, buf);
    lv_label_set_text(s_weather_desc, info->description ? info->description : "");

    const char *icon_path = weather_page_icon_path(info->description);
    if(!ui_image_set_sized(s_weather_icon, icon_path, 48)) {
        lv_obj_add_flag(s_weather_icon, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_weather_icon, LV_OBJ_FLAG_HIDDEN);
    }
}

void lock_screen_weather_sync_location(void)
{
    if(s_weather_icon == NULL || s_weather_temp == NULL ||
       s_weather_city == NULL || s_weather_desc == NULL) {
        return;
    }

    weather_location_t lock;
    weather_service_lock_get_location(&lock);
    if(strcmp(lock.name, s_lock_city_id) == 0) {
        return;
    }

    snprintf(s_lock_city_id, sizeof(s_lock_city_id), "%s", lock.name);
    lv_label_set_text(s_weather_city, weather_service_city_display(lock.name));

    /* 城市换过了，旧快照不属于它，先显示占位；新数据到了再填 */
    weather_info_t info;
    if(weather_service_lock_get(&info) && strcmp(info.city, lock.name) == 0) {
        weather_show_values(&info);
    } else {
        weather_show_empty();
    }
}

void lock_screen_weather_update(const weather_info_t *info)
{
    if(info == NULL || s_weather_icon == NULL || s_weather_temp == NULL ||
       s_weather_city == NULL || s_weather_desc == NULL) {
        return;
    }

    weather_location_t lock;
    weather_service_lock_get_location(&lock);

    /* 数据必须属于当前锁屏城市，否则丢弃，避免旧城市数值挂到新城市名下 */
    if(strcmp(info->city, lock.name) != 0) {
        return;
    }

    snprintf(s_lock_city_id, sizeof(s_lock_city_id), "%s", lock.name);
    lv_label_set_text(s_weather_city, weather_service_city_display(lock.name));
    weather_show_values(info);
}

/*
 * 绑定界面控件、重置状态，并完成事件注册。
 * 必须在所有控件创建完成之后调用，否则回调里拿到的指针是空的。
 */
void lock_screen_event_init(lv_obj_t *slider, lv_obj_t *hint_label,
                            lv_obj_t *time_label, lv_obj_t *date_label,
                            lv_obj_t *weather_icon, lv_obj_t *weather_temp,
                            lv_obj_t *weather_city, lv_obj_t *weather_desc,
                            void (*on_unlock)(void))
{
    s_slider = slider;
    s_hint_label = hint_label;
    s_time_label = time_label;
    s_date_label = date_label;
    s_weather_icon = weather_icon;
    s_weather_temp = weather_temp;
    s_weather_city = weather_city;
    s_weather_desc = weather_desc;
    s_on_unlock = on_unlock;
    s_unlocked = false;
    s_hint_anim_active = false;

    /* 城市名直接取自锁屏位置（不依赖网络）；数据有且属于该城市才回填 */
    s_lock_city_id[0] = '\0';
    lock_screen_weather_sync_location();

    /* 事件注册也放在这里，界面文件只负责创建控件 */
    lv_obj_add_event_cb(s_slider, lock_screen_slider_released_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_slider, lock_screen_slider_value_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_slider, slider_pressed_cb, LV_EVENT_PRESSED, NULL);

    /* 待机提示：每 5 秒来一轮、每轮摆动三下，同时旋钮光晕呼吸 */
    hint_burst_start();
    knob_glow_start();

    /* 上一次的定时器若还在（极端情况）先删掉，保证同一时刻只有一个 */
    if(s_time_timer) {
        lv_timer_del(s_time_timer);
        s_time_timer = NULL;
    }
    s_time_timer = lv_timer_create(lock_screen_update_time_cb, 1000, NULL);
}

void lock_screen_event_deinit(void)
{
    if(s_time_timer) {
        lv_timer_del(s_time_timer);
        s_time_timer = NULL;
    }

    /* 停掉挂在滑块上的轻推/光晕动画，以及等待中的提示间隔定时器 */
    if(s_slider != NULL) {
        lv_anim_del(s_slider, NULL);
    }
    if(s_nudge_timer != NULL) {
        lv_timer_del(s_nudge_timer);
        s_nudge_timer = NULL;
    }
    s_hint_anim_active = false;

    s_slider = NULL;
    s_hint_label = NULL;
    s_time_label = NULL;
    s_date_label = NULL;
    s_weather_icon = NULL;
    s_weather_temp = NULL;
    s_weather_city = NULL;
    s_weather_desc = NULL;
    s_lock_city_id[0] = '\0';
    s_unlocked = true;   /* 锁屏已销毁，屏蔽残留的回调 */
}
