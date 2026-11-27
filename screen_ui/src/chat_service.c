/**
 * @file chat_service.c
 * @brief 聊天数据服务：后台线程 + TCP 连接 + 命令队列 + 状态快照
 *
 * 线程模型：
 *   - LVGL/UI 线程只调用 chat_service_* 接口，把命令放进队列就返回；
 *   - 唯一的后台线程负责 connect/send/recv，一次处理一条命令，
 *     与服务端“单线程、一问一答”的实现保持一致；
 *   - 快照只由后台线程在持锁状态下更新，UI 通过 version 判断是否变化。
 *
 * 协议：一条请求一行，以 \n 结尾；应答读到单独一行 "." 结束。
 */

#include "../include/chat_service.h"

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

#ifndef CHAT_SERVER_IP
#define CHAT_SERVER_IP   "193.112.17.145"
#endif
#ifndef CHAT_SERVER_PORT
#define CHAT_SERVER_PORT 9000
#endif

#define CONNECT_TIMEOUT_MS 3000   /* 建立连接超时 */
#define IO_TIMEOUT_SEC     4      /* 单条命令收发超时 */
#define RECONNECT_DELAY_MS 2000   /* 断线后重连间隔 */

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define LINE_BUF_MAX 768

/* ------------------------------ 命令队列 ------------------------------ */

typedef enum {
    CMD_NONE = 0,
    CMD_CONNECT,
    CMD_DISCONNECT,
    CMD_LOGIN,
    CMD_REGISTER,
    CMD_LOGOUT,
    CMD_SELECT_ROOM,
    CMD_JOIN,
    CMD_CREATE,
    CMD_INVITE,
    CMD_PRIVATE,
    CMD_AI_OPEN,
    CMD_GROUP,
    CMD_SAY,
    CMD_POLL,
    CMD_MEMBERS,
    CMD_USERS,
    CMD_DIRECTORY,
    CMD_CONVS,
    CMD_REFRESH_ROOMS
} chat_cmd_type_t;

typedef struct {
    chat_cmd_type_t    type;
    unsigned long long room_id;
    int                is_public;
    char               user[CHAT_USERNAME_MAX];
    char               pass[CHAT_PASSWORD_MAX];
    char               nick[CHAT_NICKNAME_MAX];
    char               text[CHAT_TEXT_MAX];
} chat_cmd_t;

#define CMD_QUEUE_SIZE 32

static chat_cmd_t s_queue[CMD_QUEUE_SIZE];
static int        s_qhead;
static int        s_qtail;
static int        s_qcount;

/* ------------------------------ 共享状态 ------------------------------ */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cond = PTHREAD_COND_INITIALIZER;
static pthread_t       s_thread;
static int             s_started;
static int             s_stop;

static chat_snapshot_t s_snap;
static unsigned        s_version;

static int          s_page_active;      /* 聊天页是否打开 */
static int          s_sock = -1;        /* 工作线程使用 */
static int          s_abort_fd = -1;    /* 供 UI 线程 shutdown，和 s_sock 同步 */
static unsigned long long s_retry_at_ms;

/* 保存上次登录成功的账号，断线重连后自动重登 */
static int  s_have_cred;
static char s_cred_user[CHAT_USERNAME_MAX];
static char s_cred_pass[CHAT_PASSWORD_MAX];

/* 工作线程私有的临时解析缓冲，避免长时间持锁 */
static chat_room_t   s_tmp_rooms[CHAT_MAX_ROOMS];
static unsigned      s_tmp_room_count;
static chat_msg_t    s_tmp_msgs[CHAT_MAX_MSGS];
static unsigned      s_tmp_msg_count;
static chat_member_t s_tmp_members[CHAT_MAX_MEMBERS];
static unsigned      s_tmp_member_count;
static chat_user_t   s_tmp_users[CHAT_MAX_USERS];
static unsigned      s_tmp_user_count;
static chat_user_t   s_tmp_dir[CHAT_MAX_DIRECTORY];
static unsigned      s_tmp_dir_count;
static chat_conv_t   s_tmp_convs[CHAT_MAX_CONVS];
static unsigned      s_tmp_conv_count;
static unsigned      s_poll_ticks;

/* 接收缓冲：一次 recv 可能读到多行 */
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

static void bump_locked(void)
{
    s_version++;
}

static void set_error_locked(const char *msg)
{
    snprintf(s_snap.error, sizeof(s_snap.error), "%s", msg);
    s_snap.error_seq++;
    bump_locked();
}

static void set_error_msg(const char *msg)
{
    LOCK();
    set_error_locked(msg);
    UNLOCK();
}

/* ------------------------------ 收发 ------------------------------ */

static int conn_send(const char *data, size_t len)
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

static int conn_send_line(const char *fmt, ...)
{
    char    buf[CHAT_TEXT_MAX + 160];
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

    return conn_send(buf, (size_t)n);
}

/* 读一行；返回 1 成功，0 对方关闭，-1 出错/超时 */
static int conn_read_line(char *out, size_t cap)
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

typedef void (*chat_line_cb_t)(const char *line, void *ctx);

/* 读到单独一行 "." 结束；first 保存第一行（OK / ERR） */
static int conn_read_reply(chat_line_cb_t cb, void *ctx, char *first, size_t cap)
{
    char line[LINE_BUF_MAX];
    int  is_first = 1;

    for(;;) {
        int rc = conn_read_line(line, sizeof(line));
        if(rc <= 0) {
            return -1;
        }
        if(strcmp(line, ".") == 0) {
            return 0;
        }

        if(is_first) {
            is_first = 0;
            if(first != NULL && cap > 0) {
                size_t n = strlen(line);
                if(n > cap - 1) {
                    n = cap - 1;
                }
                memcpy(first, line, n);
                first[n] = '\0';
            }
        }
        if(cb != NULL) {
            cb(line, ctx);
        }
    }
}

static int reply_ok(const char *first)
{
    return first != NULL && strncmp(first, "OK", 2) == 0;
}

/* 错误码 -> 界面文案；服务端描述作为兜底 */
static const char *err_text(int code, const char *desc)
{
    switch(code) {
    case -1: return "参数不合法";
    case -2: return "服务器数据库错误";
    case -3: return "目标不存在";
    case -4: return "记录已存在";
    case -5: return "用户名或密码错误";
    case -6: return "没有权限执行该操作";
    case -7: return "操作已经完成过";
    default: break;
    }
    return (desc != NULL && desc[0] != '\0') ? desc : "操作失败";
}

/* 把 ERR 行转成界面提示；OK 行忽略 */
static void handle_reply_line(const char *first)
{
    if(first == NULL || strncmp(first, "ERR", 3) != 0) {
        return;
    }

    int  code = 0;
    char desc[96] = "";
    int  n = sscanf(first + 3, " %d %95[^\n]", &code, desc);
    if(n < 1) {
        set_error_msg("服务器返回异常");
        return;
    }

    /* 优先用服务端返回的描述（如“已经是成员”），没有描述再按错误码兜底 */
    set_error_msg(desc[0] != '\0' ? desc : err_text(code, NULL));
}

