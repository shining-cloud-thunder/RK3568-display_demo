/**
 * @file gomoku.c
 * @brief 五子棋规则 + 本地 AI 实现
 *
 * AI 思路（由易到难）：
 *   - 只在已有棋子两格内的空点里选，减少计算量；
 *   - 能一步赢就直接赢，对方能一步赢就先堵；
 *   - 普通难度用“连子数 + 两端开放度”打分，攻守加权；
 *   - 困难难度额外模拟落子后对手的最大威胁并扣分，避免送活三/活四。
 */

#include "../include/gomoku.h"

#include <stdlib.h>
#include <string.h>

#define WIN_SCORE 1000000L

static int in_board(int x, int y)
{
    return x >= 0 && x < GOMOKU_SIZE && y >= 0 && y < GOMOKU_SIZE;
}

void gomoku_reset(gomoku_t *g)
{
    if(g == NULL) {
        return;
    }

    memset(g, 0, sizeof(*g));
    g->turn = GOMOKU_BLACK;
}

int gomoku_place(gomoku_t *g, int x, int y)
{
    if(g == NULL || !in_board(x, y)) {
        return 0;
    }
    if(g->cell[y][x] != GOMOKU_EMPTY) {
        return 0;
    }
    if(g->moves >= GOMOKU_CELLS) {
        return 0;
    }

    g->cell[y][x] = (uint8_t)g->turn;
    g->hist_x[g->moves] = (uint8_t)x;
    g->hist_y[g->moves] = (uint8_t)y;
    g->hist_seat[g->moves] = (uint8_t)g->turn;
    g->moves++;

    g->turn = (g->turn == GOMOKU_BLACK) ? GOMOKU_WHITE : GOMOKU_BLACK;
    return 1;
}

int gomoku_undo(gomoku_t *g)
{
    int x, y, seat;

    if(g == NULL || g->moves <= 0) {
        return 0;
    }

    g->moves--;
    x = g->hist_x[g->moves];
    y = g->hist_y[g->moves];
    seat = g->hist_seat[g->moves];
    g->cell[y][x] = GOMOKU_EMPTY;
    g->turn = seat;
    return 1;
}

/* 从 (x,y) 沿 (dx,dy) 数同色连子，最多数 5 个就够了 */
static int count_line(const gomoku_t *g, int x, int y, int dx, int dy, int seat)
{
    int n = 0;
    int cx = x + dx;
    int cy = y + dy;

    while(in_board(cx, cy) && g->cell[cy][cx] == seat) {
        n++;
        if(n >= 5) {
            break;
        }
        cx += dx;
        cy += dy;
    }

    return n;
}

int gomoku_check_win(const gomoku_t *g, int x, int y)
{
    static const int dx[4] = {1, 0, 1, 1};
    static const int dy[4] = {0, 1, 1, -1};
    int seat;

    if(g == NULL || !in_board(x, y)) {
        return 0;
    }

    seat = g->cell[y][x];
    if(seat == GOMOKU_EMPTY) {
        return 0;
    }

    for(int i = 0; i < 4; i++) {
        int n = 1 + count_line(g, x, y, dx[i], dy[i], seat)
                  + count_line(g, x, y, -dx[i], -dy[i], seat);
        if(n >= 5) {
            return seat;
        }
    }

    return 0;
}

int gomoku_full(const gomoku_t *g)
{
    return g != NULL && g->moves >= GOMOKU_CELLS;
}

/* ------------------------------ AI ------------------------------ */

typedef struct {
    int  x;
    int  y;
    long score;
} ai_cand_t;

static ai_cand_t s_cands[GOMOKU_CELLS];
static int       s_cand_count;

/* 假设 (x,y) 已经落了一颗 seat 的棋子，统计该方向连子数与两端开放数 */
static void line_shape(const gomoku_t *g, int x, int y, int dx, int dy, int seat,
                       int *count, int *open)
{
    int n = 1;
    int opens = 0;
    int cx = x + dx;
    int cy = y + dy;

    while(in_board(cx, cy) && g->cell[cy][cx] == seat) {
        n++;
        cx += dx;
        cy += dy;
    }
    if(in_board(cx, cy) && g->cell[cy][cx] == GOMOKU_EMPTY) {
        opens++;
    }

    cx = x - dx;
    cy = y - dy;
    while(in_board(cx, cy) && g->cell[cy][cx] == seat) {
        n++;
        cx -= dx;
        cy -= dy;
    }
    if(in_board(cx, cy) && g->cell[cy][cx] == GOMOKU_EMPTY) {
        opens++;
    }

    *count = n;
    *open = opens;
}

