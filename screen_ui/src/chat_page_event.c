/**
 * @file chat_page_event.c
 * @brief 聊天页事件：登录/注册、房间切换、消息渲染、成员弹层与键盘联动
 *
 * 刷新策略：
 *   - 每 400ms 检查 chat_service 的版本号，有变化才拷贝快照并重建对应区域；
 *   - 每 2s 触发一次历史轮询（服务端没有推送）；
 *   - 只有列表内容真的变化时才重建，避免消息区每 2 秒闪一次。
 */

#include "../include/chat_page.h"
#include "../include/chat_service.h"
#include "../include/ui_fonts.h"
#include "lv_chinese_ime/lv_chinese_ime.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MUTED    0x9aa0a6
#define FIELD_BG 0x232830

/* 动态文字按 8px 半角列宽换行：中文占 2 列，最多 52 列（约 416px） */
#define WRAP_COLS 52

static chat_page_ui_t     s_ui;
static lv_timer_t        *s_sync_timer;
static lv_timer_t        *s_poll_timer;
static lv_timer_t        *s_toast_timer;

static chat_snapshot_t    s_cur;
static chat_snapshot_t    s_prev;
static unsigned           s_seen_version;
static unsigned           s_seen_error_seq;

static int s_tab_private;        /* 1 私聊标签，0 群聊标签 */
static int s_reg_mode;           /* 登录层当前是注册模式 */
static int s_room_dirty = 1;
static int s_members_open;
static int s_last_logged_in;
static int s_create_private;     /* 新建会话层：1 私聊，0 群聊 */
static int s_create_open;        /* 新建会话层是否展开 */
static int s_login_forced;       /* 未登录时手动要求显示登录层 */
static unsigned long long s_users_request_room;  /* 已请求过用户列表的房间 */

static void room_clicked_cb(lv_event_t *e);
static void member_clicked_cb(lv_event_t *e);
static void ai_clicked_cb(lv_event_t *e);
static void show_toast(const char *text);
static int can_invite_current_room(void);
static void update_tabs(void);

/* 当前是否停在置顶的内置 AI 会话上 */
static int ai_chat_active(void)
{
    return s_cur.chat_mode == CHAT_MODE_PRIVATE && s_cur.peer_id == CHAT_AI_PEER_ID;
}

/* ------------------------------ 文本工具 ------------------------------ */

static void wrap_text(char *dst, size_t cap, const char *src)
{
    size_t di = 0;
    int    cols = 0;

    if(dst == NULL || cap == 0) {
        return;
    }
    if(src == NULL) {
        dst[0] = '\0';
        return;
    }

    for(const unsigned char *p = (const unsigned char *)src; *p != '\0'; ) {
        int len;
        int w;
        if(*p < 0x80) {
            len = 1;
            w = 1;
        } else if((*p & 0xE0) == 0xC0) {
            len = 2;
            w = 2;
        } else if((*p & 0xF0) == 0xE0) {
            len = 3;
            w = 2;
        } else {
            len = 4;
            w = 2;
        }

        if(cols + w > WRAP_COLS && cols > 0) {
            if(di + 1 < cap) {
                dst[di++] = '\n';
            }
            cols = 0;
        }

        int truncated = 0;
        for(int i = 0; i < len; i++) {
            if(p[i] == '\0') {
                truncated = 1;
                break;
            }
            if(di + 1 < cap) {
                dst[di++] = (char)p[i];
            }
        }
        cols += w;

        if(truncated) {
            break;
        }
        p += len;
    }

    dst[di] = '\0';
}

/* 2026-11-24T14:38:35.605000 -> 14:38 */
static void format_time(const char *t, char *out, size_t cap)
{
    if(t != NULL && strlen(t) >= 16 && t[10] == 'T') {
        snprintf(out, cap, "%.5s", t + 11);
    } else if(t != NULL) {
        size_t n = strlen(t);
        if(n > cap - 1) {
            n = cap - 1;
        }
        memcpy(out, t, n);
        out[n] = '\0';
    } else {
        out[0] = '\0';
    }
}

static const char *sender_name(unsigned long long id)
{
    static char buf[40];

    if(id == s_cur.my_id && s_cur.nickname[0] != '\0') {
        return s_cur.nickname;
    }
    for(unsigned i = 0; i < s_cur.member_count; i++) {
        if(s_cur.members[i].id == id && s_cur.members[i].nickname[0] != '\0') {
            return s_cur.members[i].nickname;
        }
    }

    snprintf(buf, sizeof(buf), "用户%llu", id);
    return buf;
}

static const char *role_text(int role)
{
    if(role == 2) {
        return "群主";
    }
    if(role == 1) {
        return "管理员";
    }
    return "成员";
}

/* ------------------------------ 弹层 / 键盘 ------------------------------ */

/*
 * 只给需要中文内容的输入框开启候选：聊天消息、群聊名称、注册昵称。
 * 用户名和密码保持纯英文，避免中文候选污染账号或密码。
 */
static int ta_supports_chinese(lv_obj_t *ta)
{
    return ta == s_ui.compose_input || ta == s_ui.create_input || ta == s_ui.login_nick;
}

static void show_keyboard(lv_obj_t *ta)
{
    if(s_ui.keyboard == NULL || ta == NULL) {
        return;
    }

    /*
     * 每次聚焦输入框都重置拼音，避免上一个输入框的拼音残留后删错字符；
     * 但重复点击同一个输入框（比如调整光标）时保留候选，避免白打的拼音被丢掉。
     */
    lv_obj_t *cur_ta = lv_keyboard_get_textarea(s_ui.keyboard);
    lv_chinese_ime_set_enabled(ta_supports_chinese(ta));
    if(cur_ta != ta) {
        lv_chinese_ime_reset();
    }

    lv_keyboard_set_textarea(s_ui.keyboard, ta);
    lv_obj_clear_flag(s_ui.keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.keyboard);

    /* 候选条独立于键盘，重新提到最上层，避免被键盘或遮罩压住 */
    lv_obj_t *panel = lv_chinese_ime_get_panel();
    if(panel != NULL) {
        lv_obj_move_foreground(panel);
    }
}