/* ------------------------------ 连接管理 ------------------------------ */

static int worker_connected(void)
{
    return s_sock >= 0;
}

static int worker_connect(void)
{
    int ok = 0;
    int fd = -1;

    if(s_sock >= 0) {
        return 1;
    }

    LOCK();
    s_snap.net = CHAT_NET_CONNECTING;
    bump_locked();
    UNLOCK();

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd >= 0) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(CHAT_SERVER_PORT);

        if(inet_pton(AF_INET, CHAT_SERVER_IP, &addr.sin_addr) == 1) {
            int flags = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);

            int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
            if(rc == 0) {
                ok = 1;
            } else if(errno == EINPROGRESS) {
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = POLLOUT;
                pfd.revents = 0;

                int pr;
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
        if(fd >= 0) {
            close(fd);
        }

        LOCK();
        s_snap.net = CHAT_NET_ERROR;
        set_error_locked("连接服务器失败");
        s_retry_at_ms = now_ms() + RECONNECT_DELAY_MS;
        UNLOCK();
        return 0;
    }

    {
        struct timeval tv;
        tv.tv_sec = IO_TIMEOUT_SEC;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }

    LOCK();
    s_sock = fd;
    s_abort_fd = fd;
    s_rpos = s_rlen = 0;
    s_snap.net = CHAT_NET_CONNECTED;
    s_snap.error[0] = '\0';
    s_retry_at_ms = 0;
    bump_locked();
    UNLOCK();

    return 1;
}

/* 网络出错：关闭连接、清掉会话数据，等待重连 */
static void io_failed(const char *why)
{
    int fd;

    LOCK();
    fd = s_sock;
    s_sock = -1;
    s_abort_fd = -1;
    s_rpos = s_rlen = 0;

    s_snap.net = s_page_active ? CHAT_NET_ERROR : CHAT_NET_DISCONNECTED;
    s_snap.logged_in = 0;
    s_snap.my_id = 0;
    s_snap.nickname[0] = '\0';
    s_snap.selected_room = 0;
    s_snap.chat_mode = CHAT_MODE_GROUP;
    s_snap.peer_id = 0;
    s_snap.peer_name[0] = '\0';
    s_snap.room_count = 0;
    s_snap.msg_count = 0;
    s_snap.member_count = 0;
    s_snap.user_count = 0;
    s_snap.conv_count = 0;
    s_snap.dir_count = 0;
    set_error_locked(why);
    s_retry_at_ms = now_ms() + RECONNECT_DELAY_MS;
    UNLOCK();

    if(fd >= 0) {
        close(fd);
    }
}

static void clear_session_locked(void)
{
    s_snap.logged_in = 0;
    s_snap.my_id = 0;
    s_snap.nickname[0] = '\0';
    s_snap.selected_room = 0;
    s_snap.chat_mode = CHAT_MODE_GROUP;
    s_snap.peer_id = 0;
    s_snap.peer_name[0] = '\0';
    s_snap.room_count = 0;
    s_snap.msg_count = 0;
    s_snap.member_count = 0;
    s_snap.user_count = 0;
    s_snap.conv_count = 0;
    s_snap.dir_count = 0;
}

/* ------------------------------ 命令实现 ------------------------------ */

static void do_fetch_hist(unsigned long long room_id);
static void do_fetch_private_hist(unsigned long long peer_id);
static void do_fetch_members(unsigned long long room_id);
static void do_refresh_rooms(void);
static void do_fetch_convs(void);

/* 本地私聊会话：打开/收到消息时先乐观插入，服务端 PMCONVS 返回后再以服务端为准 */
static void conv_touch_locked(unsigned long long id, const char *username,
                              const char *nickname, const char *time, const char *text)
{
    if(id == 0) {
        return;
    }

    unsigned i;
    for(i = 0; i < s_snap.conv_count; i++) {
        if(s_snap.convs[i].id == id) {
            break;
        }
    }
    if(i == s_snap.conv_count) {
        if(s_snap.conv_count >= CHAT_MAX_CONVS) {
            return;
        }
        memset(&s_snap.convs[i], 0, sizeof(s_snap.convs[i]));
        s_snap.conv_count++;
    }

    chat_conv_t *c = &s_snap.convs[i];
    if(username != NULL && username[0] != '\0') {
        snprintf(c->username, sizeof(c->username), "%s", username);
    }
    if(nickname != NULL && nickname[0] != '\0') {
        snprintf(c->nickname, sizeof(c->nickname), "%s", nickname);
    }
    if(time != NULL) {
        snprintf(c->last_time, sizeof(c->last_time), "%s", time);
    }
    if(text != NULL) {
        snprintf(c->last_text, sizeof(c->last_text), "%s", text);
    }
}

/* ------------------------------ 内置 AI 私聊 ------------------------------ */

/*
 * AI 会话完全在本地：消息写进快照的 msgs，聊天记录落盘，
 * 真正的网络请求交给 ai_chat.py（板子上只有 python3 能走 HTTPS）。
 * 请求放在独立线程里跑，避免阻塞 TCP 工作线程和 UI。
 */

#define AI_HISTORY_FILE "chat_ai_history.txt"
#define AI_SCRIPT       "ai_chat.py"
#define AI_CONTEXT_MSGS 12
#define AI_PENDING_TEXT "正在回复..."

static void now_time_str(char *out, size_t cap)
{
    time_t   t = time(NULL);
    struct tm tmv;

    localtime_r(&t, &tmv);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%S", &tmv);
}

static int ai_active_locked(void)
{
    return s_snap.chat_mode == CHAT_MODE_PRIVATE && s_snap.peer_id == CHAT_AI_PEER_ID;
}

/* 追加一条消息，超过上限时丢掉最旧的（AI 会话最多保留 CHAT_MAX_MSGS 条） */
static void msg_push_locked(unsigned long long sender, const char *text)
{
    chat_msg_t *m;
    char        when[CHAT_TIME_MAX];

    now_time_str(when, sizeof(when));

    if(s_snap.msg_count >= CHAT_MAX_MSGS) {
        memmove(&s_snap.msgs[0], &s_snap.msgs[1],
                sizeof(chat_msg_t) * (CHAT_MAX_MSGS - 1));
        s_snap.msg_count = CHAT_MAX_MSGS - 1;
    }

    m = &s_snap.msgs[s_snap.msg_count++];
    memset(m, 0, sizeof(*m));
    m->sender_id = sender;
    snprintf(m->time, sizeof(m->time), "%s", when);
    snprintf(m->content, sizeof(m->content), "%s", text);
}

/* 落盘：一行一条，A 表示 AI、U 表示自己；调用方需持有 s_lock */
static void ai_persist_locked(void)
{
    FILE *f = fopen(AI_HISTORY_FILE ".tmp", "w");

    if(f == NULL) {
        return;
    }

    for(unsigned i = 0; i < s_snap.msg_count; i++) {
        const chat_msg_t *m = &s_snap.msgs[i];
        fprintf(f, "%c %s %s\n",
                m->sender_id == CHAT_AI_PEER_ID ? 'A' : 'U', m->time, m->content);
    }

    fclose(f);
    rename(AI_HISTORY_FILE ".tmp", AI_HISTORY_FILE);
}

