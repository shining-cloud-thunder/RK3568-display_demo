/**
 * @file game_service.h
 * @brief 联机五子棋数据服务：独立 TCP 连接 + 命令队列 + 状态快照
 *
 * 与 chat_service 完全独立：另一条 TCP 连接、另一套命令（G*）、不涉及账号。
 * 首条命令必须是 GPING，服务端据此把连接归到游戏域。
 * 服务端没有推送，进房后每秒 GPOLL 一次拉对手走子和状态。
 */

#ifndef GAME_SERVICE_H
#define GAME_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

#define GAME_ROOM_CODE_LEN 4
#define GAME_NICK_MAX      16
#define GAME_MAX_MOVES     225

typedef enum {
    GAME_IDLE = 0,      /* 未连接 / 未进房 */
    GAME_WAITING,       /* 已建房，等待对手 */
    GAME_PLAYING,       /* 对局中 */
    GAME_OVER,          /* 对局结束，还能拉最终棋谱 */
    GAME_ERROR          /* 连接或命令出错，看 error/error_text */
} game_state_t;

typedef struct {
    int x;
    int y;
    int seat;           /* 1 黑 / 2 白 */
} game_move_t;

typedef struct {
    game_state_t state;
    char         room_code[8];
    int          seat;                  /* 我的座位：1 黑 / 2 白 / 0 未知 */
    int          turn;                  /* 该谁走；等待中为 0 */
    char         opponent[GAME_NICK_MAX + 1];
    int          move_count;
    game_move_t  moves[GAME_MAX_MOVES];
    int          winner;                /* OVER：胜方座位，0 表示平局 */
    char         reason[8];             /* five/timeout/left/draw */
    int          error;                 /* 最近一次错误码，0 表示没有 */
    unsigned     error_seq;             /* 每次新错误自增，UI 据此只提示一次 */
    char         error_text[64];
} game_snapshot_t;

/** 启动工作线程（幂等）。 */
void game_service_init(void);

/** 停止工作线程并断开连接。 */
void game_service_shutdown(void);

/** 建房：成功返回 1（异步，结果看快照）。 */
int game_service_create(const char *nickname);

/** 按房间码加入：成功入队返回 1。 */
int game_service_join(const char *code, const char *nickname);

/** 落子：number 为“当前手数 + 1”。 */
int game_service_move(int number, int x, int y);

/** 离开房间并断开连接，回到 IDLE。 */
void game_service_leave(void);

/** 直接断开、清空状态（离开游戏页时调用）。 */
void game_service_abort(void);

/** 让工作线程立刻拉一次状态（平时由工作线程每秒自动拉）。 */
void game_service_poll_now(void);

/** 快照版本号，变化说明有更新。 */
unsigned game_service_version(void);

/** 拷贝一份快照，返回 1 表示成功。 */
int game_service_snapshot(game_snapshot_t *out);

#ifdef __cplusplus
}
#endif

#endif /* GAME_SERVICE_H */
