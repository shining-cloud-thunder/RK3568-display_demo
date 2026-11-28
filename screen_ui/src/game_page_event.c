/**
 * @file game_page_event.c
 * @brief 游戏页事件：大厅切换、五子棋棋盘绘制与交互、AI 回合、弹层
 *
 * 棋盘用对象绘制事件直接画线和棋子，不额外占一块 canvas 内存。
 * 交互为“先预览再确认”：点空格出半透明棋子，再点同一格或按确认落子。
 */

#include "../include/game_page.h"
#include "../include/game_service.h"
#include "../include/gomoku.h"
#include "../include/ui_fonts.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MUTED    0x9aa0a6
#define FIELD_BG 0x232830

/* 棋盘几何：与 game_page.c 中的 480x480 对应 */
#define B_PAD  30
#define B_STEP 30
#define B_R    12

static game_page_ui_t s_ui;

static gomoku_t    s_game;
static int         s_in_match;
static int         s_tab_online;
static int         s_vs_ai;
static int         s_ai_level = GOMOKU_AI_NORMAL;
static int         s_player_seat = GOMOKU_BLACK;
static int         s_over;
static int         s_result;              /* 0 无 / 1 黑胜 / 2 白胜 / 3 平局 */
static int         s_preview_x = -1;
static int         s_preview_y = -1;
static int         s_setup_mode;          /* 0 双人 / 1 人机 / 2 联机 */
static int         s_join_step;           /* 0 未展开房间码，1 已展开等待确认 */
static int         s_setup_level = GOMOKU_AI_NORMAL;
static int         s_setup_first = GOMOKU_BLACK;

static int         s_online;              /* 当前是联机对局 */
static int         s_net_applied;         /* 已同步到棋盘的手数 */
static int         s_pending_move;        /* 已提交、等服务器回显 */
static unsigned    s_net_err_seq;
static game_snapshot_t s_net;

static lv_timer_t *s_ai_timer;
static lv_timer_t *s_toast_timer;
static lv_timer_t *s_net_timer;

static void back_clicked_cb(lv_event_t *e);
static void board_clicked_cb(lv_event_t *e);
static void update_online_side(void);
static void apply_net_moves(void);

/* ------------------------------ 小工具 ------------------------------ */

static void set_selected(lv_obj_t *btn, int on)
{
    lv_obj_set_style_bg_color(btn, lv_color_hex(on ? s_ui.color : FIELD_BG), 0);
}

static void toast_hide_cb(lv_timer_t *t)
{
    (void)t;
    s_toast_timer = NULL;
    if(s_ui.toast != NULL) {
        lv_obj_add_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    }
}

static void popup_toast(const char *text)
{
    lv_label_set_text(s_ui.toast_label, text);
    lv_obj_clear_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.toast);

    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
    }
    s_toast_timer = lv_timer_create(toast_hide_cb, 1600, NULL);
}

static void set_button_text(lv_obj_t *btn, const char *text)
{
    lv_obj_t *label;

    if(btn == NULL) {
        return;
    }
    label = lv_obj_get_child(btn, 0);
    if(label != NULL) {
        lv_label_set_text(label, text);
    }
}

/* ------------------------------ 视图切换 ------------------------------ */