/* 把历史文件读回快照（只在打开 AI 会话时调用） */
static void ai_load_history(void)
{
    static chat_msg_t buf[CHAT_MAX_MSGS];
    unsigned          n = 0;
    char              line[CHAT_TEXT_MAX + 96];
    FILE             *f = fopen(AI_HISTORY_FILE, "r");

    if(f == NULL) {
        return;
    }

    while(n < CHAT_MAX_MSGS && fgets(line, sizeof(line), f) != NULL) {
        char role = 0;
        char when[CHAT_TIME_MAX] = "";
        char text[CHAT_TEXT_MAX] = "";

        if(sscanf(line, "%c %31s %511[^\n]", &role, when, text) < 3) {
            continue;
        }

        chat_msg_t *m = &buf[n++];
        memset(m, 0, sizeof(*m));
        m->sender_id = (role == 'A') ? CHAT_AI_PEER_ID : 0;
        snprintf(m->time, sizeof(m->time), "%s", when);
        snprintf(m->content, sizeof(m->content), "%s", text);
    }
    fclose(f);

    if(n == 0) {
        return;
    }

    LOCK();
    if(ai_active_locked()) {
        memcpy(s_snap.msgs, buf, sizeof(chat_msg_t) * n);
        s_snap.msg_count = n;
        bump_locked();
    }
    UNLOCK();
}

static void json_escape(FILE *f, const char *s)
{
    for(const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if(c == '"' || c == '\\') {
            fputc('\\', f);
            fputc((int)c, f);
        } else if(c < 0x20) {
            fputc(' ', f);
        } else {
            fputc((int)c, f);
        }
    }
}

/* 单独线程：拼请求 -> 跑脚本 -> 把回复追加到快照 */
static void *ai_worker(void *arg)
{
    char   path[64];
    char   cmd[192];
    char   reply[2048];
    size_t n = 0;
    FILE  *f;
    FILE  *p;
    int    ready = 0;

    (void)arg;

    snprintf(path, sizeof(path), "/tmp/ai_req_%d.json", (int)getpid());

    LOCK();
    if(!ai_active_locked()) {
        UNLOCK();
        return NULL;
    }

    f = fopen(path, "w");
    if(f != NULL) {
        unsigned first = (s_snap.msg_count > AI_CONTEXT_MSGS)
                             ? s_snap.msg_count - AI_CONTEXT_MSGS
                             : 0;
        int written = 0;

        fputs("{\"messages\":[", f);
        for(unsigned i = first; i < s_snap.msg_count; i++) {
            const chat_msg_t *m = &s_snap.msgs[i];
            if(strcmp(m->content, AI_PENDING_TEXT) == 0) {
                continue;
            }
            if(written++ > 0) {
                fputc(',', f);
            }
            fputs("{\"role\":", f);
            fputs(m->sender_id == CHAT_AI_PEER_ID ? "\"assistant\"" : "\"user\"", f);
            fputs(",\"content\":\"", f);
            json_escape(f, m->content);
            fputs("\"}", f);
        }
        fputs("]}", f);
        fclose(f);
        ready = 1;
    }
    UNLOCK();

    if(ready) {
        snprintf(cmd, sizeof(cmd), "python3 %s %s 2>/dev/null", AI_SCRIPT, path);

        p = popen(cmd, "r");
        if(p != NULL) {
            int c;
            while((c = fgetc(p)) != EOF && n + 1 < sizeof(reply)) {
                reply[n++] = (char)c;
            }
            pclose(p);
        }
        unlink(path);
    }

    /* 正文压成一行，去掉首尾空白 */
    {
        size_t w = 0;
        int    started = 0;

        for(size_t i = 0; i < n; i++) {
            char c = reply[i];
            if(c == '\n' || c == '\r' || c == '\t') {
                c = ' ';
            }
            if(!started && c == ' ') {
                continue;
            }
            started = 1;
            reply[w++] = c;
        }
        while(w > 0 && reply[w - 1] == ' ') {
            w--;
        }
        reply[w] = '\0';
        n = w;
    }

    if(n == 0) {
        snprintf(reply, sizeof(reply), "连接失败，稍后再试");
    } else if(n >= CHAT_TEXT_MAX) {
        /* 按 UTF-8 边界截断，避免最后一个汉字被切一半 */
        n = CHAT_TEXT_MAX - 1;
        while(n > 0 && ((unsigned char)reply[n] & 0xC0) == 0x80) {
            n--;
        }
        reply[n] = '\0';
    }

    LOCK();
    if(ai_active_locked()) {
        /* 用真正的回复替换“正在回复...”占位 */
        if(s_snap.msg_count > 0) {
            chat_msg_t *last = &s_snap.msgs[s_snap.msg_count - 1];
            if(last->sender_id == CHAT_AI_PEER_ID &&
               strcmp(last->content, AI_PENDING_TEXT) == 0) {
                s_snap.msg_count--;
            }
        }
        msg_push_locked(CHAT_AI_PEER_ID, reply);
        ai_persist_locked();
        bump_locked();
    }
    UNLOCK();

    return NULL;
}

/* 本地追加用户消息并起线程请求 AI，立即返回，不卡界面 */
static void ai_send_async(const char *text)
{
    pthread_t      th;
    pthread_attr_t attr;

    LOCK();
    msg_push_locked(0, text);
    /* 占位消息只给界面看，不写进历史文件 */
    ai_persist_locked();
    msg_push_locked(CHAT_AI_PEER_ID, AI_PENDING_TEXT);
    bump_locked();
    UNLOCK();

    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    if(pthread_create(&th, &attr, ai_worker, NULL) == 0) {
        pthread_detach(th);
    } else {
        set_error_msg("无法启动 AI 线程");
    }
    pthread_attr_destroy(&attr);
}

static void do_open_ai(void)
{
    LOCK();
    s_snap.chat_mode = CHAT_MODE_PRIVATE;
    s_snap.peer_id = CHAT_AI_PEER_ID;
    snprintf(s_snap.peer_name, sizeof(s_snap.peer_name), "%s", CHAT_AI_NAME);
    s_snap.msg_count = 0;
    s_snap.error[0] = '\0';
    bump_locked();
    UNLOCK();

    ai_load_history();
}

static void do_login(const char *user, const char *pass)
{
    char first[192];

    if(!worker_connected()) {
        if(!worker_connect()) {
            return;
        }
    }

    if(conn_send_line("LOGIN %s %s", user, pass) < 0) {
        io_failed("发送登录请求失败");
        return;
    }
    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }

    if(!reply_ok(first)) {
        handle_reply_line(first);

        LOCK();
        s_snap.logged_in = 0;
        bump_locked();
        UNLOCK();
        return;
    }

    unsigned long long id = 0;
    char nick[CHAT_NICKNAME_MAX] = "";
    sscanf(first + 2, "%llu %31[^\n]", &id, nick);

    LOCK();
    s_snap.logged_in = 1;
    s_snap.my_id = id;
    snprintf(s_snap.nickname, sizeof(s_snap.nickname), "%s", nick);
    s_snap.error[0] = '\0';
    snprintf(s_cred_user, sizeof(s_cred_user), "%s", user);
    snprintf(s_cred_pass, sizeof(s_cred_pass), "%s", pass);
    s_have_cred = 1;
    bump_locked();
    UNLOCK();

    do_refresh_rooms();
    do_fetch_convs();
}

