/**
 * @file lock_screen.c
 * @brief 划屏解锁界面（Slide to unlock）实现
 *
 * 交互：拖动底部滑块到最右侧触发解锁；松手未到位则自动回弹到起点。
 * 解锁成功后调用用户提供的回调（由调用方决定切换到哪个界面）。
 * 事件逻辑见 lock_screen_event.c。
 */

#include "../include/lock_screen.h"
#include "../include/weather_box.h"
#include "../include/weather_service.h"

/* 背景图资源：screen_ui/imgs/mountain.c，1024x600 的 SJPG 压缩图 */
LV_IMG_DECLARE(mountain);

/* 锁屏被销毁时（切到主页）停掉定时器，防止访问已释放的控件 */
static void lock_screen_deleted_cb(lv_event_t *e)
{
    (void)e;
    lock_screen_event_deinit();
}

void lock_screen_show(void (*on_unlock)(void))
{
    /* 锁屏根屏幕 */
    lv_obj_t *scr = lv_obj_create(NULL);
    /* 背景图要和屏幕严格对齐，去掉屏幕内边距 */
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);

    /*
     * 背景图：必须第一个创建，保证它在所有控件的最底层。
     * 图片尺寸与屏幕一致，所以直接放在 (0,0)，不需要缩放。
     */
    lv_obj_t *bg = lv_img_create(scr);
    lv_img_set_src(bg, &mountain);
    lv_obj_set_pos(bg, 0, 0);

    /* 日期（放在上方，字号 14 -> 28） */
    lv_obj_t *date_label = lv_label_create(scr);
    lv_label_set_text(date_label, "----/--/--");
    lv_obj_set_style_text_color(date_label, lv_color_hex(0x9e9e9e), 0);
    lv_obj_set_style_text_font(date_label, &lv_font_montserrat_28, 0);
    // `LV_ALIGN_TOP_MID` ：以父对象（这里是整个屏幕） 顶部中点 为锚点
    lv_obj_align(date_label, LV_ALIGN_TOP_MID, 0, 36);

    /* 时间（放在下方，字号 24 -> 48） */
    lv_obj_t *time_label = lv_label_create(scr);
    lv_label_set_text(time_label, "--:--");
    lv_obj_set_style_text_color(time_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(time_label, &lv_font_montserrat_48, 0);
    lv_obj_align(time_label, LV_ALIGN_TOP_MID, 0, 80);

    /* 天气卡片：放在左上角，距屏幕左边、上边各 40px */
    lv_obj_t *weather_box = weather_box_create(scr);
    lv_obj_align(weather_box, LV_ALIGN_TOP_LEFT, 40, 40);

    /* 重新进锁屏时卡片是新建的，先用服务里的最近快照回填，避免显示占位符 */
    weather_info_t weather;
    if(weather_service_lock_get(&weather)) {
        weather_box_update(&weather);
    }

    /* 解锁滑块 */
    lv_obj_t *slider = lv_slider_create(scr);
    lv_obj_set_size(slider, lv_pct(70), 50);
    lv_obj_align(slider, LV_ALIGN_BOTTOM_MID, 0, -60);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, 0, LV_ANIM_OFF);

    /* 滑槽（未滑动部分） */
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x3a3f47), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, 25, LV_PART_MAIN);

    /* 已滑动部分（指示条） */
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x3399ff), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, 25, LV_PART_INDICATOR);

    /* 圆形滑块 */
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x3300ff), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 6, LV_PART_KNOB);

    /* 提示文字（放在滑块上方） */
    lv_obj_t *hint_label = lv_label_create(scr);
    lv_label_set_text(hint_label, "滑动解锁");
    lv_obj_set_style_text_color(hint_label, lv_color_hex(0x9e9e9e), 0);
    lv_obj_set_style_text_font(hint_label, &lv_font_montserrat_14, 0);
    lv_obj_align_to(hint_label, slider, LV_ALIGN_OUT_TOP_MID, 0, -8);

    /* 控件都创建好了，绑定、事件注册和定时器都交给事件模块 */
    lock_screen_event_init(slider, hint_label, time_label, date_label, on_unlock);

    lv_obj_add_event_cb(scr, lock_screen_deleted_cb, LV_EVENT_DELETE, NULL);

    /* auto_del：切走后自动释放旧屏幕（主页），避免反复锁屏/解锁泄漏 */
    lv_scr_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}
