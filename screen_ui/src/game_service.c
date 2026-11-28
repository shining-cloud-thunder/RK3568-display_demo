/**
 * @file game_service.c
 * @brief 联机五子棋数据服务：独立 TCP 连接 + 命令队列 + 状态快照
 *
 * 线程模型与 chat_service 一致：UI 只入队，工作线程串行收发。
 * 首条命令固定 GPING（服务端据此把连接归到游戏域），进房后每秒 GPOLL。
 */

#include "../include/game_service.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef GAME_SERVER_IP
#define GAME_SERVER_IP "193.112.17.145"
#endif
#ifndef GAME_SERVER_PORT
#define GAME_SERVER_PORT 9000
#endif

#define CONNECT_TIMEOUT_MS 3000
#define IO_TIMEOUT_SEC     4
#define POLL_INTERVAL_MS   1000
#define RECONNECT_TRIES    3
#define LINE_BUF_MAX       768

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* ------------------------------ 命令队列 ------------------------------ */

typedef enum {
    CMD_NONE = 0,
    CMD_CREATE,
    CMD_JOIN,
    CMD_MOVE,
    CMD_LEAVE,
    CMD_ABORT
} game_cmd_type_t;

typedef struct {
    game_cmd_type_t type;
    char nick[GAME_NICK_MAX + 1];
    char code[8];
    int  number;
    int  x;
    int  y;
} game_cmd_t;

#define QUEUE_SIZE 16

static game_cmd_t s_queue[QUEUE_SIZE];
static int        s_head;
static int        s_tail;
static int        s_count;

/* ------------------------------ 共享状态 ------------------------------ */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cond = PTHREAD_COND_INITIALIZER;
static pthread_t       s_thread;
static int             s_started;
static int             s_stop;
static int             s_active;        /* 是否在房间里（决定要不要轮询） */

static game_snapshot_t s_snap;
static unsigned        s_version;

static int  s_sock = -1;
static char s_nick[GAME_NICK_MAX + 1];
static char s_code[8];
static char s_token[24];
static unsigned long long s_next_poll_ms;

static char   s_rbuf[4096];
static size_t s_rpos;
static size_t s_rlen;

#define LOCK()   pthread_mutex_lock(&s_lock)
#define UNLOCK() pthread_mutex_unlock(&s_lock)