static void do_register(const char *user, const char *pass, const char *nick)
{
    char first[192];

    if(!worker_connected()) {
        if(!worker_connect()) {
            return;
        }
    }

    if(conn_send_line("REGISTER %s %s %s", user, pass, nick) < 0) {
        io_failed("发送注册请求失败");
        return;
    }
    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }

    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    /* 注册成功后直接登录，省得用户再点一次 */
    do_login(user, pass);
}

static void do_logout(void)
{
    char first[192];

    if(worker_connected()) {
        if(conn_send_line("LOGOUT") == 0) {
            conn_read_reply(NULL, NULL, first, sizeof(first));
        }
    }

    LOCK();
    clear_session_locked();
    s_have_cred = 0;
    s_cred_user[0] = '\0';
    s_cred_pass[0] = '\0';
    bump_locked();
    UNLOCK();
}

static void do_disconnect(void)
{
    if(s_sock >= 0) {
        char first[64];
        if(conn_send_line("QUIT") == 0) {
            conn_read_reply(NULL, NULL, first, sizeof(first));
        }

        LOCK();
        s_abort_fd = -1;
        UNLOCK();

        close(s_sock);
        s_sock = -1;
        s_rpos = s_rlen = 0;
    }

    LOCK();
    s_snap.net = CHAT_NET_DISCONNECTED;
    clear_session_locked();
    bump_locked();
    UNLOCK();
}

static void room_line_cb(const char *line, void *ctx)
{
    if(strncmp(line, "ROOM ", 5) != 0) {
        return;
    }

    unsigned long long id = 0;
    unsigned long long owner = 0;
    int  pub = 0;
    char name[CHAT_ROOM_NAME_MAX] = "";
    int  n = sscanf(line, "ROOM %llu %llu %d %63[^\n]", &id, &owner, &pub, name);
    if(n < 3) {
        return;
    }

    int joined = (ctx != NULL);

    unsigned i;
    for(i = 0; i < s_tmp_room_count; i++) {
        if(s_tmp_rooms[i].id == id) {
            break;
        }
    }
    if(i == s_tmp_room_count) {
        if(s_tmp_room_count >= CHAT_MAX_ROOMS) {
            return;
        }
        memset(&s_tmp_rooms[i], 0, sizeof(s_tmp_rooms[i]));
        s_tmp_room_count++;
    }

    chat_room_t *r = &s_tmp_rooms[i];
    r->id = id;
    r->owner_id = owner;
    r->is_public = pub;
    snprintf(r->name, sizeof(r->name), "%s", name);
    if(joined) {
        r->joined = 1;
    }
}