static void hide_keyboard(void)
{
    if(s_ui.keyboard == NULL) {
        return;
    }

    /* 收起键盘时同时清空拼音和候选条，防止下次打开残留 */
    lv_chinese_ime_reset();

    lv_keyboard_set_textarea(s_ui.keyboard, NULL);
    lv_obj_add_flag(s_ui.keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void set_button_text(lv_obj_t *btn, const char *text)
{
    if(btn == NULL) {
        return;
    }

    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if(label != NULL) {
        lv_label_set_text(label, text);
    }
}

static void set_login_status(const char *text, int is_error)
{
    if(s_ui.login_status == NULL) {
        return;
    }

    int has_text = (text != NULL && text[0] != '\0');

    lv_label_set_text(s_ui.login_status, text != NULL ? text : "");
    lv_obj_set_style_text_color(s_ui.login_status,
                                lv_color_hex(is_error ? 0xe74c3c : MUTED), 0);

    /* 空提示不占高度，避免输入框和按钮之间多出一行空白 */
    if(has_text) {
        lv_obj_clear_flag(s_ui.login_status, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.login_status, LV_OBJ_FLAG_HIDDEN);
    }
    if(s_ui.login_card != NULL) {
        lv_obj_update_layout(s_ui.login_card);
    }
}

static void update_login_mode(void)
{
    if(s_reg_mode) {
        lv_label_set_text(s_ui.login_title, "注册新用户");
        set_button_text(s_ui.login_submit, "注册");
        set_button_text(s_ui.login_switch, "已有用户登录");
        lv_obj_clear_flag(s_ui.login_nick, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(s_ui.login_title, "登录聊天室");
        set_button_text(s_ui.login_submit, "登录");
        set_button_text(s_ui.login_switch, "新用户注册");
        lv_obj_add_flag(s_ui.login_nick, LV_OBJ_FLAG_HIDDEN);
    }
    /* 卡片高度是 SIZE_CONTENT，切换模式后立即重排，避免底部残留空白 */
    if(s_ui.login_overlay != NULL) {
        lv_obj_update_layout(s_ui.login_overlay);
    }
    set_login_status("", 0);
}

static void open_compose(void)
{
    int ai = ai_chat_active();

    /* AI 会话是本地功能，未登录也允许发送 */
    if(!s_cur.logged_in && !ai) {
        return;
    }
    /* 私聊只要选中了对方就能发，不要求先有群聊房间 */
    if(s_cur.chat_mode == CHAT_MODE_PRIVATE) {
        if(s_cur.peer_id == 0) {
            return;
        }
    } else if(s_cur.selected_room == 0) {
        show_toast("请先选择左侧房间");
        return;
    }

    lv_textarea_set_text(s_ui.compose_input, "");
    lv_obj_clear_flag(s_ui.compose_overlay, LV_OBJ_FLAG_HIDDEN);
    show_keyboard(s_ui.compose_input);
}

static void close_compose(void)
{
    lv_obj_add_flag(s_ui.compose_overlay, LV_OBJ_FLAG_HIDDEN);
    hide_keyboard();
}

/* ------------------------------ 新建会话层 ------------------------------ */

static void update_create_mode(void)
{
    lv_obj_t *pri = lv_obj_get_child(s_ui.create_private_btn, 0);
    lv_obj_t *grp = lv_obj_get_child(s_ui.create_group_btn, 0);

    lv_obj_set_style_bg_color(s_ui.create_private_btn,
                              lv_color_hex(s_create_private ? s_ui.accent : FIELD_BG), 0);
    lv_obj_set_style_bg_color(s_ui.create_group_btn,
                              lv_color_hex(s_create_private ? FIELD_BG : s_ui.accent), 0);

    if(pri != NULL) {
        lv_obj_set_style_text_color(pri, lv_color_white(), 0);
    }
    if(grp != NULL) {
        lv_obj_set_style_text_color(grp, lv_color_white(), 0);
    }

    /* 私聊只选联系人，群聊才需要名字和创建按钮 */
    if(s_create_private) {
        lv_obj_add_flag(s_ui.create_input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.create_status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.create_submit, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.create_peer_list, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_ui.create_input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.create_status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.create_submit, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.create_peer_list, LV_OBJ_FLAG_HIDDEN);
    }
}

static void open_create_overlay(void)
{
    if(!s_cur.logged_in) {
        return;
    }

    hide_keyboard();
    lv_textarea_set_text(s_ui.create_input, "");
    lv_label_set_text(s_ui.create_status, "");
    lv_obj_set_style_text_color(s_ui.create_status, lv_color_hex(MUTED), 0);

    s_create_private = 0;
    s_create_open = 1;
    update_create_mode();

    lv_obj_clear_flag(s_ui.create_overlay, LV_OBJ_FLAG_HIDDEN);
    show_keyboard(s_ui.create_input);
}

static void close_create_overlay(void)
{
    s_create_open = 0;
    lv_obj_add_flag(s_ui.create_overlay, LV_OBJ_FLAG_HIDDEN);
    hide_keyboard();
}

/* ------------------------------ 提示 ------------------------------ */

static void toast_hide_cb(lv_timer_t *t)
{
    (void)t;
    s_toast_timer = NULL;
    if(s_ui.toast != NULL) {
        lv_obj_add_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_toast(const char *text)
{
    if(s_ui.toast == NULL || s_ui.toast_label == NULL || text == NULL) {
        return;
    }

    lv_label_set_text(s_ui.toast_label, text);
    lv_obj_clear_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.toast);

    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }

    s_toast_timer = lv_timer_create(toast_hide_cb, 3000, NULL);
    lv_timer_set_repeat_count(s_toast_timer, 1);
}

/* ------------------------------ 列表渲染 ------------------------------ */

static void add_empty_hint(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x6b727b), 0);
    lv_obj_set_width(label, lv_pct(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(label, 24, 0);
}

static void add_room_row(const chat_room_t *room)
{
    int selected = (s_cur.chat_mode == CHAT_MODE_GROUP && room->id == s_cur.selected_room);

    lv_obj_t *row = lv_obj_create(s_ui.room_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 58);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(s_ui.accent), 0);
    lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_set_style_pad_top(row, 8, 0);
    lv_obj_set_style_pad_bottom(row, 8, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, room->name[0] != '\0' ? room->name : "(未命名)");
    lv_obj_set_width(name, 232);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(name, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(room->joined ? 0xffffff : 0x8d939b), 0);

    char sub[96];
    const char *kind = room->is_public ? "公开" : "私密";
    if(room->owner_id == s_cur.my_id && s_cur.my_id != 0) {
        snprintf(sub, sizeof(sub), "%s · 我创建的", kind);
    } else {
        snprintf(sub, sizeof(sub), "%s", kind);
    }
    if(!room->joined) {
        size_t used = strlen(sub);
        if(used + 16 < sizeof(sub)) {
            strcat(sub, " · 点此加入");
        }
    }

    lv_obj_t *info = lv_label_create(row);
    lv_label_set_text(info, sub);
    lv_obj_set_style_text_font(info, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(info, lv_color_hex(room->joined ? MUTED : 0xd19a3a), 0);

    lv_obj_set_user_data(row, (void *)(uintptr_t)room->id);
    lv_obj_add_event_cb(row, room_clicked_cb, LV_EVENT_CLICKED, NULL);
}

static void conv_clicked_cb(lv_event_t *e)
{
    unsigned long long id =
        (unsigned long long)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(e));

    for(unsigned i = 0; i < s_cur.conv_count; i++) {
        if(s_cur.convs[i].id == id) {
            const char *name = s_cur.convs[i].nickname[0] != '\0'
                                   ? s_cur.convs[i].nickname
                                   : s_cur.convs[i].username;
            chat_service_open_private(id, name);
            return;
        }
    }
}

/* 私聊会话行：昵称 + 最后一条消息 + 时间 */
static void add_conv_row(const chat_conv_t *conv)
{
    int selected = (s_cur.chat_mode == CHAT_MODE_PRIVATE && conv->id == s_cur.peer_id);

    lv_obj_t *row = lv_obj_create(s_ui.room_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 58);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(s_ui.accent), 0);
    lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_set_style_pad_top(row, 8, 0);
    lv_obj_set_style_pad_bottom(row, 8, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 180, 44);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    /* 容器默认可点击，会挡住整行的点击事件；清掉后点昵称区域也能打开会话 */
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *nick = lv_label_create(box);
    lv_label_set_text(nick, conv->nickname[0] != '\0' ? conv->nickname : conv->username);
    lv_obj_set_width(nick, 180);
    /* 固定单行高度，超出部分由 LONG_DOT 显示省略号；否则长昵称会向上撑出卡片 */
    lv_obj_set_height(nick, lv_font_get_line_height(&SourceHanSansCN_Medium_16));
    lv_label_set_long_mode(nick, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(nick, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(nick, lv_color_white(), 0);

    lv_obj_t *preview = lv_label_create(box);
    lv_label_set_text(preview, conv->last_text);
    lv_obj_set_width(preview, 180);
    /* 长消息只显示一行，避免换行后把昵称和消息挤成两块 */
    lv_obj_set_height(preview, lv_font_get_line_height(&SourceHanSansCN_Medium_14));
    lv_label_set_long_mode(preview, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(preview, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(preview, lv_color_hex(MUTED), 0);

    char when[16];
    format_time(conv->last_time, when, sizeof(when));
    lv_obj_t *time_label = lv_label_create(row);
    lv_label_set_text(time_label, when);
    lv_obj_set_style_text_font(time_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(time_label, lv_color_hex(MUTED), 0);

    lv_obj_set_user_data(row, (void *)(uintptr_t)conv->id);
    lv_obj_add_event_cb(row, conv_clicked_cb, LV_EVENT_CLICKED, NULL);
}

/* 置顶的内置 AI 会话：样式沿用私聊行，名字用蓝色区分 */
static void add_ai_row(void)
{
    int selected = ai_chat_active();

    lv_obj_t *row = lv_obj_create(s_ui.room_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 58);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(s_ui.accent), 0);
    lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_set_style_pad_top(row, 8, 0);
    lv_obj_set_style_pad_bottom(row, 8, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 180, 44);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *nick = lv_label_create(box);
    lv_label_set_text(nick, CHAT_AI_NAME);
    lv_obj_set_width(nick, 180);
    lv_obj_set_height(nick, lv_font_get_line_height(&SourceHanSansCN_Medium_16));
    lv_label_set_long_mode(nick, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(nick, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(nick, lv_color_hex(0x42a5f5), 0);

    lv_obj_t *preview = lv_label_create(box);
    lv_label_set_text(preview, "AI 助手 · 始终置顶");
    lv_obj_set_width(preview, 180);
    lv_obj_set_height(preview, lv_font_get_line_height(&SourceHanSansCN_Medium_14));
    lv_label_set_long_mode(preview, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(preview, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(preview, lv_color_hex(MUTED), 0);

    lv_obj_t *time_label = lv_label_create(row);
    lv_label_set_text(time_label, "置顶");
    lv_obj_set_style_text_font(time_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(time_label, lv_color_hex(0x42a5f5), 0);

    lv_obj_add_event_cb(row, ai_clicked_cb, LV_EVENT_CLICKED, NULL);
}

static void rebuild_left_list(void)
{
    lv_obj_clean(s_ui.room_list);

    if(s_tab_private) {
        /* AI 会话固定在第一位，不受服务端会话列表影响 */
        add_ai_row();
        for(unsigned i = 0; i < s_cur.conv_count; i++) {
            add_conv_row(&s_cur.convs[i]);
        }
        return;
    }

    if(s_cur.room_count == 0) {
        add_empty_hint(s_ui.room_list, "暂无房间");
        return;
    }
    for(unsigned i = 0; i < s_cur.room_count; i++) {
        add_room_row(&s_cur.rooms[i]);
    }
}

static void add_msg_row(const chat_msg_t *msg)
{
    int ai_mode = ai_chat_active();
    /* AI 会话里自己发的消息统一记为 sender 0，不依赖登录状态 */
    int own = ai_mode ? (msg->sender_id != CHAT_AI_PEER_ID)
                      : (msg->sender_id == s_cur.my_id);
    const char *who = ai_mode ? (own ? "我" : CHAT_AI_NAME)
                              : sender_name(msg->sender_id);

    lv_obj_t *row = lv_obj_create(s_ui.msg_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                          own ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          own ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_row(row, 4, 0);

    char when[16];
    format_time(msg->time, when, sizeof(when));

    char meta[96];
    snprintf(meta, sizeof(meta), "%s · %s", who, when);

    lv_obj_t *meta_label = lv_label_create(row);
    lv_label_set_text(meta_label, meta);
    lv_obj_set_style_text_font(meta_label, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(meta_label, lv_color_hex(0x8d939b), 0);

    lv_obj_t *bubble = lv_obj_create(row);
    lv_obj_remove_style_all(bubble);
    lv_obj_set_size(bubble, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bubble, 12, 0);
    lv_obj_set_style_bg_color(bubble, lv_color_hex(own ? 0x1f5f68 : 0x252b34), 0);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(bubble, 10, 0);
    lv_obj_clear_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);

    char wrapped[CHAT_TEXT_MAX + 64];
    wrap_text(wrapped, sizeof(wrapped), msg->content);

    lv_obj_t *text = lv_label_create(bubble);
    lv_label_set_text(text, wrapped);
    lv_obj_set_style_text_font(text, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(text, lv_color_white(), 0);

    lv_point_t sz;
    lv_txt_get_size(&sz, wrapped, &SourceHanSansCN_Medium_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if(sz.x < 16) {
        sz.x = 16;
    }
    if(sz.x > 440) {
        sz.x = 440;
    }
    lv_obj_set_width(text, sz.x);
}

static void rebuild_messages(void)
{
    lv_obj_clean(s_ui.msg_list);

    /* 私聊看对方，群聊看房间；新用户可能没有任何群聊房间 */
    int has_target = (s_cur.chat_mode == CHAT_MODE_PRIVATE)
                         ? (s_cur.peer_id != 0)
                         : (s_cur.selected_room != 0);
    if((!s_cur.logged_in && !ai_chat_active()) || !has_target) {
        add_empty_hint(s_ui.msg_list, "请选择左侧房间");
        return;
    }
    if(s_cur.msg_count == 0) {
        add_empty_hint(s_ui.msg_list, "暂无消息");
        return;
    }

    for(unsigned i = 0; i < s_cur.msg_count; i++) {
        add_msg_row(&s_cur.msgs[i]);
    }

    lv_obj_update_layout(s_ui.msg_list);
    lv_obj_scroll_to_y(s_ui.msg_list, LV_COORD_MAX, LV_ANIM_OFF);
}

static void add_member_row(const chat_member_t *member)
{
    lv_obj_t *row = lv_obj_create(s_ui.member_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 50);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x232830), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 280, 44);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *nick = lv_label_create(box);
    lv_label_set_text(nick, member->nickname[0] != '\0' ? member->nickname : member->username);
    lv_obj_set_style_text_font(nick, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(nick, lv_color_white(), 0);

    lv_obj_t *user = lv_label_create(box);
    lv_label_set_text(user, member->username);
    lv_obj_set_style_text_font(user, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(user, lv_color_hex(MUTED), 0);

    lv_obj_t *role = lv_label_create(row);
    lv_label_set_text(role, role_text(member->role));
    lv_obj_set_style_text_font(role, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(role, lv_color_hex(member->role == 0 ? MUTED : s_ui.accent), 0);

    /* 点成员直接发起私聊 */
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_set_user_data(row, (void *)(uintptr_t)member->id);
    lv_obj_add_event_cb(row, member_clicked_cb, LV_EVENT_CLICKED, NULL);
}

static int member_role_of(unsigned long long id)
{
    for(unsigned i = 0; i < s_cur.member_count; i++) {
        if(s_cur.members[i].id == id) {
            return s_cur.members[i].role;
        }
    }
    return -1;
}

static void invite_user_cb(lv_event_t *e)
{
    unsigned long long id =
        (unsigned long long)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(e));

    for(unsigned i = 0; i < s_cur.user_count; i++) {
        if(s_cur.users[i].id == id) {
            chat_service_invite_member(s_cur.selected_room, s_cur.users[i].username);
            show_toast("已发送");
            return;
        }
    }
}

/* 全量账户行：已加入的显示角色，未加入的显示“邀请” */
static void add_user_row(const chat_user_t *user, int role)
{
    lv_obj_t *row = lv_obj_create(s_ui.member_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 50);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x232830), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 250, 44);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *nick = lv_label_create(box);
    lv_label_set_text(nick, user->nickname[0] != '\0' ? user->nickname : user->username);
    lv_obj_set_style_text_font(nick, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(nick, lv_color_white(), 0);

    lv_obj_t *name = lv_label_create(box);
    lv_label_set_text(name, user->username);
    lv_obj_set_style_text_font(name, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(MUTED), 0);

    if(role >= 0) {
        lv_obj_t *role_label = lv_label_create(row);
        lv_label_set_text(role_label, role_text(role));
        lv_obj_set_style_text_font(role_label, &SourceHanSansCN_Medium_14, 0);
        lv_obj_set_style_text_color(role_label,
                                    lv_color_hex(role == 0 ? MUTED : s_ui.accent), 0);
    } else {
        lv_obj_t *btn = lv_btn_create(row);
        lv_obj_remove_style_all(btn);
        lv_obj_set_size(btn, 68, 32);
        lv_obj_set_style_bg_color(btn, lv_color_hex(s_ui.accent), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_20, LV_STATE_PRESSED);

        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, "邀请");
        lv_obj_set_style_text_font(label, &SourceHanSansCN_Medium_16, 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_center(label);

        lv_obj_set_user_data(btn, (void *)(uintptr_t)user->id);
        lv_obj_add_event_cb(btn, invite_user_cb, LV_EVENT_CLICKED, NULL);
    }

    /* 点行可以直接私聊（包括还没加入房间的账户） */
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_set_user_data(row, (void *)(uintptr_t)user->id);
    lv_obj_add_event_cb(row, member_clicked_cb, LV_EVENT_CLICKED, NULL);
}

static void rebuild_members(void)
{
    lv_obj_clean(s_ui.member_list);

    int all_users = can_invite_current_room() && s_cur.user_count > 0;
    lv_label_set_text(s_ui.member_title, all_users ? "用户" : "成员");

    if(all_users) {
        for(unsigned i = 0; i < s_cur.user_count; i++) {
            add_user_row(&s_cur.users[i], member_role_of(s_cur.users[i].id));
        }
        return;
    }

    if(s_cur.member_count == 0) {
        add_empty_hint(s_ui.member_list, "暂无成员");
        return;
    }

    for(unsigned i = 0; i < s_cur.member_count; i++) {
        add_member_row(&s_cur.members[i]);
    }
}

/* ------------------------------ 新建私聊：选择联系人 ------------------------------ */

static const char *peer_name_of(unsigned long long id)
{
    for(unsigned i = 0; i < s_cur.conv_count; i++) {
        if(s_cur.convs[i].id == id) {
            return s_cur.convs[i].nickname[0] != '\0' ? s_cur.convs[i].nickname
                                                     : s_cur.convs[i].username;
        }
    }
    for(unsigned i = 0; i < s_cur.member_count; i++) {
        if(s_cur.members[i].id == id) {
            return s_cur.members[i].nickname[0] != '\0' ? s_cur.members[i].nickname
                                                        : s_cur.members[i].username;
        }
    }
    for(unsigned i = 0; i < s_cur.user_count; i++) {
        if(s_cur.users[i].id == id) {
            return s_cur.users[i].nickname[0] != '\0' ? s_cur.users[i].nickname
                                                      : s_cur.users[i].username;
        }
    }
    for(unsigned i = 0; i < s_cur.dir_count; i++) {
        if(s_cur.dir_users[i].id == id) {
            return s_cur.dir_users[i].nickname[0] != '\0' ? s_cur.dir_users[i].nickname
                                                          : s_cur.dir_users[i].username;
        }
    }
    return "";
}

/* 选中联系人 -> 直接打开（或新建）与他的私聊 */
static void create_peer_clicked_cb(lv_event_t *e)
{
    unsigned long long id =
        (unsigned long long)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(e));

    if(id == 0 || id == s_cur.my_id) {
        return;
    }

    close_create_overlay();

    /* 切到“私聊”标签，新会话立刻出现在左栏 */
    s_tab_private = 1;
    update_tabs();
    s_room_dirty = 1;
    rebuild_left_list();

    chat_service_open_private(id, peer_name_of(id));
}

static void add_peer_row(unsigned long long id, const char *nickname, const char *username)
{
    lv_obj_t *row = lv_obj_create(s_ui.create_peer_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 46);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x232830), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, nickname[0] != '\0' ? nickname : username);
    lv_obj_set_width(name, 400);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(name, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(name, lv_color_white(), 0);

    lv_obj_t *user = lv_label_create(row);
    lv_label_set_text(user, username);
    lv_obj_set_style_text_font(user, &SourceHanSansCN_Medium_14, 0);
    lv_obj_set_style_text_color(user, lv_color_hex(MUTED), 0);

    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_set_user_data(row, (void *)(uintptr_t)id);
    lv_obj_add_event_cb(row, create_peer_clicked_cb, LV_EVENT_CLICKED, NULL);
}

static int peer_id_known(const unsigned long long *ids, unsigned n, unsigned long long id)
{
    for(unsigned i = 0; i < n; i++) {
        if(ids[i] == id) {
            return 1;
        }
    }
    return 0;
}

/* 候选联系人：最近私聊 + 当前房间成员 + 全量账户（群主/管理员才拿得到） */
static void rebuild_create_peers(void)
{
    unsigned long long ids[CHAT_MAX_CONVS + CHAT_MAX_MEMBERS + CHAT_MAX_USERS];
    unsigned count = 0;
    unsigned cap = sizeof(ids) / sizeof(ids[0]);

    lv_obj_clean(s_ui.create_peer_list);

    for(unsigned i = 0; i < s_cur.conv_count && count < cap; i++) {
        const chat_conv_t *c = &s_cur.convs[i];
        if(c->id == s_cur.my_id || peer_id_known(ids, count, c->id)) {
            continue;
        }
        ids[count++] = c->id;
        add_peer_row(c->id, c->nickname, c->username);
    }

    for(unsigned i = 0; i < s_cur.member_count && count < cap; i++) {
        const chat_member_t *m = &s_cur.members[i];
        if(m->id == s_cur.my_id || peer_id_known(ids, count, m->id)) {
            continue;
        }
        ids[count++] = m->id;
        add_peer_row(m->id, m->nickname, m->username);
    }

    for(unsigned i = 0; i < s_cur.user_count && count < cap; i++) {
        const chat_user_t *u = &s_cur.users[i];
        if(u->id == s_cur.my_id || peer_id_known(ids, count, u->id)) {
            continue;
        }
        ids[count++] = u->id;
        add_peer_row(u->id, u->nickname, u->username);
    }

    for(unsigned i = 0; i < s_cur.dir_count && count < cap; i++) {
        const chat_user_t *u = &s_cur.dir_users[i];
        if(u->id == s_cur.my_id || peer_id_known(ids, count, u->id)) {
            continue;
        }
        ids[count++] = u->id;
        add_peer_row(u->id, u->nickname, u->username);
    }

    if(count == 0) {
        add_empty_hint(s_ui.create_peer_list, "暂无可选联系人");
    }
}

/* ------------------------------ 状态比较 ------------------------------ */

static int rooms_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->room_count != b->room_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->room_count; i++) {
        if(a->rooms[i].id != b->rooms[i].id ||
           a->rooms[i].owner_id != b->rooms[i].owner_id ||
           a->rooms[i].is_public != b->rooms[i].is_public ||
           a->rooms[i].joined != b->rooms[i].joined ||
           strcmp(a->rooms[i].name, b->rooms[i].name) != 0) {
            return 1;
        }
    }
    return 0;
}

static int msgs_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->msg_count != b->msg_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->msg_count; i++) {
        if(a->msgs[i].id != b->msgs[i].id ||
           a->msgs[i].sender_id != b->msgs[i].sender_id ||
           strcmp(a->msgs[i].content, b->msgs[i].content) != 0) {
            return 1;
        }
    }
    return 0;
}

static int members_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->member_count != b->member_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->member_count; i++) {
        if(a->members[i].id != b->members[i].id ||
           a->members[i].role != b->members[i].role ||
           strcmp(a->members[i].nickname, b->members[i].nickname) != 0 ||
           strcmp(a->members[i].username, b->members[i].username) != 0) {
            return 1;
        }
    }
    return 0;
}

static int users_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->user_count != b->user_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->user_count; i++) {
        if(a->users[i].id != b->users[i].id ||
           strcmp(a->users[i].username, b->users[i].username) != 0 ||
           strcmp(a->users[i].nickname, b->users[i].nickname) != 0) {
            return 1;
        }
    }
    return 0;
}

static int dir_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->dir_count != b->dir_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->dir_count; i++) {
        if(a->dir_users[i].id != b->dir_users[i].id ||
           strcmp(a->dir_users[i].username, b->dir_users[i].username) != 0 ||
           strcmp(a->dir_users[i].nickname, b->dir_users[i].nickname) != 0) {
            return 1;
        }
    }
    return 0;
}

