/**
 * @file chat_page.c
 * @brief 聊天页布局：顶栏 + 房间列表 + 消息区 + 登录/发送/成员弹层
 *
 * 本文件只负责创建控件；事件、定时刷新、键盘联动都在 chat_page_event.c。
 */

#include "../include/chat_page.h"
#include "../include/chat_service.h"
#include "../include/ui_fonts.h"
#include "lv_chinese_ime/lv_chinese_ime.h"

#include <string.h>

#define HEADER_H 72

#define PAGE_BG  0x0f1115
#define CARD_BG  0x1b1f26
#define FIELD_BG 0x232830
#define MUTED    0x9aa0a6

/* ------------------------------ 小工具 ------------------------------ */

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int w, int h, int pad)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 16, 0);
    lv_obj_set_style_pad_all(o, pad, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int w, int h,
                             uint32_t bg, const lv_font_t *font)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);

    lv_obj_t *label = make_label(btn, text, font, 0xffffff);
    lv_obj_center(label);

    return btn;
}

static lv_obj_t *make_textarea(lv_obj_t *parent, const char *placeholder, int w, int h)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, w, h);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);

    /* 触摸/鼠标点一下就能获得焦点，事件模块靠 LV_EVENT_FOCUSED 呼出键盘 */
    lv_obj_add_flag(ta, LV_OBJ_FLAG_CLICK_FOCUSABLE);

    lv_obj_set_style_bg_color(ta, lv_color_hex(FIELD_BG), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ta, 0, 0);
    lv_obj_set_style_radius(ta, 10, 0);
    lv_obj_set_style_pad_left(ta, 12, 0);
    lv_obj_set_style_pad_right(ta, 12, 0);
    lv_obj_set_style_text_color(ta, lv_color_white(), 0);
    lv_obj_set_style_text_font(ta, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(MUTED), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(ta, &SourceHanSansCN_Medium_14, LV_PART_TEXTAREA_PLACEHOLDER);

    return ta;
}

static lv_obj_t *make_overlay(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(o, 0, 0);
    lv_obj_set_style_bg_color(o, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_70, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);

    return o;
}

/* ------------------------------ 顶栏 ------------------------------ */

static void create_header(lv_obj_t *scr, const app_def_t *app, chat_page_ui_t *ui)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, lv_pct(100), HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *back = lv_btn_create(bar);
    lv_obj_set_size(back, 56, 56);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(back, 0, 0);

    lv_obj_t *arrow = make_label(back, LV_SYMBOL_LEFT, &lv_font_montserrat_24, 0xffffff);
    lv_obj_center(arrow);

    lv_obj_t *title = make_label(bar, app->name, &SourceHanSansCN_Medium_24, 0xffffff);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    lv_obj_t *dot = lv_obj_create(bar);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 10, 10);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0xe74c3c), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_align(dot, LV_ALIGN_LEFT_MID, 196, 0);

    lv_obj_t *status = make_label(bar, "未连接", &SourceHanSansCN_Medium_14, 0xffffff);
    lv_obj_align(status, LV_ALIGN_LEFT_MID, 214, 0);

    lv_obj_t *nick = make_label(bar, "未登录", &SourceHanSansCN_Medium_14, 0xffffff);
    lv_obj_align(nick, LV_ALIGN_RIGHT_MID, -24, 0);

    ui->back_btn = back;
    ui->status_dot = dot;
    ui->status_label = status;
    ui->nick_label = nick;
}

/* ------------------------------ 左栏：房间 ------------------------------ */

