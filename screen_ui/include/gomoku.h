/**
 * @file gomoku.h
 * @brief 五子棋规则与本地 AI（不依赖 LVGL，可单独测试）
 *
 * 棋盘坐标：x 为列、y 为行，范围 0~14；落子后 turn 自动切换。
 */

#ifndef GOMOKU_H
#define GOMOKU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GOMOKU_SIZE  15
#define GOMOKU_CELLS (GOMOKU_SIZE * GOMOKU_SIZE)

#define GOMOKU_EMPTY 0
#define GOMOKU_BLACK 1
#define GOMOKU_WHITE 2

/* AI 难度 */
#define GOMOKU_AI_EASY   1
#define GOMOKU_AI_NORMAL 2
#define GOMOKU_AI_HARD   3

typedef struct {
    uint8_t cell[GOMOKU_SIZE][GOMOKU_SIZE];
    uint8_t hist_x[GOMOKU_CELLS];
    uint8_t hist_y[GOMOKU_CELLS];
    uint8_t hist_seat[GOMOKU_CELLS];
    int     moves;
    int     turn;              /* 当前该走的一方：BLACK / WHITE */
} gomoku_t;

/** 清空棋盘，黑方先手。 */
void gomoku_reset(gomoku_t *g);

/** 落子；成功返回 1，坐标非法或已有子返回 0。 */
int gomoku_place(gomoku_t *g, int x, int y);

/** 悔棋一手；成功返回 1，没有棋子可退返回 0。 */
int gomoku_undo(gomoku_t *g);

/** 检查 (x,y) 这手是否连成五子；返回 0 无、BLACK / WHITE 胜。 */
int gomoku_check_win(const gomoku_t *g, int x, int y);

/** 棋盘是否已下满。 */
int gomoku_full(const gomoku_t *g);

/**
 * 计算 AI 落子点。
 * level 取 GOMOKU_AI_EASY / NORMAL / HARD；成功返回 1 并写入 out_x/out_y。
 */
int gomoku_ai_move(gomoku_t *g, int level, int *out_x, int *out_y);

#ifdef __cplusplus
}
#endif

#endif /* GOMOKU_H */