static int convs_differ(const chat_snapshot_t *a, const chat_snapshot_t *b)
{
    if(a->conv_count != b->conv_count) {
        return 1;
    }
    for(unsigned i = 0; i < a->conv_count; i++) {
        if(a->convs[i].id != b->convs[i].id ||
           strcmp(a->convs[i].username, b->convs[i].username) != 0 ||
           strcmp(a->convs[i].nickname, b->convs[i].nickname) != 0 ||
           strcmp(a->convs[i].last_time, b->convs[i].last_time) != 0 ||
           strcmp(a->convs[i].last_text, b->convs[i].last_text) != 0) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------ 顶栏 / 登录层刷新 ------------------------------ */

/* 当前房间是否允许我拉人：该房间的群主或管理员（公开/私有都可以） */
static int can_invite_current_room(void)
{
    if(!s_cur.logged_in || s_cur.selected_room == 0) {
        return 0;
    }

    for(unsigned i = 0; i < s_cur.room_count; i++) {
        if(s_cur.rooms[i].id != s_cur.selected_room) {
            continue;
        }
        if(s_cur.rooms[i].owner_id == s_cur.my_id) {
            return 1;
        }
        break;
    }

    for(unsigned i = 0; i < s_cur.member_count; i++) {
        if(s_cur.members[i].id == s_cur.my_id) {
            return s_cur.members[i].role >= 1;
        }
    }
    return 0;
}

/* 成员面板或私聊选人打开且我有权限时，拉一次全量账户；失败后不重复打扰 */
static void maybe_request_users(void)
{
    if(!s_members_open && !(s_create_open && s_create_private)) {
        return;
    }
    if(s_cur.selected_room == 0) {
        return;
    }
    if(!can_invite_current_room() || s_cur.user_count > 0) {
        return;
    }
    if(s_users_request_room == s_cur.selected_room) {
        return;
    }

    s_users_request_room = s_cur.selected_room;
    chat_service_request_users(s_cur.selected_room);
}

static void update_header(void)
{
    uint32_t    color;
    const char *text;

    switch(s_cur.net) {
    case CHAT_NET_CONNECTED:
        color = 0x2ecc71;
        text = "已连接";
        break;
    case CHAT_NET_CONNECTING:
        color = 0xf1c40f;
        text = "连接中";
        break;
    case CHAT_NET_ERROR:
    default:
        color = 0xe74c3c;
        text = "未连接";
        break;
    }

    lv_obj_set_style_bg_color(s_ui.status_dot, lv_color_hex(color), 0);
    lv_label_set_text(s_ui.status_label, text);

    lv_label_set_text(s_ui.nick_label,
                      (s_cur.logged_in && s_cur.nickname[0] != '\0') ? s_cur.nickname : "未登录");
    /* 未登录时这个按钮变成“登录”，用来把登录层重新叫出来 */
    set_button_text(s_ui.logout_btn, s_cur.logged_in ? "退出登录" : "登录");

    if(s_cur.chat_mode == CHAT_MODE_PRIVATE) {
        char title[64];
        snprintf(title, sizeof(title), "私聊 · %s",
                 s_cur.peer_name[0] != '\0' ? s_cur.peer_name : "对方");
        lv_label_set_text(s_ui.room_title, title);
        lv_obj_add_flag(s_ui.members_btn, LV_OBJ_FLAG_HIDDEN);
        if(s_cur.logged_in) {
            lv_obj_clear_flag(s_ui.group_btn, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_ui.group_btn, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        const char *room_name = "未选择房间";
        for(unsigned i = 0; i < s_cur.room_count; i++) {
            if(s_cur.rooms[i].id == s_cur.selected_room) {
                room_name = s_cur.rooms[i].name;
                break;
            }
        }
        lv_label_set_text(s_ui.room_title, room_name);
        lv_obj_clear_flag(s_ui.members_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.group_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_login_overlay(void)
{
    if(s_cur.logged_in) {
        if(s_last_logged_in != 1) {
            lv_obj_add_flag(s_ui.login_overlay, LV_OBJ_FLAG_HIDDEN);
            hide_keyboard();
            lv_textarea_set_text(s_ui.login_pass, "");
            set_login_status("", 0);
            s_last_logged_in = 1;
        }
        s_login_forced = 0;
        return;
    }

    /* 未登录但正在和内置 AI 聊天：收起登录层，保证消息区可见可点 */
    if(ai_chat_active() && !s_login_forced) {
        lv_obj_add_flag(s_ui.login_overlay, LV_OBJ_FLAG_HIDDEN);
        s_last_logged_in = 0;
        return;
    }

    if(s_last_logged_in == 1) {
        /* 退出登录或掉线：把发送层、成员层一起收起来，别挡住登录层 */
        close_compose();
        close_create_overlay();
        s_members_open = 0;
        s_users_request_room = 0;
        lv_obj_add_flag(s_ui.member_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(s_ui.login_overlay, LV_OBJ_FLAG_HIDDEN);
    s_last_logged_in = 0;
}

static void update_tabs(void)
{
    lv_obj_t *priv_label = lv_obj_get_child(s_ui.tab_private, 0);
    lv_obj_t *grp_label = lv_obj_get_child(s_ui.tab_group, 0);

    lv_obj_set_style_bg_color(s_ui.tab_private,
                              lv_color_hex(s_tab_private ? s_ui.accent : 0x232830), 0);
    lv_obj_set_style_bg_color(s_ui.tab_group,
                              lv_color_hex(s_tab_private ? 0x232830 : s_ui.accent), 0);

    if(priv_label != NULL) {
        lv_obj_set_style_text_color(priv_label,
                                    lv_color_hex(s_tab_private ? 0xffffff : MUTED), 0);
    }
    if(grp_label != NULL) {
        lv_obj_set_style_text_color(grp_label,
                                    lv_color_hex(s_tab_private ? MUTED : 0xffffff), 0);
    }
}

/* ------------------------------ 渲染 ------------------------------ */

static void render(void)
{
    /* 快照约 26KB，放静态区避免撑大 LVGL 线程的栈 */
    static chat_snapshot_t s_render_buf;
    chat_snapshot_t *next = &s_render_buf;

    if(!chat_service_snapshot(next)) {
        return;
    }

    int rooms_changed = s_room_dirty || rooms_differ(&s_prev, next);
    int convs_changed = convs_differ(&s_prev, next);
    int members_changed = members_differ(&s_prev, next);
    int users_changed = users_differ(&s_prev, next);
    int dir_changed = dir_differ(&s_prev, next);
    int selection_changed = (next->selected_room != s_prev.selected_room);
    int peer_changed = (next->chat_mode != s_prev.chat_mode) ||
                       (next->peer_id != s_prev.peer_id);
    int msgs_changed = msgs_differ(&s_prev, next) || members_changed ||
                       selection_changed || peer_changed;

    s_cur = *next;

    update_header();
    update_login_overlay();

    if(rooms_changed || convs_changed || selection_changed || peer_changed) {
        rebuild_left_list();
        s_room_dirty = 0;
    }
    if(msgs_changed) {
        rebuild_messages();
    }
    if((members_changed || users_changed) && s_members_open) {
        rebuild_members();
    }
    if(s_create_open && s_create_private &&
       (convs_changed || members_changed || users_changed || dir_changed)) {
        rebuild_create_peers();
    }

    /* 成员列表晚到导致“我是管理员”判断变成真时，补拉一次用户列表 */
    maybe_request_users();

    if(s_cur.error_seq != s_seen_error_seq) {
        s_seen_error_seq = s_cur.error_seq;
        if(s_cur.error[0] != '\0') {
            show_toast(s_cur.error);
            if(!s_cur.logged_in) {
                set_login_status(s_cur.error, 1);
            }
        }
    }

    s_prev = s_cur;
}

/* ------------------------------ 事件回调 ------------------------------ */

static void back_clicked_cb(lv_event_t *e)
{
    home_screen_close_app((lv_obj_t *)lv_event_get_user_data(e));
}

static void tab_private_clicked_cb(lv_event_t *e)
{
    (void)e;
    if(s_tab_private) {
        return;
    }

    s_tab_private = 1;
    update_tabs();
    rebuild_left_list();
    chat_service_request_convs();
}

static void tab_group_clicked_cb(lv_event_t *e)
{
    (void)e;
    if(!s_tab_private) {
        return;
    }

    s_tab_private = 0;
    update_tabs();
    rebuild_left_list();
}

static void room_clicked_cb(lv_event_t *e)
{
    unsigned long long id =
        (unsigned long long)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(e));

    for(unsigned i = 0; i < s_cur.room_count; i++) {
        if(s_cur.rooms[i].id != id) {
            continue;
        }

        if(!s_cur.rooms[i].joined) {
            /* 公开房间：点一下直接加入并进入 */
            show_toast("正在加入房间...");
            chat_service_join_room(id);
            return;
        }
        if(id != s_cur.selected_room || s_cur.chat_mode != CHAT_MODE_GROUP) {
            chat_service_select_room(id);
        }
        return;
    }
}

static void members_clicked_cb(lv_event_t *e)
{
    (void)e;

    if(!s_cur.logged_in || s_cur.selected_room == 0) {
        show_toast("请先选择房间");
        return;
    }

    hide_keyboard();
    s_members_open = 1;
    lv_obj_clear_flag(s_ui.member_overlay, LV_OBJ_FLAG_HIDDEN);
    rebuild_members();
    chat_service_refresh_members();

    /* 群主/管理员额外拉全量账户，面板里可以直接邀请 */
    s_users_request_room = 0;
    maybe_request_users();
}

static void member_close_cb(lv_event_t *e)
{
    (void)e;

    s_members_open = 0;
    lv_obj_add_flag(s_ui.member_overlay, LV_OBJ_FLAG_HIDDEN);
}

/* 点成员 -> 打开私聊 */
static void member_clicked_cb(lv_event_t *e)
{
    unsigned long long id =
        (unsigned long long)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(e));

    if(id == 0 || id == s_cur.my_id) {
        return;
    }

    const char *nick = "";
    for(unsigned i = 0; i < s_cur.member_count; i++) {
        if(s_cur.members[i].id == id) {
            nick = s_cur.members[i].nickname;
            break;
        }
    }
    if(nick[0] == '\0') {
        for(unsigned i = 0; i < s_cur.user_count; i++) {
            if(s_cur.users[i].id == id) {
                nick = s_cur.users[i].nickname;
                break;
            }
        }
    }

    s_members_open = 0;
    lv_obj_add_flag(s_ui.member_overlay, LV_OBJ_FLAG_HIDDEN);
    hide_keyboard();

    chat_service_open_private(id, nick);
}

static void group_clicked_cb(lv_event_t *e)
{
    (void)e;
    chat_service_show_group();
}

static void refresh_clicked_cb(lv_event_t *e)
{
    (void)e;
    chat_service_refresh_rooms();
    chat_service_request_convs();
}

static void create_clicked_cb(lv_event_t *e)
{
    (void)e;
    open_create_overlay();
}

static void create_cancel_cb(lv_event_t *e)
{
    (void)e;
    close_create_overlay();
}

static void create_private_cb(lv_event_t *e)
{
    (void)e;
    s_create_private = 1;
    update_create_mode();
    hide_keyboard();

    /* 刷新可选的私聊对象：最近会话、当前房间成员、全量账户目录 */
    chat_service_request_convs();
    chat_service_request_directory();
    if(s_cur.selected_room != 0) {
        chat_service_refresh_members();
    }
    rebuild_create_peers();
}

static void create_group_cb(lv_event_t *e)
{
    (void)e;
    s_create_private = 0;
    update_create_mode();
    show_keyboard(s_ui.create_input);
}

static void create_submit_cb(lv_event_t *e)
{
    (void)e;

    /* 群名可能还在拼音状态，先提交首个候选再校验名称 */
    lv_chinese_ime_commit_first();

    const char *name = lv_textarea_get_text(s_ui.create_input);

    if(s_create_private) {
        return;
    }
    if(name == NULL || name[0] == '\0') {
        lv_label_set_text(s_ui.create_status, "名称错误");
        lv_obj_set_style_text_color(s_ui.create_status, lv_color_hex(0xe74c3c), 0);
        return;
    }
    if(strchr(name, ' ') != NULL) {
        lv_label_set_text(s_ui.create_status, "名称不能带空格");
        lv_obj_set_style_text_color(s_ui.create_status, lv_color_hex(0xe74c3c), 0);
        return;
    }

    /* 群聊建成公开房间，其他用户可自行加入 */
    chat_service_create_room(name, 1);
    close_create_overlay();
    show_toast("正在创建群聊...");
}

static void invite_user_cb(lv_event_t *e);

static void ai_clicked_cb(lv_event_t *e)
{
    (void)e;

    /* 手动点 AI 会话时不再强制显示登录层 */
    s_login_forced = 0;
    chat_service_open_ai();
}

static void logout_clicked_cb(lv_event_t *e)
{
    (void)e;

    if(!s_cur.logged_in) {
        /* 未登录：这个按钮是“登录”，把登录层重新显示出来 */
        s_login_forced = 1;
        lv_obj_clear_flag(s_ui.login_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    close_compose();
    close_create_overlay();
    s_members_open = 0;
    lv_obj_add_flag(s_ui.member_overlay, LV_OBJ_FLAG_HIDDEN);
    chat_service_logout();
}

static void compose_clicked_cb(lv_event_t *e)
{
    (void)e;
    open_compose();
}

static void compose_cancel_cb(lv_event_t *e)
{
    (void)e;
    close_compose();
}

static void compose_send_cb(lv_event_t *e)
{
    (void)e;

    /* 点“发送”前先把未上屏的拼音转成汉字，避免把 nihao 原样发出去 */
    lv_chinese_ime_commit_first();

    const char *text = lv_textarea_get_text(s_ui.compose_input);
    if(text != NULL && text[0] != '\0') {
        chat_service_send(text);
    }
    close_compose();
}

static void ta_focus_cb(lv_event_t *e)
{
    show_keyboard(lv_event_get_target(e));
}

/*
 * 同时监听 PRESSED：部分输入设备/分组配置下 FOCUSED 不一定发出，
 * 但按下事件一定会到，保证点输入框必定能呼出键盘。
 */
static void ta_pressed_cb(lv_event_t *e)
{
    show_keyboard(lv_event_get_target(e));
}

static void keyboard_event_cb(lv_event_t *e)
{
    /* 键盘上的确认键：先提交首个候选，再收起键盘 */
    if(lv_event_get_code(e) == LV_EVENT_READY) {
        lv_chinese_ime_commit_first();
    }
    hide_keyboard();
}

static void login_submit_cb(lv_event_t *e)
{
    (void)e;

    /* 注册模式下昵称可能还在拼音状态，先提交首个候选 */
    lv_chinese_ime_commit_first();

    const char *user = lv_textarea_get_text(s_ui.login_user);
    const char *pass = lv_textarea_get_text(s_ui.login_pass);
    const char *nick = lv_textarea_get_text(s_ui.login_nick);

    if(user == NULL || user[0] == '\0' || pass == NULL || pass[0] == '\0') {
        set_login_status("请输入用户名和密码", 1);
        return;
    }

    if(s_reg_mode) {
        if(nick == NULL || nick[0] == '\0') {
            set_login_status("请输入昵称", 1);
            return;
        }
        set_login_status("正在注册...", 0);
        chat_service_register(user, pass, nick);
    } else {
        set_login_status("正在登录...", 0);
        chat_service_login(user, pass);
    }
}

static void login_switch_cb(lv_event_t *e)
{
    (void)e;

    s_reg_mode = !s_reg_mode;
    update_login_mode();
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    /*
     * 中文输入法插件是全局单例，候选条又挂在屏幕上，
     * 必须在屏幕销毁前主动释放，否则重新进入聊天页会泄漏或野指针。
     */
    lv_chinese_ime_del(s_ui.keyboard);

    if(s_sync_timer != NULL) {
        lv_timer_del(s_sync_timer);
        s_sync_timer = NULL;
    }
    if(s_poll_timer != NULL) {
        lv_timer_del(s_poll_timer);
        s_poll_timer = NULL;
    }
    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }

    /* 服务端单线程，离开页面必须让出连接 */
    chat_service_disconnect();

    memset(&s_cur, 0, sizeof(s_cur));
    memset(&s_prev, 0, sizeof(s_prev));
    memset(&s_ui, 0, sizeof(s_ui));

    s_seen_version = 0;
    s_seen_error_seq = 0;
    s_tab_private = 0;
    s_reg_mode = 0;
    s_room_dirty = 1;
    s_members_open = 0;
    s_last_logged_in = 0;
    s_create_private = 0;
    s_create_open = 0;
    s_login_forced = 0;
    s_users_request_room = 0;
}

/* ------------------------------ 定时器 ------------------------------ */

static void sync_cb(lv_timer_t *t)
{
    (void)t;

    unsigned version = chat_service_version();
    if(version == s_seen_version) {
        return;
    }

    s_seen_version = version;
    render();
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;

    /* 没登录时不用打扰工作线程 */
    if(s_cur.logged_in) {
        chat_service_poll();
    }
}

/* ------------------------------ 初始化 ------------------------------ */

void chat_page_event_init(const chat_page_ui_t *ui)
{
    s_ui = *ui;

    memset(&s_cur, 0, sizeof(s_cur));
    memset(&s_prev, 0, sizeof(s_prev));

    s_tab_private = 0;
    s_reg_mode = 0;
    s_room_dirty = 1;
    s_members_open = 0;
    s_last_logged_in = 0;
    s_seen_error_seq = 0;
    s_toast_timer = NULL;
    s_login_forced = 0;

    update_tabs();
    update_login_mode();
    update_create_mode();

    lv_obj_add_event_cb(s_ui.back_btn, back_clicked_cb, LV_EVENT_CLICKED, s_ui.screen);
    lv_obj_add_event_cb(s_ui.tab_private, tab_private_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.tab_group, tab_group_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.members_btn, members_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.group_btn, group_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.logout_btn, logout_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.refresh_btn, refresh_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.create_btn, create_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.create_submit, create_submit_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.create_cancel, create_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.create_private_btn, create_private_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.create_group_btn, create_group_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.compose_btn, compose_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.compose_send, compose_send_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.compose_cancel, compose_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.login_submit, login_submit_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.login_switch, login_switch_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.member_close, member_close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.login_user, ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.login_pass, ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.login_nick, ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.compose_input, ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.create_input, ta_focus_cb, LV_EVENT_FOCUSED, NULL);

    lv_obj_add_event_cb(s_ui.login_user, ta_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.login_pass, ta_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.login_nick, ta_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.compose_input, ta_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.create_input, ta_pressed_cb, LV_EVENT_PRESSED, NULL);

    lv_obj_add_event_cb(s_ui.keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ui.keyboard, keyboard_event_cb, LV_EVENT_CANCEL, NULL);

    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    s_seen_version = chat_service_version();

    /* 打开页面即连接；之前登录过会自动重登 */
    chat_service_connect();

    render();

    s_sync_timer = lv_timer_create(sync_cb, 400, NULL);
    s_poll_timer = lv_timer_create(poll_cb, 2000, NULL);
}
