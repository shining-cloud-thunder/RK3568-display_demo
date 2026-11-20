/**
 * @file lock_screen.c
 * @brief 划屏解锁界面（Slide to unlock）实现
 *
 * 交互：拖动底部滑块到最右侧触发解锁；松手未到位则自动回弹到起点。
 * 解锁成功后调用用户提供的回调（由调用方决定切换到哪个界面）。
 */

#include "lock_screen.h"
#include <time.h>

/* 解锁完成后不再重复触发 */
static bool s_unlocked = false;

static lv_obj_t *s_slider;
static lv_obj_t *s_hint_label;
static lv_obj_t *s_time_label;
static lv_obj_t *s_date_label;

static void (*s_on_unlock)(void) = NULL;

/* 回弹动画：把滑块当前值平滑拉回到 0 */
static void slider_anim_exec_cb(void *var, int32_t v)
{
    lv_slider_set_value((lv_obj_t *)var, v, LV_ANIM_OFF);
}

/* 滑块松手事件：判定解锁 or 回弹 */
static void slider_released_cb(lv_event_t *e)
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
static void update_time_cb(lv_timer_t *t)
{
    (void)t;

    time_t now = time(NULL);
    struct tm *tm_now = localtime(&now);

    char buf[32];
    strftime(buf, sizeof(buf), "%H:%M", tm_now);
    lv_label_set_text(s_time_label, buf);

    strftime(buf, sizeof(buf), "%Y-%m-%d", tm_now);
    lv_label_set_text(s_date_label, buf);
}

void lock_screen_show(void (*on_unlock)(void))
{
    s_unlocked = false;
    s_on_unlock = on_unlock;

    /* 锁屏根屏幕 */
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);

    /* 时间（大字号） */
    s_time_label = lv_label_create(scr);
    lv_label_set_text(s_time_label, "--:--");
    lv_obj_set_style_text_color(s_time_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_time_label, &lv_font_montserrat_24, 0);
    lv_obj_align(s_time_label, LV_ALIGN_TOP_MID, 0, 40);

    /* 日期 */
    s_date_label = lv_label_create(scr);
    lv_label_set_text(s_date_label, "----/--/--");
    lv_obj_set_style_text_color(s_date_label, lv_color_hex(0x9e9e9e), 0);
    lv_obj_set_style_text_font(s_date_label, &lv_font_montserrat_14, 0);
    lv_obj_align(s_date_label, LV_ALIGN_TOP_MID, 0, 70);

    /* 解锁滑块 */
    s_slider = lv_slider_create(scr);
    lv_obj_set_size(s_slider, lv_pct(70), 50);
    lv_obj_align(s_slider, LV_ALIGN_BOTTOM_MID, 0, -60);
    lv_slider_set_range(s_slider, 0, 100);
    lv_slider_set_value(s_slider, 0, LV_ANIM_OFF);

    /* 滑槽（未滑动部分） */
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(0x3a3f47), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_slider, 25, LV_PART_MAIN);

    /* 已滑动部分（指示条） */
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(0x00c853), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_slider, 25, LV_PART_INDICATOR);

    /* 圆形滑块 */
    lv_obj_set_style_bg_color(s_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_slider, 6, LV_PART_KNOB);

    lv_obj_add_event_cb(s_slider, slider_released_cb, LV_EVENT_RELEASED, NULL);

    /* 提示文字（放在滑块上方） */
    s_hint_label = lv_label_create(scr);
    lv_label_set_text(s_hint_label, "滑动解锁");
    lv_obj_set_style_text_color(s_hint_label, lv_color_hex(0x9e9e9e), 0);
    lv_obj_set_style_text_font(s_hint_label, &lv_font_montserrat_14, 0);
    lv_obj_align_to(s_hint_label, s_slider, LV_ALIGN_OUT_TOP_MID, 0, -8);

    /* 定时刷新时间 */
    lv_timer_create(update_time_cb, 1000, NULL);

    lv_scr_load(scr);
}
