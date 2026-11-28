/**
 * @file game_page.c
 * @brief 游戏页布局：大厅卡片、五子棋对局区、三个弹层
 *
 * 本文件只负责创建控件；棋盘绘制、交互和 AI 回合都在 game_page_event.c。
 * 所有中文文案使用 16px 字体：24px 字体只收录了大厅标题用到的字。
 */

#include "../include/game_page.h"
#include "../include/game_service.h"
#include "../include/ui_fonts.h"

#include <string.h>

#define HEADER_H  72
#define PAGE_BG   0x0f1115
#define CARD_BG   0x1b1f26
#define FIELD_BG  0x232830
#define MUTED     0x9aa0a6
#define DISABLED  0x8d939b
#define ACCENT    0x26a69a

/* 棋盘：15 路，格距 30px，外留 30px */
#define BOARD_X   16
#define BOARD_Y   96
#define BOARD_W   480
#define BOARD_H   480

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

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &SourceHanSansCN_Medium_16, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int w, int h, uint32_t bg)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);

    lv_obj_t *label = make_label(btn, text, 0xffffff);
    lv_obj_center(label);

    return btn;
}

static lv_obj_t *make_ghost_button(lv_obj_t *parent, const char *text, int w, int h)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_20, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_40, LV_STATE_PRESSED);

    lv_obj_t *label = make_label(btn, text, 0xffffff);
    lv_obj_center(label);

    return btn;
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
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);

    return o;
}

/* 弹层里的横向按钮行 */
static lv_obj_t *make_row(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, h);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);
    return row;
}

/* ------------------------------ 顶栏 ------------------------------ */

