/**
 * @file home_screen.c
 * @brief 主页面：圆角方形应用图标网格，支持点击
 */

#include "../include/home_screen.h"
#include "../include/lock_screen.h"

/*
 * 应用图标表：每一项就是主页上的一个 App。
 * - name   : 显示在图标下方的应用名
 * - symbol : 图标本体。这里用的是 LVGL 内置符号宏 LV_SYMBOL_xxx，
 *            它们的定义在 lvgl/src/font/lv_symbol_def.h 中，
 *            本质是 FontAwesome 字体的 UTF-8 编码字符串（形如 "\xEF\x80\x81"），
 *            由 lv_font_montserrat_xx 字体里的符号区段渲染成图标。
 *            想换图标：改这里的宏即可（可查 lv_symbol_def.h 里的全部 LV_SYMBOL_*）。
 * - color  : 图标方块的底色（0xRRGGBB）
 */
static const app_def_t s_apps[] = {
    {"Weather",  LV_SYMBOL_TINT,      0x29b6f6},
    {"Files",    LV_SYMBOL_DIRECTORY, 0x66bb6a},
    // {"Music",    LV_SYMBOL_AUDIO,     0xef5350},
    {"Photos",   LV_SYMBOL_IMAGE,     0xab47bc},
    // {"Settings", LV_SYMBOL_SETTINGS,  0x78909c},
    // {"Clock",    LV_SYMBOL_BELL,      0xffa726},
    // {"Games",    LV_SYMBOL_PLAY,      0x26a69a},
    // {"Video",    LV_SYMBOL_VIDEO,     0x5c6bc0},
    // {"Phone",    LV_SYMBOL_CALL,      0x26a69a},
};

#define APP_COUNT (sizeof(s_apps) / sizeof(s_apps[0]))

/* 创建一个应用图标（圆角方块 + 下方名称） */
static void create_app_icon(lv_obj_t *parent, const app_def_t *app)
{
    /* 一个竖向单元格，让方块和文字整体居中 */
    lv_obj_t *cell = lv_obj_create(parent);
    lv_obj_remove_style_all(cell);
    lv_obj_set_size(cell, 140, 170);
    // 给`cell` 打开 Flex 弹性布局 ，并把排列方向设为 纵向（column） ，所以它的两个子对象（图标按钮、应用名）会从上到下依次排开。
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    /*
    - 第 1 个`CENTER` —— 主轴对齐 。主轴是纵向，所以子对象整体在垂直方向居中，`cell` 高 170、内容约 140，多出来的 30px 上下平分。
    - 第 2 个`CENTER` —— 交叉轴对齐 。交叉轴是水平方向，让`btn` 和`label` 各自在水平方向居中。
    - 第 3 个`CENTER` —— 轨道（track）交叉轴对齐 。多行/多列时，控制每条轨道在交叉轴上的对齐；这里是单列单轨道，所以基本看不出差别。
    */
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(cell, 10, 0);

    /* 圆角方形按钮作为 App 图标 */
    lv_obj_t *btn = lv_btn_create(cell);
    lv_obj_set_size(btn, 110, 110);
    lv_obj_set_style_radius(btn, 26, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    /*
     * 同色发光效果：
     * 普通投影是“偏移 + 小宽度”；发光则相反——偏移归零、宽度加大、透明度抬高，
     * 阴影就会从图标四周均匀晕开，形成和图标同色的光晕。
     */
    lv_obj_set_style_shadow_width(btn, 30, 0);       /* 光晕扩散范围，越大越“散” */
    lv_obj_set_style_shadow_spread(btn, 2, 0);       /* 向外膨胀，让光晕更实一点 */
    lv_obj_set_style_shadow_ofs_x(btn, 0, 0);        /* 水平偏移归零，才能四周均匀发光 */
    lv_obj_set_style_shadow_ofs_y(btn, 0, 0);        /* 垂直偏移归零 */
    lv_obj_set_style_shadow_opa(btn, LV_OPA_60, 0);  /* 光晕浓度，太高会糊成一团 */
    lv_obj_set_style_shadow_color(btn, lv_color_hex(app->color), 0); /* 与图标本体同色 */

    /*
     * 图标符号：app->symbol 是 LV_SYMBOL_xxx（定义在 lvgl/src/font/lv_symbol_def.h），
     * 这里用 label 显示这些符号字符，配合 montserrat_24 字体里的符号区段渲染成图标。
     * 若要换成自己的图片图标，可改为 lv_img_create + lv_img_set_src(图片资源)。
     */
    lv_obj_t *icon = lv_label_create(btn);
    lv_label_set_text(icon, app->symbol);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(icon, lv_color_white(), 0);
    lv_obj_center(icon);

    /* 应用名称 */
    lv_obj_t *label = lv_label_create(cell);
    lv_label_set_text(label, app->name);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xd0d4d8), 0);

    /* user_data 直接传应用定义的指针，回调里要用的名字/颜色都能取到 */
    lv_obj_add_event_cb(btn, home_screen_app_clicked_cb, LV_EVENT_CLICKED, (void *)app);
}

/* 右上角“Lock”按钮：回到锁屏，解锁后仍回到主页 */
static void lock_btn_clicked_cb(lv_event_t *e)
{
    (void)e;
    lock_screen_show(home_screen_show);
}

void home_screen_show(void)
{
    /* 重建主页时清掉可能残留的转场状态 */
    home_screen_event_reset();

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f1115), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部标题 */
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "All Apps");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 40, 30);

    /*
     * 右上角锁屏按钮：
     * 标题在左上、网格从 y≈110 才开始，右上角是空的，放在这里不遮挡图标，
     * 也符合“锁屏/电源”类全局操作通常靠角落的直觉。
     */
    lv_obj_t *lock_btn = lv_btn_create(scr);
    lv_obj_set_size(lock_btn, 116, 44);
    lv_obj_align(lock_btn, LV_ALIGN_TOP_RIGHT, -40, 26);
    lv_obj_set_style_radius(lock_btn, 22, 0);
    lv_obj_set_style_bg_color(lock_btn, lv_color_hex(0x232a33), 0);
    lv_obj_set_style_bg_opa(lock_btn, LV_OPA_COVER, 0);
    /* 按下时略微提亮，给出反馈 */
    lv_obj_set_style_bg_color(lock_btn, lv_color_hex(0x333c48), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(lock_btn, 0, 0);
    lv_obj_add_event_cb(lock_btn, lock_btn_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lock_text = lv_label_create(lock_btn);
    lv_label_set_text(lock_text, "Lock");
    lv_obj_set_style_text_font(lock_text, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lock_text, lv_color_hex(0xe6e8ea), 0);
    lv_obj_center(lock_text);

    /* 图标网格容器（固定 4 列宽度，保证每行 4 个） */
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    // `lv_pct(80)` 就是 "父对象内容区的 80%" ，是 LVGL 里表示百分比的写法。
    lv_obj_set_size(grid, 4 * 140 + 3 * 10, lv_pct(80));
    lv_obj_align(grid, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(grid, 10, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);

    uint32_t i;
    for(i = 0; i < APP_COUNT; i++) {
        create_app_icon(grid, &s_apps[i]);
    }

    /* auto_del：解锁进来后自动释放已不可见的锁屏，避免屏幕和定时器堆积 */
    lv_scr_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}
