/**
 * @file chat_service.h
 * @brief 聊天数据服务：后台线程维护 TCP 连接，UI 只读快照
 *
 * 设计要点：
 *   - 所有网络阻塞操作都在工作线程里，LVGL 线程调用本文件的接口只会入队，不会卡住；
 *   - 工作线程一次只执行一条命令，符合服务端“单线程、一问一答”的协议；
 *   - UI 通过 version 判断快照是否变化，变化时才拷贝并重建控件。
 */

#ifndef CHAT_SERVICE_H
#define CHAT_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

#define CHAT_ROOM_NAME_MAX 64
#define CHAT_USERNAME_MAX  32
#define CHAT_PASSWORD_MAX  72
#define CHAT_NICKNAME_MAX  32
#define CHAT_TIME_MAX      32
#define CHAT_TEXT_MAX      512

#define CHAT_MAX_ROOMS   24
#define CHAT_MAX_MSGS    40
#define CHAT_MAX_MEMBERS 24
#define CHAT_MAX_USERS   50
#define CHAT_MAX_CONVS   30
#define CHAT_MAX_DIRECTORY CHAT_MAX_USERS

/* 当前消息视图：群聊 / 私聊 */
#define CHAT_MODE_GROUP   0
#define CHAT_MODE_PRIVATE 1

/* 内置 AI 会话：固定置顶在私聊列表，不参与服务端会话列表 */
#define CHAT_AI_PEER_ID  0xFFFFFFFFFFFFFFF1ULL
#define CHAT_AI_NAME     "大肥鱼-ai"

/* 网络状态：UI 顶栏的状态点按它变色 */
typedef enum {
    CHAT_NET_DISCONNECTED = 0,
    CHAT_NET_CONNECTING,
    CHAT_NET_CONNECTED,
    CHAT_NET_ERROR
} chat_net_state_t;

/* 房间：joined 表示“我加入了这个房间” */
typedef struct {
    unsigned long long id;
    unsigned long long owner_id;
    int                is_public;
    int                joined;
    char               name[CHAT_ROOM_NAME_MAX];
} chat_room_t;

/* 群聊消息：time 形如 2026-11-24T14:38:35.605000 */
typedef struct {
    unsigned long long id;
    unsigned long long sender_id;
    char               time[CHAT_TIME_MAX];
    char               content[CHAT_TEXT_MAX];
} chat_msg_t;

/* 房间成员：role 0 成员 / 1 管理员 / 2 群主 */
typedef struct {
    unsigned long long id;
    int                role;
    char               username[CHAT_USERNAME_MAX];
    char               nickname[CHAT_NICKNAME_MAX];
} chat_member_t;

/* 全量账户（用于邀请面板） */
typedef struct {
    unsigned long long id;
    char               username[CHAT_USERNAME_MAX];
    char               nickname[CHAT_NICKNAME_MAX];
} chat_user_t;

/* 一条 1 对 1 私聊会话（左栏“私聊”标签用） */
typedef struct {
    unsigned long long id;                 /* 对方用户 id */
    char               username[CHAT_USERNAME_MAX];
    char               nickname[CHAT_NICKNAME_MAX];
    char               last_time[CHAT_TIME_MAX];
    char               last_text[CHAT_TEXT_MAX];
} chat_conv_t;

/* UI 读到的完整状态快照 */
typedef struct {
    chat_net_state_t   net;
    int                logged_in;
    unsigned long long my_id;
    char               nickname[CHAT_NICKNAME_MAX];
    unsigned long long selected_room;

    /* 私聊视图：chat_mode 为 PRIVATE 时 msgs 是私聊记录 */
    int                chat_mode;
    unsigned long long peer_id;
    char               peer_name[CHAT_NICKNAME_MAX];

    /* 每次产生新错误时自增，UI 用它决定是否弹提示 */
    unsigned           error_seq;
    char               error[128];

    unsigned           room_count;
    chat_room_t        rooms[CHAT_MAX_ROOMS];

    unsigned           msg_count;
    chat_msg_t         msgs[CHAT_MAX_MSGS];

    unsigned           member_count;
    chat_member_t      members[CHAT_MAX_MEMBERS];

    unsigned           user_count;
    chat_user_t        users[CHAT_MAX_USERS];

    /* 可选联系人目录：聚合公开房间成员，给“新建私聊”补数据（新用户没有房间/会话） */
    unsigned           dir_count;
    chat_user_t        dir_users[CHAT_MAX_DIRECTORY];

    unsigned           conv_count;
    chat_conv_t        convs[CHAT_MAX_CONVS];
} chat_snapshot_t;

/** 启动工作线程（幂等，页面打开前调用一次即可）。 */
void chat_service_init(void);

/** 停止工作线程并断开连接（进程退出时可选调用）。 */
void chat_service_shutdown(void);

/** 标记页面已打开并请求连接；若之前保存过账号会自动重新登录。 */
void chat_service_connect(void);

/** 页面关闭时调用：断开连接（服务端单线程，避免一直占着）。 */
void chat_service_disconnect(void);

/** 登录（成功后自动拉房间列表并进入第一个已加入的房间）。 */
void chat_service_login(const char *username, const char *password);

/** 注册；成功后自动用同一账号登录。 */
void chat_service_register(const char *username, const char *password, const char *nickname);

/** 退出登录（连接保留，回到登录层）。 */
void chat_service_logout(void);

/** 切换当前房间，并立即拉历史与成员。 */
void chat_service_select_room(unsigned long long room_id);

/** 加入公开房间；成功后自动刷新房间列表并进入该房间。 */
void chat_service_join_room(unsigned long long room_id);

/** 创建房间（is_public 1 公开 / 0 私有）；成功后刷新列表并进入。 */
void chat_service_create_room(const char *name, int is_public);

/** 邀请成员进入房间（服务端按用户名查找）；仅群主/管理员有效。 */
void chat_service_invite_member(unsigned long long room_id, const char *username);

/** 打开与某个成员的私聊；昵称用于界面标题。 */
void chat_service_open_private(unsigned long long user_id, const char *nickname);

/** 打开内置 AI 私聊（不需要登录，消息由本地脚本请求 DeepSeek）。 */
void chat_service_open_ai(void);

/** 从私聊返回群聊视图。 */
void chat_service_show_group(void);

/** 在当前房间发送一条文本消息（成功后立即刷新历史）。 */
void chat_service_send(const char *text);

/** 手动刷新房间列表（我的房间 + 公开房间）。 */
void chat_service_refresh_rooms(void);

/** 手动刷新当前房间成员列表。 */
void chat_service_refresh_members(void);

/** 拉取全量账户列表（服务端仅允许该房间群主/管理员调用）。 */
void chat_service_request_users(unsigned long long room_id);

/** 聚合公开房间成员作为可选联系人（普通用户也能看到人，供新建私聊用）。 */
void chat_service_request_directory(void);

/** 拉取最近私聊会话列表（服务端 PMCONVS 命令）。 */
void chat_service_request_convs(void);

/** UI 每 2 秒调用一次：已登录且有房间时拉一次历史。 */
void chat_service_poll(void);

/** 快照版本号，变化说明有数据更新。 */
unsigned chat_service_version(void);

/** 拷贝一份快照，返回 1 表示成功。 */
int chat_service_snapshot(chat_snapshot_t *out);

#ifdef __cplusplus
}
#endif

#endif /* CHAT_SERVICE_H */
