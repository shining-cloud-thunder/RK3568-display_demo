/**
 * @file lock_screen.c
 * @brief 划屏解锁界面（Slide to unlock）实现
 *
 * 交互：拖动底部滑块到最右侧触发解锁；松手未到位则自动回弹到起点。
 * 解锁成功后调用用户提供的回调（由调用方决定切换到哪个界面）。
 * 事件逻辑见 lock_screen_event.c。
 */

#include "../include/lock_screen.h"
#include "../include/ui_fonts.h"

/* 天气图标资源：由 screen_ui/imgs/sunny.c 导出 */
LV_IMG_DECLARE(sunny);

/* 背景图资源：screen_ui/imgs/mountain.c，1024x600 的 SJPG 压缩图 */
LV_IMG_DECLARE(mountain);

/* 锁屏被销毁时（切到主页）停掉定时器，防止访问已释放的控件 */
static void lock_screen_deleted_cb(lv_event_t *e)
{
    (void)e;
    lock_screen_event_deinit();
}

/*
 * 背景图缓存：SJPG 是分条解码的，如果每次重绘都走解码器，
 * 滑块动画会让背景在每一帧都重新解一次 JPEG。
 * 所以第一次进锁屏时把整幅图解成常驻的 TRUE_COLOR 缓冲，
 * 之后重绘只是内存拷贝（约 2.4MB，应用生命周期内不释放）。
 * 解码失败时退回原来的分条解码，保证界面仍能显示。
 */
static lv_img_dsc_t s_bg_dsc;
static bool s_bg_ready = false;