static void create_header(lv_obj_t *scr, const app_def_t *app, game_page_ui_t *ui)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, lv_pct(100), HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = lv_btn_create(bar);
    lv_obj_set_size(back, 56, 56);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(back, 0, 0);

    lv_obj_t *arrow = lv_label_create(back);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    ui->title = lv_label_create(bar);
    lv_label_set_text(ui->title, "游戏");
    lv_obj_set_style_text_font(ui->title, &SourceHanSansCN_Medium_24, 0);
    lv_obj_set_style_text_color(ui->title, lv_color_white(), 0);
    lv_obj_align(ui->title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 24px 字体没有“棋”字，对局标题单独用 16px 显示 */
    ui->match_title = make_label(bar, "五子棋", 0xffffff);
    lv_obj_align(ui->match_title, LV_ALIGN_LEFT_MID, 76, 0);
    lv_obj_add_flag(ui->match_title, LV_OBJ_FLAG_HIDDEN);

    ui->tab_local = make_ghost_button(bar, "本地", 88, 40);
    lv_obj_align(ui->tab_local, LV_ALIGN_RIGHT_MID, -112, 0);
    /* 联机还没实现，模式切换先收起来，等联机做完再显示 */
    lv_obj_add_flag(ui->tab_local, LV_OBJ_FLAG_HIDDEN);

    ui->tab_online = make_ghost_button(bar, "联机", 88, 40);
    lv_obj_align(ui->tab_online, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_add_flag(ui->tab_online, LV_OBJ_FLAG_HIDDEN);

    ui->back_btn = back;
}

/* ------------------------------ 大厅 ------------------------------ */

static void add_game_card(lv_obj_t *parent, int x, int y,
                          const char *name, const char *meta,
                          const char *symbol, int enabled,
                          lv_obj_t **out)
{
    lv_obj_t *card = make_card(parent, x, y, 320, 200, 0);
    if(enabled) {
        lv_obj_set_style_bg_color(card, lv_color_hex(0x223036), 0);
    }

    lv_obj_t *ico = lv_obj_create(card);
    lv_obj_remove_style_all(ico);
    lv_obj_set_pos(ico, 20, 20);
    lv_obj_set_size(ico, 56, 56);
    lv_obj_set_style_radius(ico, 14, 0);
    lv_obj_set_style_bg_color(ico, lv_color_hex(enabled ? ACCENT : 0x2a2f37), 0);
    lv_obj_set_style_bg_opa(ico, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ico, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *icon = lv_label_create(ico);
    lv_label_set_text(icon, symbol);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(enabled ? 0xffffff : 0x6b727b), 0);
    lv_obj_center(icon);

    lv_obj_t *name_label = make_label(card, name, enabled ? 0xffffff : DISABLED);
    lv_obj_set_pos(name_label, 88, 26);
    lv_obj_set_width(name_label, 200);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_DOT);

    lv_obj_t *meta_label = make_label(card, meta, MUTED);
    lv_obj_set_pos(meta_label, 88, 58);
    lv_obj_set_width(meta_label, 200);
    lv_label_set_long_mode(meta_label, LV_LABEL_LONG_DOT);

    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, 116, 32);
    lv_obj_set_pos(badge, 20, 148);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(enabled ? ACCENT : 0x3a4048), 0);
    lv_obj_clear_flag(badge, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *badge_label = make_label(badge, enabled ? "可玩" : "敬请期待",
                                       enabled ? ACCENT : 0x6b727b);
    lv_obj_center(badge_label);

    if(enabled) {
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(card, LV_OPA_80, LV_STATE_PRESSED);
        if(out != NULL) {
            *out = card;
        }
    } else {
        lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void create_lobby(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *lobby = lv_obj_create(scr);
    lv_obj_remove_style_all(lobby);
    lv_obj_set_size(lobby, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(lobby, 0, 0);
    lv_obj_clear_flag(lobby, LV_OBJ_FLAG_SCROLLABLE);
    /* 全屏容器默认可点击，会挡住顶栏按钮，这里必须清掉 */
    lv_obj_clear_flag(lobby, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *grid = lv_obj_create(lobby);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(grid, 0, 0);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_CLICKABLE);

    /* 大厅只放已经做完的游戏；未完成的等实现后再加进来 */
    add_game_card(grid, 352, 236, "五子棋", "本地 · 双人 / 人机", LV_SYMBOL_PLAY, 1,
                  &ui->card_gomoku);

    ui->online_hint = make_label(lobby, "联机服务准备中\n房间码对战即将开放", MUTED);
    lv_obj_set_width(ui->online_hint, 600);
    lv_obj_set_style_text_align(ui->online_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ui->online_hint, LV_ALIGN_TOP_MID, 0, 300);
    lv_obj_add_flag(ui->online_hint, LV_OBJ_FLAG_HIDDEN);

    ui->lobby = lobby;
    ui->lobby_grid = grid;
}

/* ------------------------------ 对局 ------------------------------ */

static void create_match(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *match = lv_obj_create(scr);
    lv_obj_remove_style_all(match);
    lv_obj_set_size(match, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(match, 0, 0);
    lv_obj_clear_flag(match, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(match, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(match, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *board = lv_obj_create(match);
    lv_obj_remove_style_all(board);
    lv_obj_set_pos(board, BOARD_X, BOARD_Y);
    lv_obj_set_size(board, BOARD_W, BOARD_H);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(board, LV_OBJ_FLAG_CLICKABLE);
    ui->board = board;

    lv_obj_t *side = make_card(match, 512, 88, 496, 496, 16);

    ui->mode_label = make_label(side, "双人同屏", 0xffffff);
    lv_obj_set_pos(ui->mode_label, 0, 0);
    lv_obj_set_width(ui->mode_label, 464);
    lv_label_set_long_mode(ui->mode_label, LV_LABEL_LONG_DOT);

    ui->mode_sub = make_label(side, "黑方先手", MUTED);
    lv_obj_set_pos(ui->mode_sub, 0, 32);
    lv_obj_set_width(ui->mode_sub, 464);

    ui->turn_dot = lv_obj_create(side);
    lv_obj_remove_style_all(ui->turn_dot);
    lv_obj_set_pos(ui->turn_dot, 0, 90);
    lv_obj_set_size(ui->turn_dot, 12, 12);
    lv_obj_set_style_radius(ui->turn_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ui->turn_dot, lv_color_hex(ACCENT), 0);
    lv_obj_set_style_bg_opa(ui->turn_dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ui->turn_dot, LV_OBJ_FLAG_SCROLLABLE);

    ui->turn_label = make_label(side, "轮到你", 0xffffff);
    lv_obj_set_pos(ui->turn_label, 24, 82);

    ui->move_label = make_label(side, "手数 0", MUTED);
    lv_obj_set_pos(ui->move_label, 0, 124);
    lv_obj_set_width(ui->move_label, 464);
    lv_obj_set_height(ui->move_label, 110);
    lv_label_set_long_mode(ui->move_label, LV_LABEL_LONG_WRAP);

    ui->tip_label = make_label(side, "点棋盘选点，再点一次确认", MUTED);
    lv_obj_set_pos(ui->tip_label, 0, 244);
    lv_obj_set_width(ui->tip_label, 464);
    lv_obj_set_height(ui->tip_label, 56);
    lv_label_set_long_mode(ui->tip_label, LV_LABEL_LONG_WRAP);

    lv_obj_t *actions = lv_obj_create(side);
    lv_obj_remove_style_all(actions);
    lv_obj_set_pos(actions, 0, 384);
    lv_obj_set_size(actions, 464, 64);
    lv_obj_clear_flag(actions, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(actions, 10, 0);

    ui->btn_undo = make_button(actions, "悔棋", 148, 64, FIELD_BG);
    ui->btn_restart = make_button(actions, "重开", 148, 64, FIELD_BG);
    ui->btn_resign = make_button(actions, "认输", 148, 64, FIELD_BG);
    ui->action_row = actions;

    lv_obj_t *confirm = lv_obj_create(side);
    lv_obj_remove_style_all(confirm);
    lv_obj_set_pos(confirm, 0, 384);
    lv_obj_set_size(confirm, 464, 64);
    lv_obj_clear_flag(confirm, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(confirm, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(confirm, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(confirm, 12, 0);
    lv_obj_add_flag(confirm, LV_OBJ_FLAG_HIDDEN);

    ui->btn_confirm = make_button(confirm, "确认落子", 226, 64, ACCENT);
    ui->btn_cancel = make_button(confirm, "取消", 226, 64, FIELD_BG);
    ui->confirm_row = confirm;

    ui->match = match;
}

/* ------------------------------ 弹层 ------------------------------ */

static lv_obj_t *make_input(lv_obj_t *parent, const char *placeholder, int w, int h)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, w, h);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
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
    lv_obj_set_style_text_font(ta, &SourceHanSansCN_Medium_16, LV_PART_TEXTAREA_PLACEHOLDER);

    return ta;
}

static void create_setup_overlay(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 600, LV_SIZE_CONTENT);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    make_label(card, "五子棋 · 新对局", 0xffffff);

    make_label(card, "对手", MUTED);

    lv_obj_t *mode_row = make_row(card, 560, 56);
    ui->setup_pvp = make_button(mode_row, "双人同屏", 178, 56, FIELD_BG);
    ui->setup_ai = make_button(mode_row, "人机", 178, 56, FIELD_BG);
    ui->setup_online = make_button(mode_row, "联机", 178, 56, FIELD_BG);

    lv_obj_t *level_box = lv_obj_create(card);
    lv_obj_remove_style_all(level_box);
    lv_obj_set_size(level_box, 560, LV_SIZE_CONTENT);
    lv_obj_clear_flag(level_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(level_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(level_box, 12, 0);

    make_label(level_box, "AI 难度", MUTED);

    lv_obj_t *level_row = make_row(level_box, 560, 56);
    ui->setup_level_easy = make_button(level_row, "简单", 168, 56, FIELD_BG);
    ui->setup_level_normal = make_button(level_row, "普通", 168, 56, FIELD_BG);
    ui->setup_level_hard = make_button(level_row, "困难", 168, 56, FIELD_BG);
    ui->setup_level_box = level_box;

    lv_obj_t *first_box = lv_obj_create(card);
    lv_obj_remove_style_all(first_box);
    lv_obj_set_size(first_box, 560, LV_SIZE_CONTENT);
    lv_obj_clear_flag(first_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(first_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(first_box, 12, 0);

    make_label(first_box, "先手", MUTED);

    lv_obj_t *first_row = make_row(first_box, 560, 56);
    ui->setup_first_black = make_button(first_row, "我执黑", 264, 56, FIELD_BG);
    ui->setup_first_white = make_button(first_row, "我执白", 264, 56, FIELD_BG);
    ui->setup_first_box = first_box;

    /* 联机：昵称 + 房间码 */
    lv_obj_t *online_box = lv_obj_create(card);
    lv_obj_remove_style_all(online_box);
    lv_obj_set_size(online_box, 560, LV_SIZE_CONTENT);
    lv_obj_clear_flag(online_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(online_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(online_box, 8, 0);

    make_label(online_box, "昵称", MUTED);
    ui->setup_nick = make_input(online_box, "player", 560, 48);
    lv_textarea_set_max_length(ui->setup_nick, 8);
    lv_textarea_set_text(ui->setup_nick, "player");
    lv_textarea_set_accepted_chars(ui->setup_nick,
                                   "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");

    /* 房间码只在“加入房间”时出现，建房由服务端生成，不需要填 */
    lv_obj_t *code_box = lv_obj_create(online_box);
    lv_obj_remove_style_all(code_box);
    lv_obj_set_size(code_box, 560, LV_SIZE_CONTENT);
    lv_obj_clear_flag(code_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(code_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(code_box, 8, 0);
    lv_obj_add_flag(code_box, LV_OBJ_FLAG_HIDDEN);

    make_label(code_box, "房间码（对方告诉你的 4 位数字）", MUTED);
    ui->setup_code = make_input(code_box, "输入 4 位房间码", 560, 48);
    lv_textarea_set_max_length(ui->setup_code, GAME_ROOM_CODE_LEN);
    lv_textarea_set_accepted_chars(ui->setup_code, "0123456789");
    ui->setup_code_box = code_box;
    ui->setup_online_box = online_box;

    /* 本地模式：开始 / 取消 */
    lv_obj_t *local_row = lv_obj_create(card);
    lv_obj_remove_style_all(local_row);
    lv_obj_set_size(local_row, 560, 64);
    lv_obj_clear_flag(local_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(local_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(local_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(local_row, 12, 0);

    ui->setup_start = make_button(local_row, "开始对局", 274, 64, ACCENT);
    ui->setup_cancel = make_button(local_row, "取消", 274, 64, FIELD_BG);
    ui->setup_local_row = local_row;

    /* 联机模式：创建 / 加入 / 取消 */
    lv_obj_t *online_row = lv_obj_create(card);
    lv_obj_remove_style_all(online_row);
    lv_obj_set_size(online_row, 560, 64);
    lv_obj_clear_flag(online_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(online_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(online_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(online_row, 12, 0);
    lv_obj_add_flag(online_row, LV_OBJ_FLAG_HIDDEN);

    ui->setup_create = make_button(online_row, "创建房间", 178, 64, ACCENT);
    ui->setup_join = make_button(online_row, "加入房间", 178, 64, ACCENT);
    ui->setup_cancel_online = make_button(online_row, "取消", 178, 64, FIELD_BG);
    ui->setup_online_row = online_row;

    ui->setup_overlay = overlay;
}

static void create_waiting(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *waiting = lv_obj_create(scr);
    lv_obj_remove_style_all(waiting);
    lv_obj_set_size(waiting, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(waiting, 0, 0);
    lv_obj_clear_flag(waiting, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(waiting, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *card = lv_obj_create(waiting);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 620, 360);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    make_label(card, "等待对手加入", 0xffffff);

    ui->waiting_code = lv_label_create(card);
    lv_label_set_text(ui->waiting_code, "0000");
    lv_obj_set_style_text_font(ui->waiting_code, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ui->waiting_code, lv_color_hex(ACCENT), 0);

    lv_obj_t *hint = make_label(card, "把房间码告诉对方，对方在五子棋开局里输入即可加入", MUTED);
    lv_obj_set_width(hint, 540);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);

    ui->waiting_cancel = make_button(card, "取消", 220, 64, FIELD_BG);

    ui->waiting = waiting;
}

static void create_keyboard(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_obj_set_size(kb, 1024, 220);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);

    ui->keyboard = kb;
}

static void create_result_overlay(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 480, LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    ui->result_title = make_label(card, "黑方胜", 0xffffff);
    lv_obj_set_width(ui->result_title, 440);
    lv_obj_set_style_text_align(ui->result_title, LV_TEXT_ALIGN_CENTER, 0);

    ui->result_sub = make_label(card, "共 0 手", MUTED);
    lv_obj_set_width(ui->result_sub, 440);
    lv_obj_set_style_text_align(ui->result_sub, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 440, 64);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);

    ui->result_again = make_button(row, "再来一局", 210, 64, ACCENT);
    ui->result_back = make_button(row, "回大厅", 210, 64, FIELD_BG);

    ui->result_overlay = overlay;
}

static void create_exit_overlay(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *overlay = make_overlay(scr);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 480, LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    make_label(card, "对局还没结束", 0xffffff);
    make_label(card, "现在退出会判负", MUTED);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 440, 64);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);

    ui->exit_continue = make_button(row, "继续下棋", 210, 64, ACCENT);
    ui->exit_leave = make_button(row, "退出", 210, 64, FIELD_BG);

    ui->exit_overlay = overlay;
}

static void create_toast(lv_obj_t *scr, game_page_ui_t *ui)
{
    lv_obj_t *toast = lv_obj_create(scr);
    lv_obj_remove_style_all(toast);
    lv_obj_set_size(toast, 400, 48);
    lv_obj_align(toast, LV_ALIGN_TOP_MID, 0, 240);
    lv_obj_set_style_bg_color(toast, lv_color_hex(0x8e2f2f), 0);
    lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(toast, 10, 0);
    lv_obj_clear_flag(toast, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);

    ui->toast_label = make_label(toast, "", 0xffffff);
    lv_obj_set_width(ui->toast_label, 360);
    lv_label_set_long_mode(ui->toast_label, LV_LABEL_LONG_DOT);
    lv_obj_center(ui->toast_label);

    ui->toast = toast;
}

/* ------------------------------ 入口 ------------------------------ */

lv_obj_t *game_page_create(const app_def_t *app)
{
    static game_page_ui_t ui;   /* 事件层要长期持有，放静态区 */

    memset(&ui, 0, sizeof(ui));
    ui.color = app->color;

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(PAGE_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui.screen = scr;

    create_header(scr, app, &ui);
    create_lobby(scr, &ui);
    create_match(scr, &ui);
    create_setup_overlay(scr, &ui);
    create_result_overlay(scr, &ui);
    create_exit_overlay(scr, &ui);
    create_waiting(scr, &ui);
    create_toast(scr, &ui);
    create_keyboard(scr, &ui);

    game_page_event_init(&ui);

    return scr;
}