static void create_left(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *left = make_card(scr, 16, 88, 280, 496, 12);

    lv_obj_t *tabs = lv_obj_create(left);
    lv_obj_remove_style_all(tabs);
    lv_obj_set_size(tabs, 256, 40);
    lv_obj_set_pos(tabs, 0, 0);
    lv_obj_clear_flag(tabs, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(tabs, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tabs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tabs, 8, 0);

    ui->tab_private = make_button(tabs, "私聊", 124, 40, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->tab_group = make_button(tabs, "群聊", 124, 40, FIELD_BG, &SourceHanSansCN_Medium_14);

    lv_obj_t *list = lv_obj_create(left);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 256, 368);
    lv_obj_set_pos(list, 0, 52);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    ui->room_list = list;

    /* 底部：刷新房间 + 创建房间 */
    lv_obj_t *bottom = lv_obj_create(left);
    lv_obj_remove_style_all(bottom);
    lv_obj_set_size(bottom, 256, 44);
    lv_obj_set_pos(bottom, 0, 428);
    lv_obj_clear_flag(bottom, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bottom, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bottom, 8, 0);

    lv_obj_t *refresh = make_button(bottom, LV_SYMBOL_REFRESH, 44, 44, FIELD_BG,
                                    &lv_font_montserrat_24);

    ui->create_btn = make_button(bottom, "新建会话", 204, 44, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->refresh_btn = refresh;
}

/* ------------------------------ 右栏：消息 ------------------------------ */

static void create_right(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *right = make_card(scr, 308, 88, 700, 496, 16);

    lv_obj_t *head = lv_obj_create(right);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, 668, 40);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 8, 0);

    lv_obj_t *room_title = make_label(head, "未选择房间", &SourceHanSansCN_Medium_16, 0xffffff);
    lv_obj_set_width(room_title, 0);
    lv_obj_set_flex_grow(room_title, 1);
    lv_label_set_long_mode(room_title, LV_LABEL_LONG_DOT);

    ui->members_btn = make_button(head, "拉取其他成员", 84, 36, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->group_btn = make_button(head, "群聊", 72, 36, FIELD_BG, &SourceHanSansCN_Medium_14);
    lv_obj_add_flag(ui->group_btn, LV_OBJ_FLAG_HIDDEN);
    ui->logout_btn = make_button(head, "退出登录", 72, 36, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->room_title = room_title;

    lv_obj_t *list = lv_obj_create(right);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 668, 348);
    lv_obj_set_pos(list, 0, 52);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 10, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    ui->msg_list = list;

    lv_obj_t *compose = lv_btn_create(right);
    lv_obj_remove_style_all(compose);
    lv_obj_set_size(compose, 668, 52);
    lv_obj_set_pos(compose, 0, 412);
    lv_obj_set_style_bg_color(compose, lv_color_hex(FIELD_BG), 0);
    lv_obj_set_style_bg_opa(compose, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(compose, 14, 0);
    lv_obj_set_style_bg_color(compose, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(compose, LV_OPA_10, LV_STATE_PRESSED);

    lv_obj_t *hint = make_label(compose, "说点什么...", &SourceHanSansCN_Medium_14, MUTED);
    lv_obj_align(hint, LV_ALIGN_LEFT_MID, 16, 0);

    ui->compose_btn = compose;
}

/* ------------------------------ 登录层 ------------------------------ */

static void create_login_overlay(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);
    /*
     * 登录层只压暗页面、不拦截空白区域的点击：
     * 未登录时也要能点到左侧置顶的“大肥鱼-ai”，
     * 卡片和输入框本身仍然可以正常操作。
     */
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    /* 高度随内容自适应：注册模式多一个昵称框，登录模式自动收窄 */
    lv_obj_set_size(card, 440, LV_SIZE_CONTENT);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    ui->login_title = make_label(card, "登录聊天室", &SourceHanSansCN_Medium_24, 0xffffff);

    ui->login_user = make_textarea(card, "用户名", 400, 40);
    lv_textarea_set_max_length(ui->login_user, CHAT_USERNAME_MAX - 1);

    ui->login_pass = make_textarea(card, "密码", 400, 40);
    lv_textarea_set_max_length(ui->login_pass, CHAT_PASSWORD_MAX - 1);
    lv_textarea_set_password_mode(ui->login_pass, true);

    ui->login_nick = make_textarea(card, "昵称", 400, 40);
    lv_textarea_set_max_length(ui->login_nick, CHAT_NICKNAME_MAX - 1);
    lv_obj_add_flag(ui->login_nick, LV_OBJ_FLAG_HIDDEN);

    ui->login_status = make_label(card, "", &SourceHanSansCN_Medium_16, MUTED);
    lv_obj_set_width(ui->login_status, 400);
    lv_obj_set_height(ui->login_status, 26);
    lv_label_set_long_mode(ui->login_status, LV_LABEL_LONG_DOT);
    /* 没有提示文字时不占布局高度，按钮紧跟在输入框下方 */
    lv_obj_add_flag(ui->login_status, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 400, 44);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);

    ui->login_submit = make_button(row, "登录", 195, 44, 0x26c6da, &SourceHanSansCN_Medium_14);
    ui->login_switch = make_button(row, "新用户注册", 195, 44, FIELD_BG, &SourceHanSansCN_Medium_14);

    ui->login_overlay = overlay;
    ui->login_card = card;
}

/* ------------------------------ 发送层 ------------------------------ */

static void create_compose_overlay(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 1000, 150);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    ui->compose_input = make_textarea(card, "输入消息内容", 968, 48);
    lv_textarea_set_max_length(ui->compose_input, 200);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 968, 44);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);

    ui->compose_cancel = make_button(row, "取消", 110, 44, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->compose_send = make_button(row, "发送", 110, 44, 0x26c6da, &SourceHanSansCN_Medium_14);

    ui->compose_overlay = overlay;
}