static long shape_score(int count, int open)
{
    if(count >= 5) {
        return WIN_SCORE;
    }
    if(count == 4) {
        return open == 2 ? 120000L : (open == 1 ? 12000L : 0L);
    }
    if(count == 3) {
        return open == 2 ? 8000L : (open == 1 ? 800L : 0L);
    }
    if(count == 2) {
        return open == 2 ? 600L : (open == 1 ? 80L : 0L);
    }
    if(count == 1) {
        return open == 2 ? 40L : 10L;
    }
    return 0L;
}

/* 在 (x,y) 落 seat 后，四个方向合起来值多少分 */
static long point_score(const gomoku_t *g, int x, int y, int seat)
{
    static const int dx[4] = {1, 0, 1, 1};
    static const int dy[4] = {0, 1, 1, -1};
    long total = 0;

    for(int i = 0; i < 4; i++) {
        int count = 0;
        int open = 0;
        line_shape(g, x, y, dx[i], dy[i], seat, &count, &open);
        total += shape_score(count, open);
    }

    /* 轻微的中心偏好，避免贴着边角乱下 */
    total += 14 - (abs(x - 7) + abs(y - 7));
    return total;
}

static int near_stone(const gomoku_t *g, int x, int y, int dist)
{
    for(int dy = -dist; dy <= dist; dy++) {
        for(int dx = -dist; dx <= dist; dx++) {
            int nx = x + dx;
            int ny = y + dy;
            if(!in_board(nx, ny)) {
                continue;
            }
            if(g->cell[ny][nx] != GOMOKU_EMPTY) {
                return 1;
            }
        }
    }
    return 0;
}

int gomoku_ai_move(gomoku_t *g, int level, int *out_x, int *out_y)
{
    int seat;
    int opp;
    int best_i = 0;

    if(g == NULL || out_x == NULL || out_y == NULL) {
        return 0;
    }
    if(g->moves >= GOMOKU_CELLS) {
        return 0;
    }

    seat = g->turn;
    opp = (seat == GOMOKU_BLACK) ? GOMOKU_WHITE : GOMOKU_BLACK;

    /* 开局第一手直接下天元 */
    if(g->moves == 0) {
        *out_x = GOMOKU_SIZE / 2;
        *out_y = GOMOKU_SIZE / 2;
        return 1;
    }

    s_cand_count = 0;
    for(int y = 0; y < GOMOKU_SIZE; y++) {
        for(int x = 0; x < GOMOKU_SIZE; x++) {
            if(g->cell[y][x] != GOMOKU_EMPTY || !near_stone(g, x, y, 2)) {
                continue;
            }

            ai_cand_t *c = &s_cands[s_cand_count++];
            c->x = x;
            c->y = y;
            c->score = point_score(g, x, y, seat) + point_score(g, x, y, opp) * 9 / 10;
        }
    }

    if(s_cand_count == 0) {
        return 0;
    }

    /* 自己能一步赢：直接赢 */
    for(int i = 0; i < s_cand_count; i++) {
        if(point_score(g, s_cands[i].x, s_cands[i].y, seat) >= WIN_SCORE) {
            *out_x = s_cands[i].x;
            *out_y = s_cands[i].y;
            return 1;
        }
    }

    /* 对手能一步赢：必须堵 */
    for(int i = 0; i < s_cand_count; i++) {
        if(point_score(g, s_cands[i].x, s_cands[i].y, opp) >= WIN_SCORE) {
            *out_x = s_cands[i].x;
            *out_y = s_cands[i].y;
            return 1;
        }
    }

    if(level == GOMOKU_AI_EASY) {
        /* 简单：加随机扰动，偶尔不选最优 */
        for(int i = 0; i < s_cand_count; i++) {
            s_cands[i].score += (long)(rand() % 4000);
        }
    } else if(level == GOMOKU_AI_HARD) {
        /* 困难：模拟这一手之后对手的最大威胁，扣掉相应分数 */
        for(int i = 0; i < s_cand_count; i++) {
            int x = s_cands[i].x;
            int y = s_cands[i].y;
            long reply = 0;

            g->cell[y][x] = (uint8_t)seat;

            for(int dy = -2; dy <= 2; dy++) {
                for(int dx = -2; dx <= 2; dx++) {
                    int nx = x + dx;
                    int ny = y + dy;
                    long v;

                    if(!in_board(nx, ny) || g->cell[ny][nx] != GOMOKU_EMPTY) {
                        continue;
                    }
                    v = point_score(g, nx, ny, opp);
                    if(v > reply) {
                        reply = v;
                    }
                }
            }

            g->cell[y][x] = GOMOKU_EMPTY;
            s_cands[i].score -= reply;
        }
    }

    for(int i = 1; i < s_cand_count; i++) {
        if(s_cands[i].score > s_cands[best_i].score) {
            best_i = i;
        }
    }

    *out_x = s_cands[best_i].x;
    *out_y = s_cands[best_i].y;
    return 1;
}