static const lv_img_dsc_t *lock_bg_get(void)
{
    if(s_bg_ready) {
        return &s_bg_dsc;
    }

    lv_img_decoder_dsc_t dec;
    if(lv_img_decoder_open(&dec, &mountain, lv_color_white(), 0) != LV_RES_OK) {
        return &mountain;
    }

    lv_coord_t w = dec.header.w;
    lv_coord_t h = dec.header.h;
    lv_color_t *pix = lv_mem_alloc((size_t)w * (size_t)h * sizeof(lv_color_t));
    if(pix == NULL) {
        lv_img_decoder_close(&dec);
        return &mountain;
    }

    bool ok = true;
    for(lv_coord_t y = 0; y < h; y++) {
        if(lv_img_decoder_read_line(&dec, 0, y, w, (uint8_t *)(pix + (size_t)y * (size_t)w)) != LV_RES_OK) {
            ok = false;
            break;
        }
    }
    lv_img_decoder_close(&dec);

    if(!ok) {
        lv_mem_free(pix);
        return &mountain;
    }

    s_bg_dsc.header.always_zero = 0;
    s_bg_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    s_bg_dsc.header.w = w;
    s_bg_dsc.header.h = h;
    s_bg_dsc.data = (const uint8_t *)pix;
    s_bg_dsc.data_size = (uint32_t)((size_t)w * (size_t)h * sizeof(lv_color_t));
    s_bg_ready = true;

    return &s_bg_dsc;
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
    lv_img_set_src(bg, lock_bg_get());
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

    /* 天气卡片：左上角，图标 + 温度 + 城市/描述；数据由事件模块填充 */
    lv_obj_t *weather_box = lv_obj_create(scr);
    lv_obj_remove_style_all(weather_box);
    lv_obj_set_size(weather_box, 300, 100);
    lv_obj_align(weather_box, LV_ALIGN_TOP_LEFT, 40, 40);
    lv_obj_set_style_bg_color(weather_box, lv_color_hex(0x555555), 0);
    lv_obj_set_style_bg_opa(weather_box, LV_OPA_40, 0);
    lv_obj_set_style_radius(weather_box, 20, 0);
    lv_obj_set_style_pad_all(weather_box, 14, 0);
    lv_obj_set_style_pad_column(weather_box, 16, 0);
    lv_obj_clear_flag(weather_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(weather_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(weather_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *weather_icon = lv_img_create(weather_box);
    lv_img_set_src(weather_icon, &sunny);
    lv_obj_add_flag(weather_icon, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *weather_temp = lv_label_create(weather_box);
    lv_label_set_text(weather_temp, "--°C");
    lv_obj_set_style_text_font(weather_temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(weather_temp, lv_color_white(), 0);

    lv_obj_t *weather_col = lv_obj_create(weather_box);
    lv_obj_remove_style_all(weather_col);
    lv_obj_set_size(weather_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(weather_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(weather_col, 2, 0);
    lv_obj_clear_flag(weather_col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *weather_city = lv_label_create(weather_col);
    lv_label_set_text(weather_city, "从化");
    lv_obj_set_style_text_font(weather_city, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(weather_city, lv_color_white(), 0);

    lv_obj_t *weather_desc = lv_label_create(weather_col);
    lv_label_set_text(weather_desc, "");
    lv_obj_set_style_text_font(weather_desc, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(weather_desc, lv_color_hex(0xd0d4d8), 0);

    /* 解锁滑块：半透明毛玻璃槽 + 纯白旋钮 */
    lv_obj_t *slider = lv_slider_create(scr);
    lv_obj_set_size(slider, lv_pct(70), 56);
    lv_obj_align(slider, LV_ALIGN_BOTTOM_MID, 0, -56);
    /* 范围用 0~1000：1 个单位约 0.66px，旋钮动画才不会按 1% 一格格跳 */
    lv_slider_set_range(slider, 0, 1000);
    lv_slider_set_value(slider, 0, LV_ANIM_OFF);

    /* 滑槽（未滑动部分）：烟雾玻璃效果，深色半透明 + 细描边 */
    lv_obj_set_style_bg_color(slider, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_border_width(slider, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(slider, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_opa(slider, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_outline_width(slider, 0, LV_PART_MAIN);
    /* 槽下方一层很淡的投影，避免在明亮天空上“浮不起来” */
    lv_obj_set_style_shadow_width(slider, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(slider, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(slider, LV_OPA_20, LV_PART_MAIN);
    lv_obj_set_style_shadow_ofs_x(slider, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_ofs_y(slider, 4, LV_PART_MAIN);

    /* 已滑动部分（指示条）：白到暖白的轻微渐变，保持通透 */
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(slider, lv_color_hex(0xffe9dc), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(slider, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_40, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_outline_width(slider, 0, LV_PART_INDICATOR);

    /* 圆形旋钮（56 - 2*6 = 44px）：80% 白 + 柔和投影（光晕由事件模块做呼吸动画） */
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_80, LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_border_width(slider, 0, LV_PART_KNOB);
    lv_obj_set_style_outline_width(slider, 0, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(slider, 14, LV_PART_KNOB);
    lv_obj_set_style_shadow_spread(slider, 0, LV_PART_KNOB);
    lv_obj_set_style_shadow_ofs_x(slider, 0, LV_PART_KNOB);
    lv_obj_set_style_shadow_ofs_y(slider, 2, LV_PART_KNOB);
    lv_obj_set_style_shadow_color(slider, lv_color_black(), LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(slider, LV_OPA_30, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 6, LV_PART_KNOB);

    /* 槽内提示文字：拖动时由事件模块逐渐淡出 */
    lv_obj_t *hint_label = lv_label_create(slider);
    lv_label_set_text(hint_label, "滑动解锁  →");
    lv_obj_set_style_text_color(hint_label, lv_color_white(), 0);
    lv_obj_set_style_text_opa(hint_label, LV_OPA_90, 0);
    lv_obj_set_style_text_font(hint_label, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_letter_space(hint_label, 1, 0);
    lv_obj_align(hint_label, LV_ALIGN_CENTER, 20, 0);

    /* 控件都创建好了，绑定、事件注册和定时器都交给事件模块 */
    lock_screen_event_init(slider, hint_label, time_label, date_label,
                           weather_icon, weather_temp, weather_city, weather_desc,
                           on_unlock);

    lv_obj_add_event_cb(scr, lock_screen_deleted_cb, LV_EVENT_DELETE, NULL);

    /* auto_del：切走后自动释放旧屏幕（主页），避免反复锁屏/解锁泄漏 */
    lv_scr_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}
