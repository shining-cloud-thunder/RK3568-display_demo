/**
 * @file lock_screen_event.c
 * @brief 锁屏事件回调：滑块解锁判定、回弹动画、时间刷新
 */

#include "../include/lock_screen.h"
#include <time.h>

/* 解锁完成后不再重复触发 */
static bool s_unlocked = false;

/* 锁屏界面上的控件，由 lock_screen_event_init() 在创建后绑定 */
static lv_obj_t *s_slider = NULL;
static lv_obj_t *s_hint_label = NULL;
static lv_obj_t *s_time_label = NULL;
static lv_obj_t *s_date_label = NULL;

static void (*s_on_unlock)(void) = NULL;

/* 时间刷新定时器，锁屏销毁时要删掉，否则会访问已释放的 label */
static lv_timer_t *s_time_timer = NULL;

/* 回弹动画：把滑块当前值平滑拉回到 0 */
static void slider_anim_exec_cb(void *var, int32_t v)
{
    lv_slider_set_value((lv_obj_t *)var, v, LV_ANIM_OFF);
}

/* 滑块松手事件：判定解锁 or 回弹 */
void lock_screen_slider_released_cb(lv_event_t *e)
{
    if(s_unlocked) {
        return;
    }

    lv_obj_t *slider = lv_event_get_target(e);
    int32_t v = lv_slider_get_value(slider);

    if(v >= 100) {
        /* 滑到最右：解锁 */
        s_unlocked = true;
        lv_slider_set_value(slider, 100, LV_ANIM_ON);
        lv_label_set_text(s_hint_label, "Unlocked");

        if(s_on_unlock) {
            s_on_unlock();
        }
    }
    else if(v > 0) {
        /* 未到位：回弹到起点 */
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, slider);
        lv_anim_set_exec_cb(&a, slider_anim_exec_cb);
        lv_anim_set_values(&a, v, 0);
        lv_anim_set_time(&a, 200);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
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

/*
 * 绑定界面控件、重置状态，并完成事件注册。
 * 必须在所有控件创建完成之后调用，否则回调里拿到的指针是空的。
 */
void lock_screen_event_init(lv_obj_t *slider, lv_obj_t *hint_label,
                            lv_obj_t *time_label, lv_obj_t *date_label,
                            void (*on_unlock)(void))
{
    s_slider = slider;
    s_hint_label = hint_label;
    s_time_label = time_label;
    s_date_label = date_label;
    s_on_unlock = on_unlock;
    s_unlocked = false;

    /* 事件注册也放在这里，界面文件只负责创建控件 */
    lv_obj_add_event_cb(s_slider, lock_screen_slider_released_cb, LV_EVENT_RELEASED, NULL);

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

    s_slider = NULL;
    s_hint_label = NULL;
    s_time_label = NULL;
    s_date_label = NULL;
    s_unlocked = true;   /* 锁屏已销毁，屏蔽残留的回调 */
}