/* ------------------------------ 成员层 ------------------------------ */

static void create_member_overlay(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(overlay);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 420, 450);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, 18, 0);
    lv_obj_set_style_pad_all(panel, 20, 0);
    lv_obj_set_style_pad_row(panel, 10, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *head = lv_obj_create(panel);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, 380, 40);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *title = make_label(head, "房间成员", &SourceHanSansCN_Medium_24, 0xffffff);
    lv_obj_set_flex_grow(title, 1);

    lv_obj_t *close = lv_btn_create(head);
    lv_obj_set_size(close, 40, 40);
    lv_obj_set_style_bg_opa(close, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(close, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(close, 0, 0);
    lv_obj_t *close_icon = make_label(close, LV_SYMBOL_CLOSE, &lv_font_montserrat_24, 0xffffff);
    lv_obj_center(close_icon);

    lv_obj_t *list = lv_obj_create(panel);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 380, 360);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    ui->member_overlay = overlay;
    ui->member_title = title;
    ui->member_close = close;
    ui->member_list = list;
}

/* ------------------------------ 新建会话层 ------------------------------ */

static void create_create_overlay(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 560, 344);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    make_label(card, "新建会话", &SourceHanSansCN_Medium_24, 0xffffff);

    /* 会话类型：私聊 / 群聊 */
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 520, 40);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);

    ui->create_private_btn = make_button(row, "私聊", 255, 40, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->create_group_btn = make_button(row, "群聊", 255, 40, 0x26c6da, &SourceHanSansCN_Medium_14);

    /* 群聊：房间名 */
    ui->create_input = make_textarea(card, "群聊名称", 520, 48);
    lv_textarea_set_max_length(ui->create_input, 63);

    /* 私聊：选择聊天对象 */
    lv_obj_t *peers = lv_obj_create(card);
    lv_obj_remove_style_all(peers);
    lv_obj_set_size(peers, 520, 148);
    lv_obj_set_style_pad_all(peers, 0, 0);
    lv_obj_set_style_pad_row(peers, 6, 0);
    lv_obj_set_flex_flow(peers, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(peers, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(peers, LV_DIR_VER);
    lv_obj_add_flag(peers, LV_OBJ_FLAG_HIDDEN);
    ui->create_peer_list = peers;

    ui->create_status = make_label(card, "", &SourceHanSansCN_Medium_16, MUTED);
    lv_obj_set_width(ui->create_status, 520);
    lv_obj_set_height(ui->create_status, 26);
    lv_label_set_long_mode(ui->create_status, LV_LABEL_LONG_DOT);

    lv_obj_t *btnrow = lv_obj_create(card);
    lv_obj_remove_style_all(btnrow);
    lv_obj_set_size(btnrow, 520, 44);
    lv_obj_clear_flag(btnrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(btnrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btnrow, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(btnrow, 10, 0);

    ui->create_cancel = make_button(btnrow, "取消", 110, 44, FIELD_BG, &SourceHanSansCN_Medium_14);
    ui->create_submit = make_button(btnrow, "创建", 110, 44, 0x26c6da, &SourceHanSansCN_Medium_14);

    ui->create_overlay = overlay;
}

/* ------------------------------ 键盘 / 提示 ------------------------------ */

static void create_keyboard_and_toast(lv_obj_t *scr, chat_page_ui_t *ui)
{
    lv_obj_t *toast = lv_obj_create(scr);
    lv_obj_remove_style_all(toast);
    lv_obj_set_size(toast, 380, 44);
    lv_obj_align(toast, LV_ALIGN_TOP_MID, 0, 240);
    lv_obj_set_style_bg_color(toast, lv_color_hex(0x8e2f2f), 0);
    lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(toast, 10, 0);
    lv_obj_set_style_pad_all(toast, 0, 0);
    lv_obj_clear_flag(toast, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *toast_label = make_label(toast, "", &SourceHanSansCN_Medium_16, 0xffffff);
    lv_obj_set_width(toast_label, 340);
    lv_label_set_long_mode(toast_label, LV_LABEL_LONG_DOT);
    lv_obj_center(toast_label);

    lv_obj_t *kb = lv_chinese_ime_create(scr);
    lv_obj_set_size(kb, 1024, 240);
    /*
     * 键盘构造时自带“底部居中 + 偏移”的对齐，
     * 这里只改尺寸再重新对齐；不要再调 lv_obj_set_pos，
     * 否则偏移会叠加到对齐结果上，键盘会被推到屏幕外。
     */
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);

    /*
     * 候选字条：插件创建时按键盘当时的坐标对齐，
     * 键盘上面改了尺寸和对齐，这里必须重新贴着键盘顶部摆放。
     */
    lv_obj_t *ime_panel = lv_chinese_ime_get_panel();
    if(ime_panel != NULL) {
        lv_obj_align_to(ime_panel, kb, LV_ALIGN_OUT_TOP_MID, 0, 0);
        lv_obj_set_style_bg_color(ime_panel, lv_color_hex(CARD_BG), 0);
        lv_obj_set_style_bg_opa(ime_panel, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ime_panel, 0, 0);
        lv_obj_set_style_radius(ime_panel, 0, 0);
        /* 深色页面必须显式给候选字白色，否则会继承浅色主题的深灰字 */
        lv_obj_set_style_text_color(ime_panel, lv_color_white(), 0);
    }
    /* 候选字和输入框必须使用同一份中文字体，16px 已覆盖内置词库全部候选用字 */
    lv_chinese_ime_set_text_font(&SourceHanSansCN_Medium_16, 0);

    ui->toast = toast;
    ui->toast_label = toast_label;
    ui->keyboard = kb;
}

/* ------------------------------ 入口 ------------------------------ */

lv_obj_t *chat_page_create(const app_def_t *app)
{
    chat_page_ui_t ui;
    memset(&ui, 0, sizeof(ui));
    ui.accent = app->color;

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(PAGE_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui.screen = scr;

    create_header(scr, app, &ui);
    create_left(scr, &ui);
    create_right(scr, &ui);
    create_login_overlay(scr, &ui);
    create_compose_overlay(scr, &ui);
    create_member_overlay(scr, &ui);
    create_create_overlay(scr, &ui);
    create_keyboard_and_toast(scr, &ui);

    chat_page_event_init(&ui);

    return scr;
}
