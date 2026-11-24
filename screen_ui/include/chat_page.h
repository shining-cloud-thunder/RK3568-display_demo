/**
 * @file chat_page.h
 * @brief 聊天页：左侧房间列表，右侧消息流与输入入口
 *
 * 布局（1024x600）：
 *   0   ~ 72   顶部标题条（返回 + 聊天 + 连接状态 + 昵称）
 *   88  ~ 584  左栏 280 宽房间列表；右栏 700 宽消息区
 *
 * 登录/注册、发送消息都通过弹层 + LVGL 屏幕键盘完成，
 * 数据全部来自 chat_service 的快照，事件模块定时同步。
 */

#ifndef CHAT_PAGE_H
#define CHAT_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *back_btn;

    lv_obj_t *status_dot;
    lv_obj_t *status_label;
    lv_obj_t *nick_label;

    lv_obj_t *tab_private;
    lv_obj_t *tab_group;
    lv_obj_t *room_list;
    lv_obj_t *refresh_btn;
    lv_obj_t *create_btn;

    lv_obj_t *room_title;
    lv_obj_t *members_btn;
    lv_obj_t *group_btn;
    lv_obj_t *logout_btn;
    lv_obj_t *msg_list;
    lv_obj_t *compose_btn;

    lv_obj_t *login_overlay;
    lv_obj_t *login_card;
    lv_obj_t *login_title;
    lv_obj_t *login_user;
    lv_obj_t *login_pass;
    lv_obj_t *login_nick;
    lv_obj_t *login_status;
    lv_obj_t *login_submit;
    lv_obj_t *login_switch;

    lv_obj_t *compose_overlay;
    lv_obj_t *compose_input;
    lv_obj_t *compose_send;
    lv_obj_t *compose_cancel;

    lv_obj_t *member_overlay;
    lv_obj_t *member_title;
    lv_obj_t *member_close;
    lv_obj_t *member_list;

    lv_obj_t *create_overlay;
    lv_obj_t *create_input;
    lv_obj_t *create_group_btn;
    lv_obj_t *create_private_btn;
    lv_obj_t *create_peer_list;
    lv_obj_t *create_status;
    lv_obj_t *create_submit;
    lv_obj_t *create_cancel;

    lv_obj_t *keyboard;

    lv_obj_t *toast;
    lv_obj_t *toast_label;

    uint32_t accent;
} chat_page_ui_t;

/** 创建聊天页（只建控件，事件在 chat_page_event_init 里绑定）。 */
lv_obj_t *chat_page_create(const app_def_t *app);

/** 绑定事件、启动同步与轮询定时器。 */
void chat_page_event_init(const chat_page_ui_t *ui);

#ifdef __cplusplus
}
#endif

#endif /* CHAT_PAGE_H */