static void do_refresh_rooms(void)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in) {
        return;
    }

    s_tmp_room_count = 0;

    if(conn_send_line("MYROOMS") < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(room_line_cb, (void *)1, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    if(conn_send_line("ROOMS") < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(room_line_cb, (void *)0, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    unsigned long long old_selected;
    unsigned long long selected = 0;

    LOCK();
    old_selected = s_snap.selected_room;
    memcpy(s_snap.rooms, s_tmp_rooms, sizeof(chat_room_t) * s_tmp_room_count);
    s_snap.room_count = s_tmp_room_count;

    int found = 0;
    for(unsigned i = 0; i < s_snap.room_count; i++) {
        if(s_snap.rooms[i].id == old_selected) {
            found = 1;
            break;
        }
    }
    if(!found) {
        s_snap.selected_room = 0;
        for(unsigned i = 0; i < s_snap.room_count; i++) {
            if(s_snap.rooms[i].joined) {
                s_snap.selected_room = s_snap.rooms[i].id;
                break;
            }
        }
        if(s_snap.selected_room != old_selected) {
            s_snap.msg_count = 0;
            s_snap.member_count = 0;
        }
    }
    selected = s_snap.selected_room;
    bump_locked();
    UNLOCK();

    if(selected != 0) {
        do_fetch_members(selected);
        /* 私聊视图下只更新房间列表，不要把群聊历史盖到当前消息上 */
        if(s_snap.chat_mode == CHAT_MODE_GROUP) {
            do_fetch_hist(selected);
        }
    }
}

static void msg_line_cb(const char *line, void *ctx)
{
    (void)ctx;

    if(strncmp(line, "MSG ", 4) != 0) {
        return;
    }
    if(s_tmp_msg_count >= CHAT_MAX_MSGS) {
        return;
    }

    unsigned long long id = 0;
    unsigned long long sender = 0;
    char when[CHAT_TIME_MAX] = "";
    char content[CHAT_TEXT_MAX] = "";
    int  n = sscanf(line, "MSG %llu %llu %31s %511[^\n]", &id, &sender, when, content);
    if(n < 4) {
        return;
    }

    chat_msg_t *m = &s_tmp_msgs[s_tmp_msg_count];
    memset(m, 0, sizeof(*m));
    m->id = id;
    m->sender_id = sender;
    snprintf(m->time, sizeof(m->time), "%s", when);
    snprintf(m->content, sizeof(m->content), "%s", content);
    s_tmp_msg_count++;
}

static int msgs_equal(const chat_msg_t *a, unsigned an, const chat_msg_t *b, unsigned bn)
{
    if(an != bn) {
        return 0;
    }
    for(unsigned i = 0; i < an; i++) {
        if(a[i].id != b[i].id ||
           a[i].sender_id != b[i].sender_id ||
           strcmp(a[i].time, b[i].time) != 0 ||
           strcmp(a[i].content, b[i].content) != 0) {
            return 0;
        }
    }
    return 1;
}

static void do_fetch_hist(unsigned long long room_id)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in || room_id == 0) {
        return;
    }

    s_tmp_msg_count = 0;

    if(conn_send_line("HIST %llu 30", room_id) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(msg_line_cb, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    LOCK();
    if(s_snap.selected_room == room_id && s_snap.chat_mode == CHAT_MODE_GROUP &&
       !msgs_equal(s_snap.msgs, s_snap.msg_count, s_tmp_msgs, s_tmp_msg_count)) {
        memcpy(s_snap.msgs, s_tmp_msgs, sizeof(chat_msg_t) * s_tmp_msg_count);
        s_snap.msg_count = s_tmp_msg_count;
        bump_locked();
    }
    UNLOCK();
}

/* 私聊历史：格式和 HIST 相同，只是范围变成“我和对方” */
static void do_fetch_private_hist(unsigned long long peer_id)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in || peer_id == 0 ||
       peer_id == CHAT_AI_PEER_ID) {
        return;
    }

    s_tmp_msg_count = 0;

    if(conn_send_line("PMHIST %llu 30", peer_id) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(msg_line_cb, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    LOCK();
    if(s_snap.chat_mode == CHAT_MODE_PRIVATE && s_snap.peer_id == peer_id &&
       !msgs_equal(s_snap.msgs, s_snap.msg_count, s_tmp_msgs, s_tmp_msg_count)) {
        memcpy(s_snap.msgs, s_tmp_msgs, sizeof(chat_msg_t) * s_tmp_msg_count);
        s_snap.msg_count = s_tmp_msg_count;
        if(s_tmp_msg_count > 0) {
            const chat_msg_t *last = &s_tmp_msgs[s_tmp_msg_count - 1];
            conv_touch_locked(peer_id, NULL, NULL, last->time, last->content);
        }
        bump_locked();
    }
    UNLOCK();
}

static void member_line_cb(const char *line, void *ctx)
{
    (void)ctx;

    if(strncmp(line, "MEMBER ", 7) != 0) {
        return;
    }
    if(s_tmp_member_count >= CHAT_MAX_MEMBERS) {
        return;
    }

    unsigned long long id = 0;
    int  role = 0;
    char user[CHAT_USERNAME_MAX] = "";
    char nick[CHAT_NICKNAME_MAX] = "";
    int  n = sscanf(line, "MEMBER %llu %d %31s %31[^\n]", &id, &role, user, nick);
    if(n < 3) {
        return;
    }

    chat_member_t *m = &s_tmp_members[s_tmp_member_count];
    memset(m, 0, sizeof(*m));
    m->id = id;
    m->role = role;
    snprintf(m->username, sizeof(m->username), "%s", user);
    snprintf(m->nickname, sizeof(m->nickname), "%s", nick);
    s_tmp_member_count++;
}

static int members_equal(const chat_member_t *a, unsigned an, const chat_member_t *b, unsigned bn)
{
    if(an != bn) {
        return 0;
    }
    for(unsigned i = 0; i < an; i++) {
        if(a[i].id != b[i].id ||
           a[i].role != b[i].role ||
           strcmp(a[i].username, b[i].username) != 0 ||
           strcmp(a[i].nickname, b[i].nickname) != 0) {
            return 0;
        }
    }
    return 1;
}

static void do_fetch_members(unsigned long long room_id)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in || room_id == 0) {
        return;
    }

    s_tmp_member_count = 0;

    if(conn_send_line("MEMBERS %llu", room_id) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(member_line_cb, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    LOCK();
    if(s_snap.selected_room == room_id &&
       !members_equal(s_snap.members, s_snap.member_count, s_tmp_members, s_tmp_member_count)) {
        memcpy(s_snap.members, s_tmp_members, sizeof(chat_member_t) * s_tmp_member_count);
        s_snap.member_count = s_tmp_member_count;
        bump_locked();
    }
    UNLOCK();
}

/* 全量账户列表：仅该房间群主/管理员可拉取，用于邀请面板 */
static void user_line_cb(const char *line, void *ctx)
{
    (void)ctx;

    if(strncmp(line, "USER ", 5) != 0) {
        return;
    }
    if(s_tmp_user_count >= CHAT_MAX_USERS) {
        return;
    }

    unsigned long long id = 0;
    char user[CHAT_USERNAME_MAX] = "";
    char nick[CHAT_NICKNAME_MAX] = "";
    int  n = sscanf(line, "USER %llu %31s %31[^\n]", &id, user, nick);
    if(n < 2) {
        return;
    }

    chat_user_t *u = &s_tmp_users[s_tmp_user_count];
    memset(u, 0, sizeof(*u));
    u->id = id;
    snprintf(u->username, sizeof(u->username), "%s", user);
    snprintf(u->nickname, sizeof(u->nickname), "%s", nick);
    s_tmp_user_count++;
}

static int users_equal(const chat_user_t *a, unsigned an, const chat_user_t *b, unsigned bn)
{
    if(an != bn) {
        return 0;
    }
    for(unsigned i = 0; i < an; i++) {
        if(a[i].id != b[i].id ||
           strcmp(a[i].username, b[i].username) != 0 ||
           strcmp(a[i].nickname, b[i].nickname) != 0) {
            return 0;
        }
    }
    return 1;
}

static void do_fetch_users(unsigned long long room_id)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in || room_id == 0) {
        return;
    }

    s_tmp_user_count = 0;

    if(conn_send_line("USERS %llu", room_id) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(user_line_cb, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        /* 老服务端可能还没有 USERS 命令；失败时就近展示成员列表，不弹错误 */
        return;
    }

    LOCK();
    if(s_snap.selected_room == room_id &&
       !users_equal(s_snap.users, s_snap.user_count, s_tmp_users, s_tmp_user_count)) {
        memcpy(s_snap.users, s_tmp_users, sizeof(chat_user_t) * s_tmp_user_count);
        s_snap.user_count = s_tmp_user_count;
        bump_locked();
    }
    UNLOCK();
}

/*
 * 可选联系人目录：对所有登录用户展示“其他用户”，不跟群主权限绑定。
 * 服务端 USERS 已对所有登录用户开放且房间参数可选，优先直接拿全量账户；
 * 老服务端拒绝时再回退为逐个拉已知房间的 MEMBERS 汇总去重。
 */
static int dir_contains(const chat_user_t *arr, unsigned n, unsigned long long id)
{
    for(unsigned i = 0; i < n; i++) {
        if(arr[i].id == id) {
            return 1;
        }
    }
    return 0;
}

static int dir_equal(const chat_user_t *a, unsigned an, const chat_user_t *b, unsigned bn)
{
    if(an != bn) {
        return 0;
    }
    for(unsigned i = 0; i < an; i++) {
        if(a[i].id != b[i].id ||
           strcmp(a[i].username, b[i].username) != 0 ||
           strcmp(a[i].nickname, b[i].nickname) != 0) {
            return 0;
        }
    }
    return 1;
}

static void dir_store(const chat_user_t *list, unsigned n)
{
    LOCK();
    if(!dir_equal(s_snap.dir_users, s_snap.dir_count, list, n)) {
        memcpy(s_snap.dir_users, list, sizeof(chat_user_t) * n);
        s_snap.dir_count = n;
        bump_locked();
    }
    UNLOCK();
}

static void do_fetch_directory(void)
{
    unsigned long long rooms[CHAT_MAX_ROOMS];
    unsigned room_n = 0;
    unsigned long long my_id = 0;

    if(!worker_connected() || !s_snap.logged_in) {
        return;
    }

    LOCK();
    my_id = s_snap.my_id;
    for(unsigned i = 0; i < s_snap.room_count && room_n < CHAT_MAX_ROOMS; i++) {
        rooms[room_n++] = s_snap.rooms[i].id;
    }
    UNLOCK();

    s_tmp_dir_count = 0;

    /* 优先 USERS：不传房间 id，任何登录用户都能拿到全量账户（含从未进过房间的用户） */
    {
        char first[192];

        s_tmp_user_count = 0;
        if(conn_send_line("USERS") < 0) {
            io_failed("发送请求失败");
            return;
        }
        if(conn_read_reply(user_line_cb, NULL, first, sizeof(first)) != 0) {
            io_failed("服务器无响应");
            return;
        }
        if(reply_ok(first)) {
            for(unsigned i = 0; i < s_tmp_user_count && s_tmp_dir_count < CHAT_MAX_DIRECTORY; i++) {
                if(s_tmp_users[i].id != my_id) {
                    s_tmp_dir[s_tmp_dir_count++] = s_tmp_users[i];
                }
            }
            dir_store(s_tmp_dir, s_tmp_dir_count);
            return;
        }
    }

    /* 回退：汇总所有已知房间（公开房间 + 我加入的房间）的成员 */
    for(unsigned r = 0; r < room_n; r++) {
        char first[192];

        s_tmp_member_count = 0;
        if(conn_send_line("MEMBERS %llu", rooms[r]) < 0) {
            io_failed("发送请求失败");
            return;
        }
        if(conn_read_reply(member_line_cb, NULL, first, sizeof(first)) != 0) {
            io_failed("服务器无响应");
            return;
        }
        if(!reply_ok(first)) {
            continue;  /* 单个房间失败不影响其它房间 */
        }

        for(unsigned i = 0; i < s_tmp_member_count && s_tmp_dir_count < CHAT_MAX_DIRECTORY; i++) {
            const chat_member_t *m = &s_tmp_members[i];
            if(m->id == my_id || dir_contains(s_tmp_dir, s_tmp_dir_count, m->id)) {
                continue;
            }
            chat_user_t *u = &s_tmp_dir[s_tmp_dir_count++];
            u->id = m->id;
            snprintf(u->username, sizeof(u->username), "%s", m->username);
            snprintf(u->nickname, sizeof(u->nickname), "%s", m->nickname);
        }
    }

    dir_store(s_tmp_dir, s_tmp_dir_count);
}

/* 私聊会话列表：PMCONVS 返回“我和谁聊过 + 最后一条消息” */
static void conv_line_cb(const char *line, void *ctx)
{
    (void)ctx;

    if(strncmp(line, "CONV ", 5) != 0) {
        return;
    }
    if(s_tmp_conv_count >= CHAT_MAX_CONVS) {
        return;
    }

    unsigned long long id = 0;
    char user[CHAT_USERNAME_MAX] = "";
    char nick[CHAT_NICKNAME_MAX] = "";
    char when[CHAT_TIME_MAX] = "";
    char text[CHAT_TEXT_MAX] = "";
    int  n = sscanf(line, "CONV %llu %31s %31s %31s %511[^\n]",
                    &id, user, nick, when, text);
    if(n < 4) {
        return;
    }

    chat_conv_t *c = &s_tmp_convs[s_tmp_conv_count];
    memset(c, 0, sizeof(*c));
    c->id = id;
    snprintf(c->username, sizeof(c->username), "%s", user);
    snprintf(c->nickname, sizeof(c->nickname), "%s", nick);
    snprintf(c->last_time, sizeof(c->last_time), "%s", when);
    snprintf(c->last_text, sizeof(c->last_text), "%s", text);
    s_tmp_conv_count++;
}

static int convs_equal(const chat_conv_t *a, unsigned an, const chat_conv_t *b, unsigned bn)
{
    if(an != bn) {
        return 0;
    }
    for(unsigned i = 0; i < an; i++) {
        if(a[i].id != b[i].id ||
           strcmp(a[i].username, b[i].username) != 0 ||
           strcmp(a[i].nickname, b[i].nickname) != 0 ||
           strcmp(a[i].last_time, b[i].last_time) != 0 ||
           strcmp(a[i].last_text, b[i].last_text) != 0) {
            return 0;
        }
    }
    return 1;
}

static void do_fetch_convs(void)
{
    char first[192];

    if(!worker_connected() || !s_snap.logged_in) {
        return;
    }

    s_tmp_conv_count = 0;

    if(conn_send_line("PMCONVS 30") < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(conv_line_cb, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        /* 老服务端可能还没有 PMCONVS；保留本地会话列表，不弹错误 */
        return;
    }

    LOCK();
    if(!convs_equal(s_snap.convs, s_snap.conv_count, s_tmp_convs, s_tmp_conv_count)) {
        memcpy(s_snap.convs, s_tmp_convs, sizeof(chat_conv_t) * s_tmp_conv_count);
        s_snap.conv_count = s_tmp_conv_count;
        bump_locked();
    }
    UNLOCK();
}

/* 邀请成员：服务端按用户名查找用户并写入 room_members */
static void do_invite_member(unsigned long long room_id, const char *username)
{
    char first[192];

    if(!s_snap.logged_in) {
        set_error_msg("请先登录");
        return;
    }
    if(room_id == 0 || username == NULL || username[0] == '\0') {
        set_error_msg("名称错误");
        return;
    }
    if(!worker_connected() && !worker_connect()) {
        return;
    }

    if(conn_send_line("INVITE %llu %s", room_id, username) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    do_fetch_members(room_id);
    do_fetch_users(room_id);
}

static void do_select_room(unsigned long long room_id)
{
    int joined = 0;

    if(!s_snap.logged_in) {
        return;
    }

    LOCK();
    for(unsigned i = 0; i < s_snap.room_count; i++) {
        if(s_snap.rooms[i].id == room_id) {
            joined = s_snap.rooms[i].joined;
            break;
        }
    }
    if(joined &&
       (s_snap.selected_room != room_id || s_snap.chat_mode != CHAT_MODE_GROUP)) {
        s_snap.selected_room = room_id;
        s_snap.chat_mode = CHAT_MODE_GROUP;
        s_snap.peer_id = 0;
        s_snap.peer_name[0] = '\0';
        s_snap.msg_count = 0;
        s_snap.member_count = 0;
        bump_locked();
    }
    UNLOCK();

    if(!joined) {
        set_error_msg("只能进入已加入的房间");
        return;
    }

    do_fetch_hist(room_id);
    do_fetch_members(room_id);
}

/* 打开与某个成员的私聊视图 */
static void do_open_private(unsigned long long user_id, const char *nickname)
{
    if(!s_snap.logged_in) {
        set_error_msg("请先登录");
        return;
    }
    if(user_id == 0 || user_id == s_snap.my_id || user_id == CHAT_AI_PEER_ID) {
        return;
    }

    LOCK();
    s_snap.chat_mode = CHAT_MODE_PRIVATE;
    s_snap.peer_id = user_id;
    snprintf(s_snap.peer_name, sizeof(s_snap.peer_name), "%s", nickname != NULL ? nickname : "");
    s_snap.msg_count = 0;
    s_snap.error[0] = '\0';
    conv_touch_locked(user_id, NULL, nickname, NULL, NULL);
    bump_locked();
    UNLOCK();

    do_fetch_private_hist(user_id);
}

/* 从私聊切回群聊 */
static void do_show_group(void)
{
    unsigned long long room;

    if(!s_snap.logged_in) {
        return;
    }

    LOCK();
    room = s_snap.selected_room;
    if(s_snap.chat_mode != CHAT_MODE_GROUP) {
        s_snap.chat_mode = CHAT_MODE_GROUP;
        s_snap.peer_id = 0;
        s_snap.peer_name[0] = '\0';
        s_snap.msg_count = 0;
        bump_locked();
    }
    UNLOCK();

    if(room != 0) {
        do_fetch_hist(room);
        do_fetch_members(room);
    }
}

/* 创建房间成功后刷新列表并进入新房间 */
static void do_create_room(const char *name, int is_public)
{
    char first[192];
    unsigned long long new_id = 0;

    if(!s_snap.logged_in) {
        set_error_msg("请先登录");
        return;
    }
    if(name == NULL || name[0] == '\0') {
        set_error_msg("名称错误");
        return;
    }
    if(!worker_connected() && !worker_connect()) {
        return;
    }

    if(conn_send_line("CREATE %s %s", name, is_public ? "public" : "private") < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    sscanf(first + 2, "%llu", &new_id);

    do_refresh_rooms();
    if(new_id != 0) {
        do_select_room(new_id);
    }
}

static void do_join_room(unsigned long long room_id)
{
    char first[192];

    if(!s_snap.logged_in) {
        set_error_msg("请先登录");
        return;
    }
    if(room_id == 0) {
        return;
    }
    if(!worker_connected() && !worker_connect()) {
        return;
    }

    if(conn_send_line("JOIN %llu", room_id) < 0) {
        io_failed("发送请求失败");
        return;
    }
    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }

    if(!reply_ok(first)) {
        int  code = 0;
        char desc[96] = "";
        sscanf(first + 3, " %d %95[^\n]", &code, desc);

        /* -7 = 已经在房间里，当成成功处理，刷新后直接进入 */
        if(code != -7) {
            handle_reply_line(first);
            return;
        }
    }

    LOCK();
    s_snap.error[0] = '\0';
    UNLOCK();

    do_refresh_rooms();
    do_select_room(room_id);
}

static void do_send(const char *text)
{
    char first[192];
    char clean[CHAT_TEXT_MAX];
    unsigned long long room = 0;
    unsigned long long peer = 0;
    int mode;
    int is_ai;

    LOCK();
    mode = s_snap.chat_mode;
    room = s_snap.selected_room;
    peer = s_snap.peer_id;
    UNLOCK();

    is_ai = (mode == CHAT_MODE_PRIVATE && peer == CHAT_AI_PEER_ID);

    /* AI 会话在本地，没登录也能聊 */
    if(!is_ai && !s_snap.logged_in) {
        set_error_msg("请先登录");
        return;
    }

    if(mode == CHAT_MODE_PRIVATE) {
        if(peer == 0) {
            return;
        }
    } else if(room == 0) {
        set_error_msg("请先选择房间");
        return;
    }

    /* 协议一条命令一行，正文里的换行会破坏格式，统一换成空格 */
    size_t j = 0;
    for(size_t i = 0; text[i] != '\0' && j + 1 < sizeof(clean); i++) {
        char c = text[i];
        if(c == '\n' || c == '\r') {
            c = ' ';
        }
        clean[j++] = c;
    }
    clean[j] = '\0';
    if(j == 0) {
        return;
    }

    if(is_ai) {
        ai_send_async(clean);
        return;
    }

    if(mode == CHAT_MODE_PRIVATE) {
        if(conn_send_line("PM %llu %s", peer, clean) < 0) {
            io_failed("发送请求失败");
            return;
        }
    } else {
        if(conn_send_line("SAY %llu %s", room, clean) < 0) {
            io_failed("发送请求失败");
            return;
        }
    }

    if(conn_read_reply(NULL, NULL, first, sizeof(first)) != 0) {
        io_failed("服务器无响应");
        return;
    }
    if(!reply_ok(first)) {
        handle_reply_line(first);
        return;
    }

    if(mode == CHAT_MODE_PRIVATE) {
        do_fetch_private_hist(peer);
    } else {
        do_fetch_hist(room);
    }
}

static void do_poll(void)
{
    unsigned long long room;
    unsigned long long peer;
    int mode;

    if(!worker_connected() || !s_snap.logged_in) {
        return;
    }

    LOCK();
    mode = s_snap.chat_mode;
    room = s_snap.selected_room;
    peer = s_snap.peer_id;
    UNLOCK();

    /* AI 会话数据在本地，不占用服务端连接 */
    if(mode == CHAT_MODE_PRIVATE && peer == CHAT_AI_PEER_ID) {
        return;
    }

    s_poll_ticks++;

    if(mode == CHAT_MODE_PRIVATE) {
        if(peer != 0) {
            do_fetch_private_hist(peer);
        }
    } else if(room != 0) {
        do_fetch_hist(room);

        /* 成员变化不频繁，20 秒顺带刷新一次 */
        if(s_poll_ticks % 10 == 0) {
            do_fetch_members(room);
        }
    }

    /* 房间列表、私聊会话都 30 秒刷新一次 */
    if(s_poll_ticks % 15 == 0) {
        do_refresh_rooms();
        do_fetch_convs();
    }
}

/* 连接成功后，如果有保存的账号就自动登录 */
static void connect_and_login(void)
{
    char user[CHAT_USERNAME_MAX];
    char pass[CHAT_PASSWORD_MAX];
    int  have;

    if(!worker_connect()) {
        return;
    }

    LOCK();
    have = s_have_cred;
    snprintf(user, sizeof(user), "%s", s_cred_user);
    snprintf(pass, sizeof(pass), "%s", s_cred_pass);
    UNLOCK();

    if(have) {
        do_login(user, pass);
    }
}

/* ------------------------------ 命令分发 ------------------------------ */

static void dispatch(const chat_cmd_t *cmd)
{
    switch(cmd->type) {
    case CMD_CONNECT:
        connect_and_login();
        break;
    case CMD_DISCONNECT:
        do_disconnect();
        break;
    case CMD_LOGIN:
        do_login(cmd->user, cmd->pass);
        break;
    case CMD_REGISTER:
        do_register(cmd->user, cmd->pass, cmd->nick);
        break;
    case CMD_LOGOUT:
        do_logout();
        break;
    case CMD_SELECT_ROOM:
        do_select_room(cmd->room_id);
        break;
    case CMD_JOIN:
        do_join_room(cmd->room_id);
        break;
    case CMD_CREATE:
        do_create_room(cmd->text, cmd->is_public);
        break;
    case CMD_INVITE:
        do_invite_member(cmd->room_id, cmd->user);
        break;
    case CMD_PRIVATE:
        do_open_private(cmd->room_id, cmd->nick);
        break;
    case CMD_AI_OPEN:
        do_open_ai();
        break;
    case CMD_GROUP:
        do_show_group();
        break;
    case CMD_SAY:
        do_send(cmd->text);
        break;
    case CMD_POLL:
        do_poll();
        break;
    case CMD_MEMBERS: {
        unsigned long long room;
        LOCK();
        room = s_snap.selected_room;
        UNLOCK();
        do_fetch_members(room);
        break;
    }
    case CMD_USERS: {
        unsigned long long room;
        LOCK();
        room = s_snap.selected_room;
        UNLOCK();
        do_fetch_users(room);
        break;
    }
    case CMD_DIRECTORY:
        do_fetch_directory();
        break;
    case CMD_CONVS:
        do_fetch_convs();
        break;
    case CMD_REFRESH_ROOMS:
        do_refresh_rooms();
        break;
    default:
        break;
    }
}

static void *worker_main(void *arg)
{
    /* 命令体带 512 字节正文，放静态区控制工作线程栈占用（仅本线程访问） */
    static chat_cmd_t cmd;

    (void)arg;

    for(;;) {
        int  has = 0;
        int  reconnect = 0;
        int  stop;

        memset(&cmd, 0, sizeof(cmd));

        LOCK();
        for(;;) {
            if(s_stop) {
                break;
            }
            if(s_qcount > 0) {
                cmd = s_queue[s_qhead];
                s_qhead = (s_qhead + 1) % CMD_QUEUE_SIZE;
                s_qcount--;
                has = 1;
                break;
            }
            if(s_page_active && s_sock < 0 && now_ms() >= s_retry_at_ms) {
                reconnect = 1;
                break;
            }

            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            ts.tv_nsec += 250 * 1000000L;
            if(ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&s_cond, &s_lock, &ts);
        }
        stop = s_stop;
        UNLOCK();

        if(stop) {
            break;
        }

        if(has) {
            dispatch(&cmd);
        } else if(reconnect) {
            connect_and_login();
        }
    }

    if(s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
        s_abort_fd = -1;
    }

    return NULL;
}

/* ------------------------------ 对外接口 ------------------------------ */

static int enqueue_locked(const chat_cmd_t *cmd)
{
    if(s_qcount >= CMD_QUEUE_SIZE) {
        return 0;
    }

    s_queue[s_qtail] = *cmd;
    s_qtail = (s_qtail + 1) % CMD_QUEUE_SIZE;
    s_qcount++;
    pthread_cond_signal(&s_cond);

    return 1;
}

void chat_service_init(void)
{
    if(s_started) {
        return;
    }

    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.net = CHAT_NET_DISCONNECTED;
    s_sock = -1;
    s_abort_fd = -1;
    s_version = 0;
    s_qhead = s_qtail = s_qcount = 0;
    s_page_active = 0;
    s_stop = 0;
    s_retry_at_ms = 0;
    s_have_cred = 0;
    s_cred_user[0] = '\0';
    s_cred_pass[0] = '\0';

    if(pthread_create(&s_thread, NULL, worker_main, NULL) != 0) {
        return;
    }

    s_started = 1;
}

void chat_service_shutdown(void)
{
    if(!s_started) {
        return;
    }

    LOCK();
    s_stop = 1;
    if(s_abort_fd >= 0) {
        shutdown(s_abort_fd, SHUT_RDWR);
    }
    pthread_cond_signal(&s_cond);
    UNLOCK();

    pthread_join(s_thread, NULL);
    s_started = 0;
}

static void post(const chat_cmd_t *cmd)
{
    if(!s_started) {
        return;
    }

    LOCK();
    enqueue_locked(cmd);
    UNLOCK();
}

void chat_service_connect(void)
{
    chat_cmd_t cmd;

    chat_service_init();

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;

    LOCK();
    s_page_active = 1;
    s_retry_at_ms = 0;
    enqueue_locked(&cmd);
    UNLOCK();
}

void chat_service_disconnect(void)
{
    chat_cmd_t cmd;

    if(!s_started) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DISCONNECT;

    LOCK();
    s_page_active = 0;
    /* 让阻塞在 recv 的工作线程立刻醒来，尽快释放服务端的连接 */
    if(s_abort_fd >= 0) {
        shutdown(s_abort_fd, SHUT_RDWR);
    }
    enqueue_locked(&cmd);
    UNLOCK();
}

void chat_service_login(const char *username, const char *password)
{
    chat_cmd_t cmd;

    if(username == NULL || password == NULL) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.user, sizeof(cmd.user), "%s", username);
    snprintf(cmd.pass, sizeof(cmd.pass), "%s", password);
    post(&cmd);
}

void chat_service_register(const char *username, const char *password, const char *nickname)
{
    chat_cmd_t cmd;

    if(username == NULL || password == NULL || nickname == NULL) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REGISTER;
    snprintf(cmd.user, sizeof(cmd.user), "%s", username);
    snprintf(cmd.pass, sizeof(cmd.pass), "%s", password);
    snprintf(cmd.nick, sizeof(cmd.nick), "%s", nickname);
    post(&cmd);
}

void chat_service_logout(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGOUT;
    post(&cmd);
}

void chat_service_select_room(unsigned long long room_id)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_SELECT_ROOM;
    cmd.room_id = room_id;
    post(&cmd);
}

void chat_service_join_room(unsigned long long room_id)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_JOIN;
    cmd.room_id = room_id;
    post(&cmd);
}

void chat_service_create_room(const char *name, int is_public)
{
    chat_cmd_t cmd;

    if(name == NULL || name[0] == '\0') {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CREATE;
    cmd.is_public = is_public ? 1 : 0;
    snprintf(cmd.text, sizeof(cmd.text), "%s", name);
    post(&cmd);
}

void chat_service_invite_member(unsigned long long room_id, const char *username)
{
    chat_cmd_t cmd;

    if(username == NULL || username[0] == '\0') {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_INVITE;
    cmd.room_id = room_id;
    snprintf(cmd.user, sizeof(cmd.user), "%s", username);
    post(&cmd);
}

void chat_service_open_private(unsigned long long user_id, const char *nickname)
{
    chat_cmd_t cmd;

    if(user_id == 0) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PRIVATE;
    cmd.room_id = user_id;
    snprintf(cmd.nick, sizeof(cmd.nick), "%s", nickname != NULL ? nickname : "");
    post(&cmd);
}

void chat_service_open_ai(void)
{
    chat_cmd_t cmd;

    chat_service_init();

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_AI_OPEN;
    post(&cmd);
}

void chat_service_show_group(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_GROUP;
    post(&cmd);
}

void chat_service_send(const char *text)
{
    chat_cmd_t cmd;

    if(text == NULL) {
        return;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_SAY;
    snprintf(cmd.text, sizeof(cmd.text), "%s", text);
    post(&cmd);
}

void chat_service_refresh_rooms(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REFRESH_ROOMS;
    post(&cmd);
}

void chat_service_refresh_members(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MEMBERS;
    post(&cmd);
}

void chat_service_request_users(unsigned long long room_id)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_USERS;
    cmd.room_id = room_id;
    post(&cmd);
}

void chat_service_request_directory(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DIRECTORY;
    post(&cmd);
}

void chat_service_request_convs(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONVS;
    post(&cmd);
}

void chat_service_poll(void)
{
    chat_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_POLL;
    post(&cmd);
}

unsigned chat_service_version(void)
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

int chat_service_snapshot(chat_snapshot_t *out)
{
    if(out == NULL) {
        return 0;
    }

    if(!s_started) {
        memset(out, 0, sizeof(*out));
        out->net = CHAT_NET_DISCONNECTED;
        return 0;
    }

    LOCK();
    *out = s_snap;
    UNLOCK();

    return 1;
}
