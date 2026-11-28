/**
 * @file game_page.h
 * @brief 游戏页：大厅（本地/联机）+ 五子棋对局 + 开局/结算/退出弹层
 *
 * 一个屏幕内切换两个视图（大厅 / 对局），不额外创建屏幕，
 * 这样返回键、弹层和返回主页的转场都能沿用主页那套逻辑。
 */

#ifndef GAME_PAGE_H
#define GAME_PAGE_H

#include "home_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *back_btn;
    lv_obj_t *title;          /* 大厅标题（24px） */
    lv_obj_t *match_title;    /* 对局标题（16px，24px 字体缺字） */

    lv_obj_t *tab_local;
    lv_obj_t *tab_online;

    lv_obj_t *lobby;
    lv_obj_t *lobby_grid;
    lv_obj_t *card_gomoku;
    lv_obj_t *online_hint;

    lv_obj_t *match;
    lv_obj_t *board;
    lv_obj_t *mode_label;
    lv_obj_t *mode_sub;
    lv_obj_t *turn_dot;
    lv_obj_t *turn_label;
    lv_obj_t *move_label;
    lv_obj_t *tip_label;

    lv_obj_t *action_row;
    lv_obj_t *btn_undo;
    lv_obj_t *btn_restart;
    lv_obj_t *btn_resign;

    lv_obj_t *confirm_row;
    lv_obj_t *btn_confirm;
    lv_obj_t *btn_cancel;

    lv_obj_t *setup_overlay;
    lv_obj_t *setup_pvp;
    lv_obj_t *setup_ai;
    lv_obj_t *setup_online;
    lv_obj_t *setup_level_box;
    lv_obj_t *setup_level_easy;
    lv_obj_t *setup_level_normal;
    lv_obj_t *setup_level_hard;
    lv_obj_t *setup_first_box;
    lv_obj_t *setup_first_black;
    lv_obj_t *setup_first_white;
    lv_obj_t *setup_online_box;
    lv_obj_t *setup_code_box;
    lv_obj_t *setup_nick;
    lv_obj_t *setup_code;
    lv_obj_t *setup_local_row;
    lv_obj_t *setup_online_row;
    lv_obj_t *setup_start;
    lv_obj_t *setup_cancel;
    lv_obj_t *setup_create;
    lv_obj_t *setup_join;
    lv_obj_t *setup_cancel_online;

    lv_obj_t *waiting;
    lv_obj_t *waiting_code;
    lv_obj_t *waiting_cancel;

    lv_obj_t *keyboard;

    lv_obj_t *result_overlay;
    lv_obj_t *result_title;
    lv_obj_t *result_sub;
    lv_obj_t *result_again;
    lv_obj_t *result_back;

    lv_obj_t *exit_overlay;
    lv_obj_t *exit_continue;
    lv_obj_t *exit_leave;

    lv_obj_t *toast;
    lv_obj_t *toast_label;

    uint32_t color;
} game_page_ui_t;

/** 创建游戏页（只建控件，事件在 game_page_event_init 里绑定）。 */
lv_obj_t *game_page_create(const app_def_t *app);

/** 绑定事件并进入大厅。 */
void game_page_event_init(const game_page_ui_t *ui);

#ifdef __cplusplus
}
#endif

#endif /* GAME_PAGE_H */