static void update_tabs(void)
{
    lv_obj_set_style_bg_opa(s_ui.tab_local, s_tab_online ? LV_OPA_20 : LV_OPA_50, 0);
    lv_obj_set_style_bg_opa(s_ui.tab_online, s_tab_online ? LV_OPA_50 : LV_OPA_20, 0);

    if(s_tab_online) {
        lv_obj_add_flag(s_ui.lobby_grid, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.online_hint, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_ui.lobby_grid, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.online_hint, LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_lobby(void)
{
    s_in_match = 0;
    lv_obj_add_flag(s_ui.match, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.lobby, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.match_title, LV_OBJ_FLAG_HIDDEN);
}

static void show_waiting(const char *code)
{
    lv_label_set_text(s_ui.waiting_code, code != NULL ? code : "----");
    lv_obj_add_flag(s_ui.lobby, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.match, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.match_title, LV_OBJ_FLAG_HIDDEN);
}

static void hide_keyboard(void)
{
    if(s_ui.keyboard == NULL) {
        return;
    }
    lv_keyboard_set_textarea(s_ui.keyboard, NULL);
    lv_obj_add_flag(s_ui.keyboard, LV_OBJ_FLAG_HIDDEN);
}

/* 建房不需要房间码，只有点“加入房间”才展开输入框 */
static void reset_join_step(void)
{
    s_join_step = 0;

    if(s_ui.setup_code != NULL) {
        lv_textarea_set_text(s_ui.setup_code, "");
    }
    if(s_ui.setup_code_box != NULL) {
        lv_obj_add_flag(s_ui.setup_code_box, LV_OBJ_FLAG_HIDDEN);
    }
    set_button_text(s_ui.setup_join, "加入房间");
}

static void show_match(void)
{
    s_in_match = 1;
    lv_obj_add_flag(s_ui.lobby, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.match, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.match_title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.tab_local, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.tab_online, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------ 棋盘绘制 ------------------------------ */

static void draw_stone(lv_draw_ctx_t *ctx, const lv_area_t *board,
                       int x, int y, int seat, lv_opa_t opa)
{
    lv_area_t a;
    lv_draw_rect_dsc_t dsc;
    int cx = board->x1 + B_PAD + x * B_STEP;
    int cy = board->y1 + B_PAD + y * B_STEP;

    a.x1 = cx - B_R;
    a.x2 = cx + B_R;
    a.y1 = cy - B_R;
    a.y2 = cy + B_R;

    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = LV_RADIUS_CIRCLE;
    dsc.bg_opa = opa;
    dsc.bg_color = lv_color_hex(seat == GOMOKU_BLACK ? 0x151515 : 0xf2f2f2);
    dsc.border_width = 1;
    dsc.border_opa = opa;
    dsc.border_color = lv_color_hex(seat == GOMOKU_BLACK ? 0x000000 : 0x8a8a8a);

    lv_draw_rect(ctx, &dsc, &a);
}

static void board_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t area;

    lv_obj_get_coords(obj, &area);

    /* 木色底 */
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = lv_color_hex(0x3a2f27);
    bg.bg_opa = LV_OPA_COVER;
    bg.radius = 12;
    lv_draw_rect(ctx, &bg, &area);

    /* 格线 */
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(0x8a7a66);
    line.width = 1;
    line.opa = LV_OPA_60;

    for(int i = 0; i < GOMOKU_SIZE; i++) {
        lv_point_t a;
        lv_point_t b;

        a.x = area.x1 + B_PAD + i * B_STEP;
        a.y = area.y1 + B_PAD;
        b.x = a.x;
        b.y = area.y1 + B_PAD + (GOMOKU_SIZE - 1) * B_STEP;
        lv_draw_line(ctx, &line, &a, &b);

        a.x = area.x1 + B_PAD;
        a.y = area.y1 + B_PAD + i * B_STEP;
        b.x = area.x1 + B_PAD + (GOMOKU_SIZE - 1) * B_STEP;
        b.y = a.y;
        lv_draw_line(ctx, &line, &a, &b);
    }

    /* 星位 */
    static const int stars[5][2] = {{3, 3}, {11, 3}, {7, 7}, {3, 11}, {11, 11}};
    lv_draw_rect_dsc_t star;
    lv_draw_rect_dsc_init(&star);
    star.radius = LV_RADIUS_CIRCLE;
    star.bg_opa = LV_OPA_COVER;
    star.bg_color = lv_color_hex(0xa89a86);

    for(int i = 0; i < 5; i++) {
        lv_area_t sa;
        int cx = area.x1 + B_PAD + stars[i][0] * B_STEP;
        int cy = area.y1 + B_PAD + stars[i][1] * B_STEP;
        sa.x1 = cx - 3;
        sa.x2 = cx + 3;
        sa.y1 = cy - 3;
        sa.y2 = cy + 3;
        lv_draw_rect(ctx, &star, &sa);
    }

    /* 已落棋子 */
    for(int y = 0; y < GOMOKU_SIZE; y++) {
        for(int x = 0; x < GOMOKU_SIZE; x++) {
            if(s_game.cell[y][x] != GOMOKU_EMPTY) {
                draw_stone(ctx, &area, x, y, s_game.cell[y][x], LV_OPA_COVER);
            }
        }
    }

    /* 最后一手标记 */
    if(s_game.moves > 0) {
        int lx = s_game.hist_x[s_game.moves - 1];
        int ly = s_game.hist_y[s_game.moves - 1];
        lv_area_t ma;
        lv_draw_rect_dsc_t md;

        lv_draw_rect_dsc_init(&md);
        md.radius = LV_RADIUS_CIRCLE;
        md.bg_opa = LV_OPA_COVER;
        md.bg_color = lv_color_hex(0xef5350);

        ma.x1 = area.x1 + B_PAD + lx * B_STEP - 4;
        ma.x2 = ma.x1 + 8;
        ma.y1 = area.y1 + B_PAD + ly * B_STEP - 4;
        ma.y2 = ma.y1 + 8;
        lv_draw_rect(ctx, &md, &ma);
    }

    /* 预览棋子 */
    if(s_preview_x >= 0 && !s_over) {
        draw_stone(ctx, &area, s_preview_x, s_preview_y, s_game.turn, LV_OPA_50);
    }
}

/* ------------------------------ 对局逻辑 ------------------------------ */

static void update_online_side(void)
{
    char buf[320];
    int  my_turn;

    if(s_net.state != GAME_WAITING && s_net.state != GAME_PLAYING &&
       s_net.state != GAME_OVER) {
        return;
    }

    lv_label_set_text(s_ui.mode_label, "联机对战");
    /* GPOLL 不带对手昵称，房主只能显示“对手”，加入方能看到 OPPONENT */
    snprintf(buf, sizeof(buf), "对手 %s · 我执%s",
             s_net.opponent[0] != '\0'
                 ? s_net.opponent
                 : (s_net.state == GAME_WAITING ? "等待加入" : "对手"),
             s_net.seat == 1 ? "黑" : "白");
    lv_label_set_text(s_ui.mode_sub, buf);

    my_turn = (s_net.state == GAME_PLAYING && s_net.turn == s_net.seat);
    if(s_net.state == GAME_OVER) {
        lv_label_set_text(s_ui.turn_label, "对局结束");
    } else if(s_net.state == GAME_WAITING) {
        lv_label_set_text(s_ui.turn_label, "等待对手");
    } else {
        lv_label_set_text(s_ui.turn_label, my_turn ? "轮到你" : "轮到对手");
    }

    snprintf(buf, sizeof(buf), "手数 %d", s_net.move_count);
    if(s_net.move_count > 0) {
        const game_move_t *m = &s_net.moves[s_net.move_count - 1];
        size_t used = strlen(buf);
        snprintf(buf + used, sizeof(buf) - used, "\n第 %d 手 %s (%d, %d)",
                 s_net.move_count, m->seat == 1 ? "黑" : "白", m->x, m->y);
    }
    lv_label_set_text(s_ui.move_label, buf);

    if(s_preview_x >= 0 && !s_over) {
        snprintf(buf, sizeof(buf), "已选 (%d, %d)，点同一格或按确认", s_preview_x, s_preview_y);
    } else if(s_net.state == GAME_OVER) {
        snprintf(buf, sizeof(buf), "本局已结束，回大厅可以再开一局");
    } else if(s_pending_move) {
        snprintf(buf, sizeof(buf), "落子已提交，等待服务器确认");
    } else if(my_turn) {
        snprintf(buf, sizeof(buf), "点棋盘选点，再点一次确认");
    } else {
        snprintf(buf, sizeof(buf), "等待对手落子");
    }
    lv_label_set_text(s_ui.tip_label, buf);

    if(s_preview_x >= 0 && !s_over) {
        lv_obj_add_flag(s_ui.action_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.confirm_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_ui.action_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.confirm_row, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_invalidate(s_ui.board);
}

static void update_side(void)
{
    char buf[320];
    int human_turn;

    if(s_online) {
        update_online_side();
        return;
    }

    if(s_vs_ai) {
        lv_label_set_text(s_ui.mode_label, "人机对战");
        snprintf(buf, sizeof(buf), "我执%s · %s难度",
                 s_player_seat == GOMOKU_BLACK ? "黑" : "白",
                 s_ai_level == GOMOKU_AI_EASY ? "简单"
                                               : (s_ai_level == GOMOKU_AI_HARD ? "困难" : "普通"));
    } else {
        lv_label_set_text(s_ui.mode_label, "双人同屏");
        snprintf(buf, sizeof(buf), "黑方先手，双方轮流落子");
    }
    lv_label_set_text(s_ui.mode_sub, buf);

    human_turn = (!s_vs_ai) || (s_game.turn == s_player_seat);
    if(s_over) {
        lv_label_set_text(s_ui.turn_label, "对局结束");
    } else if(!s_vs_ai) {
        lv_label_set_text(s_ui.turn_label, s_game.turn == GOMOKU_BLACK ? "轮到黑方" : "轮到白方");
    } else {
        lv_label_set_text(s_ui.turn_label, human_turn ? "轮到你" : "轮到对手");
    }

    snprintf(buf, sizeof(buf), "手数 %d", s_game.moves);
    if(s_game.moves > 0) {
        int i = s_game.moves - 1;
        size_t used = strlen(buf);
        snprintf(buf + used, sizeof(buf) - used, "\n第 %d 手 %s (%d, %d)",
                 s_game.moves,
                 s_game.hist_seat[i] == GOMOKU_BLACK ? "黑" : "白",
                 s_game.hist_x[i], s_game.hist_y[i]);
    }
    lv_label_set_text(s_ui.move_label, buf);

    if(s_preview_x >= 0) {
        snprintf(buf, sizeof(buf), "已选 (%d, %d)，点同一格或按确认", s_preview_x, s_preview_y);
    } else if(s_over) {
        snprintf(buf, sizeof(buf), "本局已结束，可以再来一局或回大厅");
    } else if(s_vs_ai && !human_turn) {
        snprintf(buf, sizeof(buf), "AI 正在思考");
    } else {
        snprintf(buf, sizeof(buf), "点棋盘选点，再点一次确认");
    }
    lv_label_set_text(s_ui.tip_label, buf);

    if(s_preview_x >= 0 && !s_over) {
        lv_obj_add_flag(s_ui.action_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.confirm_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_ui.action_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.confirm_row, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_set_style_bg_opa(s_ui.btn_undo,
                            (s_game.moves > 0 && !s_over) ? LV_OPA_COVER : LV_OPA_40, 0);

    lv_obj_invalidate(s_ui.board);
}

static void show_result(void)
{
    char buf[64];

    if(s_result == GOMOKU_BLACK) {
        lv_label_set_text(s_ui.result_title, "黑方胜利");
    } else if(s_result == GOMOKU_WHITE) {
        lv_label_set_text(s_ui.result_title, "白方胜利");
    } else {
        lv_label_set_text(s_ui.result_title, "平局");
    }

    snprintf(buf, sizeof(buf), "共 %d 手", s_game.moves);
    lv_label_set_text(s_ui.result_sub, buf);

    lv_obj_clear_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void show_online_result(void)
{
    char        buf[96];
    const char *reason = "五连";

    if(strcmp(s_net.reason, "left") == 0) {
        reason = "对手离开";
    } else if(strcmp(s_net.reason, "timeout") == 0) {
        reason = "对手超时";
    } else if(strcmp(s_net.reason, "draw") == 0) {
        reason = "平局";
    }

    if(s_net.winner == 0) {
        lv_label_set_text(s_ui.result_title, "平局");
    } else if(s_net.winner == s_net.seat) {
        lv_label_set_text(s_ui.result_title, "你赢了");
    } else {
        lv_label_set_text(s_ui.result_title, "你输了");
    }

    snprintf(buf, sizeof(buf), "共 %d 手 · %s", s_net.move_count, reason);
    lv_label_set_text(s_ui.result_sub, buf);

    lv_obj_clear_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void schedule_ai(void);

static void do_move(int x, int y)
{
    int win;

    if(s_over || !gomoku_place(&s_game, x, y)) {
        return;
    }

    s_preview_x = -1;
    s_preview_y = -1;

    win = gomoku_check_win(&s_game, x, y);
    if(win != 0) {
        s_over = 1;
        s_result = win;
    } else if(gomoku_full(&s_game)) {
        s_over = 1;
        s_result = 3;
    }

    update_side();

    if(s_over) {
        show_result();
        return;
    }
    if(s_vs_ai && s_game.turn != s_player_seat) {
        schedule_ai();
    }
}

static void ai_timer_cb(lv_timer_t *t)
{
    int x = 0;
    int y = 0;

    s_ai_timer = NULL;
    lv_timer_del(t);

    if(!s_in_match || s_over || !s_vs_ai) {
        return;
    }
    if(s_game.turn == s_player_seat) {
        return;
    }
    if(!gomoku_ai_move(&s_game, s_ai_level, &x, &y)) {
        /* 极端情况：找不到可下的点，按平局收尾，别让棋局卡住 */
        s_over = 1;
        s_result = 3;
        update_side();
        show_result();
        return;
    }
    do_move(x, y);
}

static void schedule_ai(void)
{
    if(s_ai_timer != NULL) {
        lv_timer_del(s_ai_timer);
    }
    s_ai_timer = lv_timer_create(ai_timer_cb, 350, NULL);
}

static void restart_game(void)
{
    gomoku_reset(&s_game);
    s_over = 0;
    s_result = 0;
    s_preview_x = -1;
    s_preview_y = -1;

    lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
    update_side();

    if(s_vs_ai && s_game.turn != s_player_seat) {
        schedule_ai();
    }
}

static void start_game(void)
{
    s_vs_ai = (s_setup_mode == 1);
    s_ai_level = s_setup_level;
    s_player_seat = s_setup_first;
    s_online = 0;
    s_pending_move = 0;

    /* 从联机模式切回本地时，把悔棋/重开/再来一局恢复出来 */
    lv_obj_clear_flag(s_ui.btn_undo, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_ui.btn_restart, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(s_ui.btn_resign, 148);
    lv_obj_clear_flag(s_ui.result_again, LV_OBJ_FLAG_HIDDEN);

    lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
    hide_keyboard();

    gomoku_reset(&s_game);
    s_over = 0;
    s_result = 0;
    s_preview_x = -1;
    s_preview_y = -1;

    show_match();
    update_side();

    if(s_vs_ai && s_game.turn != s_player_seat) {
        schedule_ai();
    }
}

/* ------------------------------ 联机 ------------------------------ */

static void apply_net_moves(void)
{
    while(s_net_applied < s_net.move_count && s_net_applied < GAME_MAX_MOVES) {
        const game_move_t *m = &s_net.moves[s_net_applied];

        if(m->x >= 0 && m->x < GOMOKU_SIZE && m->y >= 0 && m->y < GOMOKU_SIZE &&
           s_game.moves < GOMOKU_CELLS) {
            s_game.cell[m->y][m->x] = (uint8_t)m->seat;
            s_game.hist_x[s_game.moves] = (uint8_t)m->x;
            s_game.hist_y[s_game.moves] = (uint8_t)m->y;
            s_game.hist_seat[s_game.moves] = (uint8_t)m->seat;
            s_game.moves++;
        }
        s_net_applied++;
        s_pending_move = 0;
    }

    if(s_net.turn != 0) {
        s_game.turn = s_net.turn;
    }
}

static void enter_online_match(void)
{
    memset(&s_game, 0, sizeof(s_game));
    s_game.turn = s_net.turn != 0 ? s_net.turn : 1;
    s_net_applied = 0;
    s_pending_move = 0;
    s_over = 0;
    s_result = 0;
    s_preview_x = -1;
    s_preview_y = -1;

    lv_obj_add_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.btn_undo, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.btn_restart, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(s_ui.btn_resign, 464);
    lv_obj_add_flag(s_ui.result_again, LV_OBJ_FLAG_HIDDEN);

    show_match();
    apply_net_moves();
    update_side();
}

/* 落子统一入口：本地直接下，联机发 GMOVE 等服务器确认 */
static void submit_move(int x, int y)
{
    if(!s_online) {
        do_move(x, y);
        return;
    }

    if(s_net.state != GAME_PLAYING || s_net.turn != s_net.seat) {
        return;
    }
    if(s_pending_move) {
        popup_toast("上一手还在确认");
        return;
    }
    if(!game_service_move(s_net.move_count + 1, x, y)) {
        popup_toast("发送失败，请重试");
        return;
    }

    s_pending_move = 1;
    s_preview_x = -1;
    s_preview_y = -1;
    update_side();
}

static void handle_net(void)
{
    /* 快照约 3KB，放静态区避免撑大 UI 线程栈 */
    static game_snapshot_t snap;

    if(!game_service_snapshot(&snap)) {
        return;
    }
    s_net = snap;

    if(snap.error_seq != s_net_err_seq && snap.error != 0) {
        s_net_err_seq = snap.error_seq;
        popup_toast(snap.error_text[0] != '\0' ? snap.error_text : "联机操作失败");
        s_pending_move = 0;

        if(snap.error <= -100) {
            /* 连接类错误：退出联机回大厅 */
            s_online = 0;
            lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
            show_lobby();
            return;
        }
    }

    if(!s_online) {
        return;
    }

    switch(snap.state) {
    case GAME_WAITING:
        lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
        if(!s_in_match) {
            show_waiting(snap.room_code);
        }
        break;

    case GAME_PLAYING:
        if(!s_in_match) {
            enter_online_match();
        }
        lv_obj_add_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN);
        apply_net_moves();
        update_side();
        break;

    case GAME_OVER:
        if(!s_in_match) {
            enter_online_match();
        }
        lv_obj_add_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN);
        apply_net_moves();

        if(!s_over) {
            s_over = 1;
            s_preview_x = -1;
            s_preview_y = -1;
        }
        update_side();

        if(lv_obj_has_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN)) {
            show_online_result();
        }
        break;

    default:
        break;
    }
}

static void net_timer_cb(lv_timer_t *t)
{
    (void)t;
    handle_net();
}

/* ------------------------------ 弹层操作 ------------------------------ */

static void update_setup_style(void)
{
    set_selected(s_ui.setup_pvp, s_setup_mode == 0);
    set_selected(s_ui.setup_ai, s_setup_mode == 1);
    set_selected(s_ui.setup_online, s_setup_mode == 2);

    set_selected(s_ui.setup_level_easy, s_setup_level == GOMOKU_AI_EASY);
    set_selected(s_ui.setup_level_normal, s_setup_level == GOMOKU_AI_NORMAL);
    set_selected(s_ui.setup_level_hard, s_setup_level == GOMOKU_AI_HARD);

    set_selected(s_ui.setup_first_black, s_setup_first == GOMOKU_BLACK);
    set_selected(s_ui.setup_first_white, s_setup_first == GOMOKU_WHITE);

    if(s_setup_mode == 1) {
        lv_obj_clear_flag(s_ui.setup_level_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.setup_level_box, LV_OBJ_FLAG_HIDDEN);
    }

    if(s_setup_mode == 2) {
        lv_obj_add_flag(s_ui.setup_first_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.setup_online_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.setup_local_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.setup_online_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_ui.setup_first_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.setup_online_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.setup_local_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.setup_online_row, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_update_layout(s_ui.setup_overlay);
}

static void open_setup(void)
{
    s_setup_mode = 0;
    s_setup_level = GOMOKU_AI_NORMAL;
    s_setup_first = GOMOKU_BLACK;

    reset_join_step();
    update_setup_style();
    lv_obj_clear_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------ 事件回调 ------------------------------ */

static void back_clicked_cb(lv_event_t *e)
{
    (void)e;

    /* 等待对手时返回 = 取消房间 */
    if(!lv_obj_has_flag(s_ui.waiting, LV_OBJ_FLAG_HIDDEN)) {
        game_service_leave();
        s_online = 0;
        show_lobby();
        return;
    }

    if(s_in_match) {
        if(s_over) {
            lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
            if(s_online) {
                game_service_leave();
                s_online = 0;
            }
            show_lobby();
        } else {
            lv_obj_clear_flag(s_ui.exit_overlay, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    home_screen_close_app(s_ui.screen);
}

static void tab_local_cb(lv_event_t *e)
{
    (void)e;
    if(!s_tab_online) {
        return;
    }
    s_tab_online = 0;
    update_tabs();
}

static void tab_online_cb(lv_event_t *e)
{
    (void)e;
    if(s_tab_online) {
        return;
    }
    s_tab_online = 1;
    update_tabs();
    popup_toast("联机对战准备中");
}

static void gomoku_card_cb(lv_event_t *e)
{
    (void)e;
    open_setup();
}

static void board_clicked_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t  p;
    lv_area_t   area;
    int rx, ry, gx = -1, gy = -1;

    if(indev == NULL || s_over) {
        return;
    }
    if(s_online) {
        if(s_net.state != GAME_PLAYING || s_net.turn != s_net.seat || s_pending_move) {
            return;
        }
    } else if(s_vs_ai && s_game.turn != s_player_seat) {
        return;
    }

    lv_indev_get_point(indev, &p);
    lv_obj_get_coords(s_ui.board, &area);
    rx = p.x - area.x1;
    ry = p.y - area.y1;

    for(int i = 0; i < GOMOKU_SIZE; i++) {
        int c = B_PAD + i * B_STEP;
        if(rx >= c - B_STEP / 2 && rx <= c + B_STEP / 2) {
            gx = i;
        }
        if(ry >= c - B_STEP / 2 && ry <= c + B_STEP / 2) {
            gy = i;
        }
    }
    if(gx < 0 || gy < 0 || s_game.cell[gy][gx] != GOMOKU_EMPTY) {
        return;
    }

    if(s_preview_x == gx && s_preview_y == gy) {
        submit_move(gx, gy);
        return;
    }

    s_preview_x = gx;
    s_preview_y = gy;
    update_side();
}

static void confirm_cb(lv_event_t *e)
{
    (void)e;

    if(s_preview_x < 0) {
        return;
    }
    submit_move(s_preview_x, s_preview_y);
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;

    s_preview_x = -1;
    s_preview_y = -1;
    update_side();
}

static void undo_cb(lv_event_t *e)
{
    (void)e;

    if(s_over || s_game.moves <= 0) {
        return;
    }

    if(s_vs_ai) {
        /* 退到轮到自己：AI 模式下最多退两手 */
        gomoku_undo(&s_game);
        if(s_game.turn != s_player_seat && s_game.moves > 0) {
            gomoku_undo(&s_game);
        }
    } else {
        gomoku_undo(&s_game);
    }

    s_preview_x = -1;
    s_preview_y = -1;
    update_side();
}

static void restart_cb(lv_event_t *e)
{
    (void)e;

    if(s_ai_timer != NULL) {
        lv_timer_del(s_ai_timer);
        s_ai_timer = NULL;
    }
    restart_game();
}

static void resign_cb(lv_event_t *e)
{
    (void)e;

    if(s_over) {
        return;
    }

    if(s_online) {
        /* 联机认输 = 离开房间，服务端判对手胜 */
        game_service_leave();
        s_online = 0;
        lv_obj_add_flag(s_ui.exit_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
        show_lobby();
        popup_toast("已认输");
        return;
    }

    /* 认输方判负：人机模式是玩家认输，双人模式是当前该走的一方认输 */
    s_result = s_vs_ai ? (3 - s_player_seat) : (3 - s_game.turn);
    s_over = 1;
    update_side();
    show_result();
}

static void setup_pvp_cb(lv_event_t *e)
{
    (void)e;
    s_setup_mode = 0;
    reset_join_step();
    update_setup_style();
}

static void setup_ai_cb(lv_event_t *e)
{
    (void)e;
    s_setup_mode = 1;
    reset_join_step();
    update_setup_style();
}

static void setup_online_cb(lv_event_t *e)
{
    (void)e;
    s_setup_mode = 2;
    reset_join_step();
    update_setup_style();
}

static void setup_create_cb(lv_event_t *e)
{
    const char *nick;

    (void)e;

    nick = lv_textarea_get_text(s_ui.setup_nick);
    if(nick == NULL || nick[0] == '\0') {
        popup_toast("请先填昵称");
        return;
    }

    reset_join_step();
    hide_keyboard();
    s_online = 1;
    s_pending_move = 0;
    s_net_err_seq = 0;

    if(!game_service_create(nick)) {
        s_online = 0;
        popup_toast("请求发送失败");
    }
}

static void setup_join_cb(lv_event_t *e)
{
    const char *nick;
    const char *code;

    (void)e;

    nick = lv_textarea_get_text(s_ui.setup_nick);
    if(nick == NULL || nick[0] == '\0') {
        popup_toast("请先填昵称");
        return;
    }

    /* 第一次点：只展开房间码输入框；第二次点：带着房间码加入 */
    if(!s_join_step) {
        s_join_step = 1;
        lv_obj_clear_flag(s_ui.setup_code_box, LV_OBJ_FLAG_HIDDEN);
        set_button_text(s_ui.setup_join, "确认加入");
        lv_obj_update_layout(s_ui.setup_overlay);

        lv_keyboard_set_mode(s_ui.keyboard, LV_KEYBOARD_MODE_NUMBER);
        lv_keyboard_set_textarea(s_ui.keyboard, s_ui.setup_code);
        lv_obj_clear_flag(s_ui.keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_ui.keyboard);
        return;
    }

    code = lv_textarea_get_text(s_ui.setup_code);
    if(code == NULL || strlen(code) != GAME_ROOM_CODE_LEN) {
        popup_toast("请输入 4 位房间码");
        return;
    }

    hide_keyboard();
    s_online = 1;
    s_pending_move = 0;
    s_net_err_seq = 0;

    if(!game_service_join(code, nick)) {
        s_online = 0;
        popup_toast("请求发送失败");
    }
}

static void setup_cancel_online_cb(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
    reset_join_step();
    lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
    s_setup_mode = 0;
    update_setup_style();
}

static void setup_level_cb(lv_event_t *e)
{
    s_setup_level = (int)(intptr_t)lv_event_get_user_data(e);
    update_setup_style();
}

static void setup_first_cb(lv_event_t *e)
{
    s_setup_first = (int)(intptr_t)lv_event_get_user_data(e);
    update_setup_style();
}

static void setup_start_cb(lv_event_t *e)
{
    (void)e;
    start_game();
}

static void setup_cancel_cb(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
    lv_obj_add_flag(s_ui.setup_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void result_again_cb(lv_event_t *e)
{
    (void)e;
    restart_game();
}

static void result_back_cb(lv_event_t *e)
{
    (void)e;

    if(s_online) {
        game_service_leave();
        s_online = 0;
    }

    lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
    show_lobby();
}

static void exit_continue_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_add_flag(s_ui.exit_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void exit_leave_cb(lv_event_t *e)
{
    (void)e;

    if(s_ai_timer != NULL) {
        lv_timer_del(s_ai_timer);
        s_ai_timer = NULL;
    }

    if(s_online) {
        game_service_leave();
        s_online = 0;
    }

    lv_obj_add_flag(s_ui.exit_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.result_overlay, LV_OBJ_FLAG_HIDDEN);
    show_lobby();
}

static void waiting_cancel_cb(lv_event_t *e)
{
    (void)e;
    game_service_leave();
    s_online = 0;
    show_lobby();
}

static void online_input_focus_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);

    lv_keyboard_set_mode(s_ui.keyboard,
                         ta == s_ui.setup_code ? LV_KEYBOARD_MODE_NUMBER
                                               : LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(s_ui.keyboard, ta);
    lv_obj_clear_flag(s_ui.keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.keyboard);
}

/* 房间码满 4 位自动收起键盘，避免键盘挡住“确认加入” */
static void code_changed_cb(lv_event_t *e)
{
    const char *code;

    (void)e;

    if(!s_join_step) {
        return;
    }

    code = lv_textarea_get_text(s_ui.setup_code);
    if(code != NULL && strlen(code) == GAME_ROOM_CODE_LEN) {
        hide_keyboard();
    }
}

static void game_keyboard_cb(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_ai_timer != NULL) {
        lv_timer_del(s_ai_timer);
        s_ai_timer = NULL;
    }
    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    if(s_net_timer != NULL) {
        lv_timer_del(s_net_timer);
        s_net_timer = NULL;
    }

    game_service_abort();

    memset(&s_ui, 0, sizeof(s_ui));
    memset(&s_game, 0, sizeof(s_game));
    memset(&s_net, 0, sizeof(s_net));
    s_in_match = 0;
    s_tab_online = 0;
    s_over = 0;
    s_result = 0;
    s_preview_x = -1;
    s_preview_y = -1;
    s_online = 0;
    s_net_applied = 0;
    s_pending_move = 0;
    s_net_err_seq = 0;
}

/* ------------------------------ 初始化 ------------------------------ */

void game_page_event_init(const game_page_ui_t *ui)
{
    s_ui = *ui;

    memset(&s_game, 0, sizeof(s_game));
    memset(&s_net, 0, sizeof(s_net));
    s_in_match = 0;
    s_tab_online = 0;
    s_over = 0;
    s_result = 0;
    s_preview_x = -1;
    s_preview_y = -1;
    s_vs_ai = 0;
    s_setup_mode = 0;
    s_setup_level = GOMOKU_AI_NORMAL;
    s_setup_first = GOMOKU_BLACK;
    s_online = 0;
    s_net_applied = 0;
    s_pending_move = 0;
    s_net_err_seq = 0;
    s_ai_timer = NULL;
    s_toast_timer = NULL;
    s_net_timer = NULL;

    lv_obj_add_event_cb(s_ui.back_btn, back_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.tab_local, tab_local_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.tab_online, tab_online_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.card_gomoku, gomoku_card_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.board, board_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_ui.board, board_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.btn_confirm, confirm_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.btn_cancel, cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.btn_undo, undo_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.btn_restart, restart_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.btn_resign, resign_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.setup_pvp, setup_pvp_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_ai, setup_ai_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_online, setup_online_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_level_easy, setup_level_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)GOMOKU_AI_EASY);
    lv_obj_add_event_cb(s_ui.setup_level_normal, setup_level_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)GOMOKU_AI_NORMAL);
    lv_obj_add_event_cb(s_ui.setup_level_hard, setup_level_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)GOMOKU_AI_HARD);
    lv_obj_add_event_cb(s_ui.setup_first_black, setup_first_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)GOMOKU_BLACK);
    lv_obj_add_event_cb(s_ui.setup_first_white, setup_first_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)GOMOKU_WHITE);
    lv_obj_add_event_cb(s_ui.setup_start, setup_start_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_cancel, setup_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_create, setup_create_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_join, setup_join_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.setup_cancel_online, setup_cancel_online_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.setup_nick, online_input_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.setup_code, online_input_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_ui.setup_nick, online_input_focus_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.setup_code, online_input_focus_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ui.setup_code, code_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_ui.keyboard, game_keyboard_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ui.keyboard, game_keyboard_cb, LV_EVENT_CANCEL, NULL);

    lv_obj_add_event_cb(s_ui.waiting_cancel, waiting_cancel_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.result_again, result_again_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.result_back, result_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.exit_continue, exit_continue_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.exit_leave, exit_leave_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    game_service_init();
    s_net_timer = lv_timer_create(net_timer_cb, 300, NULL);

    gomoku_reset(&s_game);
    show_lobby();
    update_tabs();
    update_setup_style();
}