static unsigned long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;

    if(dst == NULL || cap == 0) {
        return;
    }
    if(src == NULL) {
        dst[0] = '\0';
        return;
    }

    n = strlen(src);
    if(n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void bump_locked(void)
{
    s_version++;
}

static void set_error_locked(int code, const char *text)
{
    s_snap.error = code;
    s_snap.error_seq++;
    copy_str(s_snap.error_text, sizeof(s_snap.error_text),
             text != NULL ? text : "操作失败");
    bump_locked();
}

static void set_error_msg(int code, const char *text)
{
    LOCK();
    set_error_locked(code, text);
    UNLOCK();
}

/* ------------------------------ 收发 ------------------------------ */

static void io_close(void)
{
    if(s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
    s_rpos = s_rlen = 0;
}

static int io_send(const char *data, size_t len)
{
    size_t off = 0;

    if(s_sock < 0) {
        return -1;
    }

    while(off < len) {
        ssize_t n = send(s_sock, data + off, len - off, MSG_NOSIGNAL);
        if(n < 0) {
            if(errno == EINTR) {
                continue;
            }
            return -1;
        }
        if(n == 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int io_send_line(const char *fmt, ...)
{
    char    buf[LINE_BUF_MAX];
    va_list ap;
    int     n;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);

    if(n < 0) {
        return -1;
    }
    if((size_t)n > sizeof(buf) - 2) {
        n = (int)(sizeof(buf) - 2);
    }
    buf[n++] = '\n';

    return io_send(buf, (size_t)n);
}

static int io_read_line(char *out, size_t cap)
{
    size_t n = 0;

    if(out == NULL || cap == 0) {
        return -1;
    }

    for(;;) {
        while(s_rpos < s_rlen) {
            char c = s_rbuf[s_rpos++];
            if(c == '\n') {
                if(n > 0 && out[n - 1] == '\r') {
                    n--;
                }
                out[n] = '\0';
                return 1;
            }
            if(n + 1 < cap) {
                out[n++] = c;
            }
        }

        if(s_sock < 0) {
            return -1;
        }

        {
            ssize_t r = recv(s_sock, s_rbuf, sizeof(s_rbuf), 0);
            if(r == 0) {
                return 0;
            }
            if(r < 0) {
                if(errno == EINTR) {
                    continue;
                }
                return -1;
            }
            s_rlen = (size_t)r;
            s_rpos = 0;
        }
    }
}

typedef void (*line_cb_t)(const char *line, void *ctx);

static int io_read_reply(line_cb_t cb, void *ctx, char *first, size_t cap)
{
    char line[LINE_BUF_MAX];
    int  is_first = 1;

    for(;;) {
        int rc = io_read_line(line, sizeof(line));
        if(rc <= 0) {
            return -1;
        }
        if(strcmp(line, ".") == 0) {
            return 0;
        }

        if(is_first) {
            is_first = 0;
            if(first != NULL && cap > 0) {
                copy_str(first, cap, line);
            }
        }
        if(cb != NULL) {
            cb(line, ctx);
        }
    }
}

/* ERR -23 状态不允许 -> code + 中文描述 */
static void handle_err_line(const char *first)
{
    int  code = 0;
    char desc[96] = "";

    if(first == NULL || strncmp(first, "ERR", 3) != 0) {
        return;
    }

    if(sscanf(first + 3, " %d %95[^\n]", &code, desc) < 1) {
        code = -1;
    }
    set_error_msg(code, desc[0] != '\0' ? desc : "操作失败");
}

/* ------------------------------ 连接 ------------------------------ */

static int io_connect(void)
{
    int fd;
    int ok = 0;

    if(s_sock >= 0) {
        return 1;
    }

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        return 0;
    }

    {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(GAME_SERVER_PORT);

        if(inet_pton(AF_INET, GAME_SERVER_IP, &addr.sin_addr) == 1) {
            int flags = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);

            int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
            if(rc == 0) {
                ok = 1;
            } else if(errno == EINPROGRESS) {
                struct pollfd pfd;
                int pr;

                pfd.fd = fd;
                pfd.events = POLLOUT;
                pfd.revents = 0;

                do {
                    pr = poll(&pfd, 1, CONNECT_TIMEOUT_MS);
                } while(pr < 0 && errno == EINTR);

                if(pr > 0) {
                    int       soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr == 0) {
                        ok = 1;
                    }
                }
            }

            if(ok) {
                fcntl(fd, F_SETFL, flags);
            }
        }
    }

    if(!ok) {
        close(fd);
        return 0;
    }

    {
        struct timeval tv;
        tv.tv_sec = IO_TIMEOUT_SEC;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }

    s_sock = fd;
    s_rpos = s_rlen = 0;
    return 1;
}

/* 连上之后先 GPING，把连接绑定到游戏域 */
static int ensure_connected(void)
{
    char first[64];

    if(s_sock >= 0) {
        return 1;
    }
    if(!io_connect()) {
        return 0;
    }
    if(io_send_line("GPING") < 0) {
        io_close();
        return 0;
    }
    if(io_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_close();
        return 0;
    }
    if(strncmp(first, "OK", 2) != 0) {
        io_close();
        return 0;
    }
    return 1;
}

/* 断线重连：带 token 恢复原座位，最多试 3 次 */
static void io_lost(void)
{
    char first[192];

    io_close();

    if(!s_active || s_token[0] == '\0') {
        set_error_msg(-101, "连接已断开");
        LOCK();
        s_active = 0;
        s_snap.state = GAME_ERROR;
        UNLOCK();
        return;
    }

    for(int i = 0; i < RECONNECT_TRIES; i++) {
        usleep(800 * 1000);

        if(!ensure_connected()) {
            continue;
        }
        if(io_send_line("GJOIN %s %s %s", s_code, s_nick, s_token) < 0) {
            io_close();
            continue;
        }
        if(io_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
            io_close();
            continue;
        }
        if(strncmp(first, "OK", 2) == 0) {
            LOCK();
            s_next_poll_ms = 0;
            bump_locked();
            UNLOCK();
            return;
        }

        io_close();
        handle_err_line(first);
        break;
    }

    LOCK();
    s_active = 0;
    s_snap.state = GAME_ERROR;
    s_snap.error = -101;
    s_snap.error_seq++;
    snprintf(s_snap.error_text, sizeof(s_snap.error_text), "连接断开，房间已失效");
    bump_locked();
    UNLOCK();
}

/* ------------------------------ 命令实现 ------------------------------ */

static void do_create(const char *nick)
{
    char first[192];
    char code[8] = "";
    char token[24] = "";
    int  seat = 0;

    if(!ensure_connected()) {
        set_error_msg(-100, "连接服务器失败");
        return;
    }
    if(io_send_line("GCREATE %s", nick) < 0) {
        io_lost();
        return;
    }
    if(io_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_lost();
        return;
    }
    if(strncmp(first, "OK", 2) != 0) {
        handle_err_line(first);
        return;
    }
    if(sscanf(first + 2, "%7s %d %23s", code, &seat, token) < 3) {
        set_error_msg(-1, "建房应答异常");
        return;
    }

    LOCK();
    snprintf(s_code, sizeof(s_code), "%s", code);
    snprintf(s_token, sizeof(s_token), "%s", token);
    snprintf(s_nick, sizeof(s_nick), "%s", nick);

    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.state = GAME_WAITING;
    s_snap.seat = seat;
    snprintf(s_snap.room_code, sizeof(s_snap.room_code), "%s", code);

    s_active = 1;
    s_next_poll_ms = now_ms() + POLL_INTERVAL_MS;
    bump_locked();
    UNLOCK();
}

typedef struct {
    char opponent[GAME_NICK_MAX + 1];
    int  turn;
    int  has_turn;
} join_ctx_t;

static void join_line_cb(const char *line, void *ctx)
{
    join_ctx_t *j = (join_ctx_t *)ctx;

    if(strncmp(line, "OPPONENT ", 9) == 0) {
        snprintf(j->opponent, sizeof(j->opponent), "%s", line + 9);
    } else if(strncmp(line, "TURN ", 5) == 0) {
        sscanf(line + 5, "%d", &j->turn);
        j->has_turn = 1;
    }
}

static void do_join(const char *code, const char *nick)
{
    char       first[192];
    join_ctx_t ctx;
    char       seat_s[8] = "";
    char       token[24] = "";
    int        seat = 0;

    memset(&ctx, 0, sizeof(ctx));

    if(!ensure_connected()) {
        set_error_msg(-100, "连接服务器失败");
        return;
    }
    if(io_send_line("GJOIN %s %s", code, nick) < 0) {
        io_lost();
        return;
    }
    if(io_read_reply(join_line_cb, &ctx, first, sizeof(first)) != 0) {
        io_lost();
        return;
    }
    if(strncmp(first, "OK", 2) != 0) {
        handle_err_line(first);
        return;
    }
    if(sscanf(first + 2, "%7s %23s", seat_s, token) < 2) {
        set_error_msg(-1, "进房应答异常");
        return;
    }
    seat = atoi(seat_s);

    LOCK();
    snprintf(s_code, sizeof(s_code), "%s", code);
    snprintf(s_token, sizeof(s_token), "%s", token);
    snprintf(s_nick, sizeof(s_nick), "%s", nick);

    memset(&s_snap, 0, sizeof(s_snap));
    snprintf(s_snap.room_code, sizeof(s_snap.room_code), "%s", code);
    s_snap.seat = seat;
    snprintf(s_snap.opponent, sizeof(s_snap.opponent), "%s", ctx.opponent);
    s_snap.turn = ctx.has_turn ? ctx.turn : 0;
    /* 有对手就说明已经开局，否则是房主还在等 */
    s_snap.state = ctx.opponent[0] != '\0' ? GAME_PLAYING : GAME_WAITING;

    s_active = 1;
    s_next_poll_ms = 0;
    bump_locked();
    UNLOCK();
}

static void do_move(int number, int x, int y)
{
    char first[192];

    if(!ensure_connected()) {
        set_error_msg(-100, "连接服务器失败");
        return;
    }
    if(io_send_line("GMOVE %d %d %d", number, x, y) < 0) {
        io_lost();
        return;
    }
    if(io_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_lost();
        return;
    }
    if(strncmp(first, "OK", 2) != 0) {
        handle_err_line(first);
        return;
    }

    LOCK();
    if(s_snap.move_count + 1 == number && s_snap.move_count < GAME_MAX_MOVES) {
        game_move_t *m = &s_snap.moves[s_snap.move_count++];
        m->x = x;
        m->y = y;
        m->seat = s_snap.seat;
        s_snap.turn = (s_snap.seat == 1) ? 2 : 1;
    }
    s_next_poll_ms = now_ms() + POLL_INTERVAL_MS;
    bump_locked();
    UNLOCK();
}

static void do_leave(void)
{
    char first[128];

    if(s_sock >= 0) {
        if(io_send_line("GLEAVE") >= 0) {
            io_read_reply(NULL, NULL, first, sizeof(first));
        }
    }
    io_close();

    s_nick[0] = '\0';
    s_code[0] = '\0';
    s_token[0] = '\0';

    LOCK();
    s_active = 0;
    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.state = GAME_IDLE;
    bump_locked();
    UNLOCK();
}

/* ------------------------------ 轮询 ------------------------------ */

typedef struct {
    int  number;
    int  x;
    int  y;
    int  seat;
} poll_move_t;

static poll_move_t s_poll_moves[GAME_MAX_MOVES];

typedef struct {
    char room[8];
    char status[12];
    int  seat;
    int  turn;
    int  has_turn;
    int  move_count;
    int  winner;
    int  has_over;
    char reason[8];
} poll_ctx_t;

static void poll_line_cb(const char *line, void *ctx)
{
    poll_ctx_t *p = (poll_ctx_t *)ctx;

    if(strncmp(line, "ROOM ", 5) == 0) {
        char status[12] = "";
        sscanf(line + 5, "%7s %11s", p->room, status);
        snprintf(p->status, sizeof(p->status), "%s", status);
    } else if(strncmp(line, "SEAT ", 5) == 0) {
        sscanf(line + 5, "%d", &p->seat);
    } else if(strncmp(line, "TURN ", 5) == 0) {
        sscanf(line + 5, "%d", &p->turn);
        p->has_turn = 1;
    } else if(strncmp(line, "MOVE ", 5) == 0) {
        int n = 0, x = 0, y = 0, seat = 0;
        if(sscanf(line + 5, "%d %d %d %d", &n, &x, &y, &seat) == 4 &&
           p->move_count < GAME_MAX_MOVES) {
            poll_move_t *m = &s_poll_moves[p->move_count++];
            m->number = n;
            m->x = x;
            m->y = y;
            m->seat = seat;
        }
    } else if(strncmp(line, "OVER ", 5) == 0) {
        int  winner = 0;
        char reason[8] = "";
        if(sscanf(line + 5, "%d %7s", &winner, reason) >= 1) {
            p->winner = winner;
            p->has_over = 1;
            snprintf(p->reason, sizeof(p->reason), "%s", reason);
        }
    }
}

static void do_poll(void)
{
    char       first[192];
    poll_ctx_t ctx;
    int        changed = 0;
    int        resync = 0;

    if(s_sock < 0) {
        return;
    }

    memset(&ctx, 0, sizeof(ctx));

    if(io_send_line("GPOLL %d", s_snap.move_count) < 0) {
        io_lost();
        return;
    }
    if(io_read_reply(poll_line_cb, &ctx, first, sizeof(first)) != 0) {
        io_lost();
        return;
    }
    if(strncmp(first, "OK", 2) != 0) {
        handle_err_line(first);
        return;
    }

    LOCK();
    if(ctx.room[0] != '\0' && strcmp(ctx.room, s_snap.room_code) != 0) {
        snprintf(s_snap.room_code, sizeof(s_snap.room_code), "%s", ctx.room);
        changed = 1;
    }
    if(ctx.seat != 0 && ctx.seat != s_snap.seat) {
        s_snap.seat = ctx.seat;
        changed = 1;
    }

    for(int i = 0; i < ctx.move_count; i++) {
        poll_move_t *m = &s_poll_moves[i];
        if(m->number == s_snap.move_count + 1 && s_snap.move_count < GAME_MAX_MOVES) {
            game_move_t *dst = &s_snap.moves[s_snap.move_count++];
            dst->x = m->x;
            dst->y = m->y;
            dst->seat = m->seat;
            changed = 1;
        } else if(m->number > s_snap.move_count + 1) {
            resync = 1;
            break;
        }
    }

    if(resync) {
        /* 手数对不上，清空后立刻重新全量拉一次 */
        s_snap.move_count = 0;
        s_next_poll_ms = 0;
        changed = 1;
    }

    if(strcmp(ctx.status, "waiting") == 0) {
        if(s_snap.state != GAME_WAITING) {
            s_snap.state = GAME_WAITING;
            changed = 1;
        }
    } else if(strcmp(ctx.status, "playing") == 0) {
        if(s_snap.state != GAME_PLAYING) {
            s_snap.state = GAME_PLAYING;
            changed = 1;
        }
        if(ctx.has_turn && ctx.turn != s_snap.turn) {
            s_snap.turn = ctx.turn;
            changed = 1;
        }
    } else if(strcmp(ctx.status, "over") == 0) {
        if(s_snap.state != GAME_OVER || s_snap.winner != ctx.winner) {
            s_snap.state = GAME_OVER;
            s_snap.winner = ctx.winner;
            snprintf(s_snap.reason, sizeof(s_snap.reason), "%s", ctx.reason);
            changed = 1;
        }
    }

    if(resync) {
        s_next_poll_ms = 0;
    }
    if(changed) {
        bump_locked();
    }
    UNLOCK();
}

/* ------------------------------ 工作线程 ------------------------------ */

static void *worker_main(void *arg)
{
    static game_cmd_t cmd;

    (void)arg;

    for(;;) {
        int  has_cmd = 0;
        int  need_poll = 0;
        int  stop;

        LOCK();
        for(;;) {
            if(s_stop) {
                break;
            }
            if(s_count > 0) {
                cmd = s_queue[s_head];
                s_head = (s_head + 1) % QUEUE_SIZE;
                s_count--;
                has_cmd = 1;
                break;
            }
            if(s_active && s_sock >= 0 && now_ms() >= s_next_poll_ms) {
                s_next_poll_ms = now_ms() + POLL_INTERVAL_MS;
                need_poll = 1;
                break;
            }

            {
                struct timespec ts;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                ts.tv_nsec += 200 * 1000000L;
                if(ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec++;
                    ts.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&s_cond, &s_lock, &ts);
            }
        }
        stop = s_stop;
        UNLOCK();

        if(stop) {
            break;
        }

        if(has_cmd) {
            switch(cmd.type) {
            case CMD_CREATE:
                do_create(cmd.nick);
                break;
            case CMD_JOIN:
                do_join(cmd.code, cmd.nick);
                break;
            case CMD_MOVE:
                do_move(cmd.number, cmd.x, cmd.y);
                break;
            case CMD_LEAVE:
                do_leave();
                break;
            case CMD_ABORT:
                io_close();
                s_nick[0] = '\0';
                s_code[0] = '\0';
                s_token[0] = '\0';
                LOCK();
                s_active = 0;
                memset(&s_snap, 0, sizeof(s_snap));
                s_snap.state = GAME_IDLE;
                bump_locked();
                UNLOCK();
                break;
            default:
                break;
            }
        } else if(need_poll) {
            do_poll();
        }
    }

    io_close();
    return NULL;
}

/* ------------------------------ 对外接口 ------------------------------ */

static int enqueue_locked(const game_cmd_t *cmd)
{
    if(s_count >= QUEUE_SIZE) {
        return 0;
    }
    s_queue[s_tail] = *cmd;
    s_tail = (s_tail + 1) % QUEUE_SIZE;
    s_count++;
    pthread_cond_signal(&s_cond);
    return 1;
}

void game_service_init(void)
{
    if(s_started) {
        return;
    }

    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.state = GAME_IDLE;
    s_sock = -1;
    s_version = 0;
    s_head = s_tail = s_count = 0;
    s_stop = 0;
    s_active = 0;
    s_nick[0] = '\0';
    s_code[0] = '\0';
    s_token[0] = '\0';
    s_next_poll_ms = 0;

    if(pthread_create(&s_thread, NULL, worker_main, NULL) != 0) {
        return;
    }
    s_started = 1;
}

void game_service_shutdown(void)
{
    if(!s_started) {
        return;
    }

    LOCK();
    s_stop = 1;
    pthread_cond_signal(&s_cond);
    UNLOCK();

    pthread_join(s_thread, NULL);
    s_started = 0;
}

static int post(const game_cmd_t *cmd)
{
    int ok;

    game_service_init();

    LOCK();
    ok = enqueue_locked(cmd);
    UNLOCK();

    return ok;
}

int game_service_create(const char *nickname)
{
    game_cmd_t cmd;

    if(nickname == NULL || nickname[0] == '\0') {
        return 0;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CREATE;
    snprintf(cmd.nick, sizeof(cmd.nick), "%s", nickname);
    return post(&cmd);
}

int game_service_join(const char *code, const char *nickname)
{
    game_cmd_t cmd;

    if(code == NULL || code[0] == '\0' || nickname == NULL || nickname[0] == '\0') {
        return 0;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_JOIN;
    snprintf(cmd.code, sizeof(cmd.code), "%s", code);
    snprintf(cmd.nick, sizeof(cmd.nick), "%s", nickname);
    return post(&cmd);
}

int game_service_move(int number, int x, int y)
{
    game_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MOVE;
    cmd.number = number;
    cmd.x = x;
    cmd.y = y;
    return post(&cmd);
}

void game_service_leave(void)
{
    game_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LEAVE;
    post(&cmd);
}

void game_service_abort(void)
{
    game_cmd_t cmd;

    if(!s_started) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_ABORT;
    post(&cmd);
}

void game_service_poll_now(void)
{
    if(!s_started) {
        return;
    }

    LOCK();
    s_next_poll_ms = 0;
    pthread_cond_signal(&s_cond);
    UNLOCK();
}

unsigned game_service_version(void)
{
    unsigned v;

    if(!s_started) {
        return 0;
    }

    LOCK();
    v = s_version;
    UNLOCK();
    return v;
}

int game_service_snapshot(game_snapshot_t *out)
{
    if(out == NULL) {
        return 0;
    }

    if(!s_started) {
        memset(out, 0, sizeof(*out));
        out->state = GAME_IDLE;
        return 0;
    }

    LOCK();
    *out = s_snap;
    UNLOCK();
    return 1;
}
