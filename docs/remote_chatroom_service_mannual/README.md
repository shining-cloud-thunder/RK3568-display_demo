# Chatroom Service 使用手册

基于 `chatroom_schema.sql` 实现的聊天室业务层，C 语言 + MySQL C API（libmysqlclient）。
业务逻辑按模块拆分在 `src/`，对外接口全部通过 `include/` 下的头文件暴露。

---

## 1. 目录结构

```
Chatroom_service/
├── include/
│   ├── chatroom.h           # 统一入口：一次引入全部接口
│   ├── cr_types.h           # 返回码、枚举常量、数据对象
│   ├── db.h                 # 数据库访问层（连接/执行/查询/事务/转义）
│   ├── user_service.h       # 用户业务接口
│   ├── room_service.h       # 房间业务接口
│   └── message_service.h    # 消息业务接口
├── src/
│   ├── chatroom.c           # 默认连接参数（读环境变量）
│   ├── cr_types.c           # 返回码转文本
│   ├── db.c                 # 数据库访问层实现
│   ├── user_service.c       # 注册/登录/资料/改密
│   ├── room_service.c       # 建房间/加入/退出/踢人/角色/解散
│   ├── message_service.c    # 群消息/私聊/历史/撤回
│   └── main.c               # 演示用命令行客户端
├── Makefile
└── README.md
```

表与模块的对应关系：

| 表 | 对应模块 |
|---|---|
| `users` | `user_service` |
| `rooms` | `room_service` |
| `room_members` | `room_service` |
| `messages` | `message_service` |

---

## 2. 环境准备

### 2.1 依赖

```bash
sudo apt-get update
sudo apt-get install -y gcc make libmysqlclient-dev libcrypt-dev
```

`libmysqlclient-dev` 提供 `mysql.h` 与 `mysql_config`；`libcrypt-dev` 提供 bcrypt
（`crypt_gensalt_rn` / `crypt_r`），用于生成与校验 `password_hash`。

### 2.2 建库建表

```bash
mysql -u root -p < chatroom_schema.sql
```

### 2.3 建业务账号

程序默认使用 `chatroom / chatroom123` 连接，只授予业务所需的 CRUD 权限：

```sql
CREATE USER IF NOT EXISTS 'chatroom'@'127.0.0.1' IDENTIFIED BY 'chatroom123';
GRANT SELECT, INSERT, UPDATE, DELETE ON Learning_Schema.* TO 'chatroom'@'127.0.0.1';
FLUSH PRIVILEGES;
```

> 生产环境请改成强密码，并通过环境变量注入，不要把口令写进代码。

---

## 3. 编译与运行

```bash
make            # 生成可执行文件 ./chatroom
make clean      # 清理 build/ 与 ./chatroom
```

运行演示 CLI：

```bash
./chatroom
```

CLI 支持的完整命令列表：

| 命令 | 说明 |
|---|---|
| `register <用户名> <密码> <昵称>` | 注册 |
| `login <用户名> <密码>` | 登录 |
| `logout` / `whoami` | 退出登录 / 查看当前用户 |
| `profile <昵称> [签名...]` | 修改昵称与签名 |
| `passwd <旧密码> <新密码>` | 修改密码 |
| `rooms` / `myrooms` | 公开房间 / 我加入的房间 |
| `create <名称> <public\|private> [描述]` | 创建房间，创建者自动成为群主 |
| `join <房间id>` / `leave <房间id>` | 加入 / 退出房间 |
| `members <房间id>` | 成员列表 |
| `send <房间id> <内容...>` | 发群消息 |
| `pm <用户id> <内容...>` | 发私聊 |
| `history <房间id> [条数]` | 房间历史（旧 → 新） |
| `pmhistory <用户id> [条数]` | 私聊历史（旧 → 新） |
| `recall <消息id>` | 撤回消息 |
| `help` / `quit` | 帮助 / 退出 |

一次典型流程：

```text
register alice Passw0rd 爱丽丝
login alice Passw0rd
create 学习小组 public 一起学Linux     -> 房间 id=1
（另一个终端）
register bob Passw0rd 鲍勃
login bob Passw0rd
join 1
send 1 大家好，我是鲍勃
history 1
```

> `./chatroom` 是本地演示 CLI，不是网络服务。给其他开发板/客户端用的是 `tcp_server`：

```bash
make tcp_server
./tcp_server        # 监听 0.0.0.0:9000
```

TCP 接口（含 `INVITE` / `USERS`）的完整说明见 `TCP_REMOTE_CLIENT.md`。

---

## 4. 在自己的代码里调用

只需要包含一个头文件：

```c
#include "chatroom.h"
```

### 4.1 最小示例

```c
#include <stdio.h>
#include "chatroom.h"

int main(void)
{
    char err[CR_ERRMSG_MAX];
    uint64_t uid = 0, room_id = 0;
    cr_user_t user;

    db_conn_t *db = chatroom_db_open_default(err, sizeof(err));
    if (!db) {
        fprintf(stderr, "连接失败: %s\n", err);
        return 1;
    }

    int rc = cr_user_register(db, "alice", "Passw0rd", "爱丽丝", &uid);
    if (rc != CR_SUCCESS && rc != CR_ERR_DUPLICATE) {
        printf("注册失败: %s\n", cr_status_str(rc));
        db_close(db);
        return 1;
    }

    rc = cr_user_login(db, "alice", "Passw0rd", "127.0.0.1", &user);
    if (rc == CR_SUCCESS) {
        printf("登录成功: id=%llu nickname=%s\n",
               (unsigned long long)user.id, user.nickname);
    }

    rc = cr_room_create(db, user.id, "测试房间", "demo", 1, &room_id);
    if (rc == CR_SUCCESS)
        printf("房间创建成功: %llu\n", (unsigned long long)room_id);

    db_close(db);
    return 0;
}
```

### 4.2 编译链接

方式一：复用 make 产出的目标文件（排除 CLI 的 `main.o`）

```bash
gcc -std=c11 -D_GNU_SOURCE -Iinclude app.c \
    build/db.o build/cr_types.o build/chatroom.o \
    build/user_service.o build/room_service.o build/message_service.o \
    $(mysql_config --libs) -lcrypt -o app
```

方式二：直接把源码编进自己的工程

```bash
gcc -std=c11 -D_GNU_SOURCE -Iinclude app.c src/db.c src/cr_types.c src/chatroom.c \
    src/user_service.c src/room_service.c src/message_service.c \
    $(mysql_config --libs) -lcrypt -o app
```

> `-D_GNU_SOURCE` 必须加，否则 `crypt_gensalt_rn` 不会被声明。

### 4.3 连接参数

`chatroom_db_open_default()` 从环境变量读取，未设置时用默认值：

| 环境变量 | 默认值 |
|---|---|
| `CHATROOM_DB_HOST` | `127.0.0.1` |
| `CHATROOM_DB_PORT` | `3306` |
| `CHATROOM_DB_USER` | `chatroom` |
| `CHATROOM_DB_PASSWORD` | `chatroom123` |
| `CHATROOM_DB_NAME` | `Learning_Schema` |

```bash
CHATROOM_DB_PASSWORD='***' ./chatroom
```

也可以直接用 `db_open()` 传入参数，完全绕过默认配置。

---

## 5. API 手册

所有接口返回 `cr_status_t`（成功为 `CR_SUCCESS`），失败时出参不被修改。

### 5.1 返回码

| 常量 | 值 | 含义 |
|---|---|---|
| `CR_SUCCESS` | 0 | 成功 |
| `CR_ERR_INVALID` | -1 | 参数不合法 |
| `CR_ERR_DB` | -2 | 数据库错误 |
| `CR_ERR_NOT_FOUND` | -3 | 目标不存在 |
| `CR_ERR_DUPLICATE` | -4 | 唯一键冲突（用户名 / 房间名） |
| `CR_ERR_AUTH` | -5 | 用户名或密码错误 |
| `CR_ERR_FORBIDDEN` | -6 | 无权限 / 账号被禁用 |
| `CR_ERR_EXISTS` | -7 | 关系已存在（已在房间内 / 消息已撤回） |

`cr_status_str(rc)` 可把返回码转成中文描述。

### 5.2 数据库层 `db.h`

| 函数 | 说明 |
|---|---|
| `db_open(host, user, pass, db, port, errbuf, errlen)` | 建立连接，失败返回 `NULL` |
| `db_close(conn)` | 关闭并释放连接 |
| `db_error(conn)` / `db_errno(conn)` | 最近一次错误文本 / errno |
| `db_ping(conn)` | 心跳检测 |
| `db_exec(conn, sql)` | 执行 INSERT/UPDATE/DELETE |
| `db_query(conn, sql)` | 执行 SELECT，返回结果集 |
| `db_result_next(res)` | 取下一行，返回 1/0 |
| `db_result_value / u64 / str` | 读取当前行各列 |
| `db_result_free(res)` | 释放结果集 |
| `db_last_insert_id` / `db_affected_rows` | 自增 id / 影响行数 |
| `db_escape` / `db_escape_dup` | SQL 字符串转义 |
| `db_begin` / `db_commit` / `db_rollback` | 事务控制 |

### 5.3 用户 `user_service.h`

```c
int cr_user_register(db, username, password, nickname, uint64_t *out_id);
int cr_user_login(db, username, password, client_ip, cr_user_t *out);
int cr_user_get_by_id(db, user_id, cr_user_t *out);
int cr_user_get_by_name(db, username, cr_user_t *out);
int cr_user_update_profile(db, user_id, nickname, avatar_url, signature);
int cr_user_change_password(db, user_id, old_password, new_password);
int cr_user_set_status(db, user_id, status);          /* 0 正常 / 1 禁用 */
int cr_user_exists(db, username);                     /* 1 存在 / 0 不存在 / <0 错误 */
int cr_user_list_all(db, offset, limit, out, cap, int *count);  /* 状态正常的全部账户，按 id 升序 */
```

- 用户名：3~32 位字母、数字、下划线，唯一。
- 密码：6~72 字节（bcrypt 只使用前 72 字节，已强制校验）。
- 存储：注册时生成 `$2b$12$...` 的 60 字符 bcrypt 哈希，登录时用 `crypt_r` 校验。
- `login` 会顺手刷新 `last_login_at` 与 `last_login_ip`。
- `update_profile` 传 `NULL` 表示该字段保持不变，传 `""` 表示清空。
- `cr_user_list_all` 供 TCP `USERS` 使用，默认按 id 升序、单页最多 100 条；
  TCP 层要先调用 `cr_room_member_role` 校验调用者是该房间群主/管理员。

### 5.4 房间 `room_service.h`

```c
int cr_room_create(db, owner_id, name, description, is_public, uint64_t *out_room_id);
int cr_room_get(db, room_id, cr_room_t *out);
int cr_room_list_public(db, offset, limit, out, cap, int *count);
int cr_room_list_for_user(db, user_id, offset, limit, out, cap, int *count);
int cr_room_join(db, room_id, user_id);
int cr_room_leave(db, room_id, user_id);
int cr_room_invite_member(db, room_id, operator_id, username, uint64_t *out_user_id);
int cr_room_member_role(db, room_id, user_id, int *role);
int cr_room_member_list(db, room_id, cr_member_t *out, cap, int *count);
int cr_room_kick_member(db, room_id, operator_id, target_id);
int cr_room_set_member_role(db, room_id, operator_id, target_id, role);
int cr_room_delete(db, room_id, operator_id);
```

规则：

- 创建房间后，创建者在 `room_members` 中自动写入 `role = 2(群主)`，整个插入放在事务里。
- 只有 `is_public = 1` 的房间允许自助 `join`，私有房间返回 `CR_ERR_FORBIDDEN`。
- 邀请（`cr_room_invite_member`）：群主或管理员可按**用户名**把目标用户直接写入 `room_members`（`role = 0`），无需对方同意。私有房间只能通过邀请拉人。房间/用户不存在返回 `CR_ERR_NOT_FOUND`，已是成员返回 `CR_ERR_DUPLICATE`，操作者无权限返回 `CR_ERR_FORBIDDEN`。
- 群主不能 `leave`，必须先转让或 `cr_room_delete` 解散。
- 踢人：管理员可踢普通成员；群主可踢管理员和成员；都不能踢群主。
- 改角色：仅群主可把成员设为管理员或降回成员。
- 解散：仅群主。`messages` 表没有指向 `rooms` 的外键，因此事务内先删该房间消息，再删房间（成员由 `ON DELETE CASCADE` 清理）。

角色常量：`CR_ROLE_MEMBER(0)` / `CR_ROLE_ADMIN(1)` / `CR_ROLE_OWNER(2)`。

### 5.5 消息 `message_service.h`

```c
int cr_msg_send_room(db, room_id, sender_id, msg_type, content, uint64_t *out_id);
int cr_msg_send_private(db, sender_id, receiver_id, msg_type, content, uint64_t *out_id);
int cr_msg_list_room(db, room_id, viewer_id, before_id, limit, out, cap, int *count);
int cr_msg_list_private(db, self_id, peer_id, before_id, limit, out, cap, int *count);
int cr_msg_list_private_convs(db, self_id, limit, out, cap, int *count);  /* 最近私聊会话，按最后消息倒序 */
int cr_msg_recall(db, msg_id, operator_id);
```

- 群消息：`room_id > 0`，`receiver_id` 存 `NULL`；发送者必须是房间成员。
- 私聊：`room_id = 0`，`receiver_id` 为对方；不允许发给自己，接收方必须存在。
- 历史：默认返回最新一页，**按时间升序（旧 → 新）**；`before_id` 传上一页最小 id 即可继续往前翻。
- 撤回：`is_deleted = 1` 软删除，历史与列表自动过滤。发送者本人可撤回；群内管理员/群主可撤回任意消息；私聊只有本人可撤回。
- 私聊会话列表：按最后一条消息时间倒序，返回对方 id / 用户名 / 昵称 / 最后消息；单页建议最多 50 条。

消息类型：`CR_MSG_TEXT(0)` / `CR_MSG_IMAGE(1)` / `CR_MSG_FILE(2)` / `CR_MSG_SYSTEM(3)`。

单条内容上限 `CR_MSG_CONTENT_MAX = 4096` 字节，超长返回 `CR_ERR_INVALID`。

---

## 6. 设计说明与注意事项

1. **成功码叫 `CR_SUCCESS` 而不是 `CR_OK`**
   MySQL 的 `<mysql/plugin_auth_common.h>` 定义了 `#define CR_OK -1`，与 `mysql.h` 出现在同一编译单元时会把枚举名替换掉，导致“成功被当成失败”。这是本项目实际踩过的坑，已改名规避。

2. **SQL 注入**
   当前用 `mysql_real_escape_string` 转义后拼 SQL。对学习项目足够，但生产建议改用预处理语句（`mysql_stmt_*`）。

3. **bcrypt 72 字节上限**
   bcrypt 只取密码前 72 字节，超出部分被静默忽略，因此接口层直接拒绝超长密码。

4. **字符集**
   连接建立时统一 `utf8mb4`，表默认 `utf8mb4_0900_ai_ci`；`password_hash` 为 `ascii_bin`，哈希本身是纯 ASCII。

5. **时间格式**
   `DATETIME` 输出为 `YYYY-MM-DD HH:MM:SS`，消息时间为 `DATETIME(3)`，带毫秒。

6. **分页上限**
   房间列表单页最多 `CR_ROOM_PAGE_MAX(100)` 条，消息单页最多 `CR_MSG_PAGE_MAX(100)` 条，超出会被截断。

7. **线程安全**
   `db_conn_t` 不是线程安全的。多线程请每个线程持有独立连接（或自行加连接池），不要把同一个连接跨线程共享。

---

## 7. 常见问题

**Q: 编译报 `mysql/mysql.h: No such file or directory`**
未安装开发包：`sudo apt-get install -y libmysqlclient-dev`。

**Q: 运行报 `Access denied for user 'chatroom'`**
业务账号未创建或密码不符，按第 2.3 节重新授权；或通过 `CHATROOM_DB_*` 环境变量改成你自己的账号。

**Q: 登录永远返回“用户名或密码错误”**
确认注册与登录用的是同一个数据库和账号；`password_hash` 必须是 60 字符的 `$2b$` 开头字符串，若不是，说明写入时列顺序或字符集出了问题。

**Q: 中文昵称插入报 `Incorrect string value`**
说明中文被写进了 `ascii_bin` 的 `password_hash` 列。检查 INSERT 的列顺序是否与值顺序一致。

**Q: 私聊历史查不到消息**
私聊消息的 `room_id` 是 0，查询条件必须是 `room_id=0` 且双方 id 有序匹配；直接按 `room_id` 查是查不到的。

---

## 8. 对外 TCP 服务（给其他开发板 / 客户端）

服务端编译产物 `tcp_server` 默认监听 `0.0.0.0:9000`，是给其他客户端接入的公开接口。

- 地址：`193.112.17.145:9000`
- 协议：纯 TCP 文本、UTF-8；一行一个请求，应答以单独一行 `.` 结束
- 认证：先 `REGISTER` 再 `LOGIN`；没有默认账号，也没有注册邀请码
- 并发：单线程，同一时刻只服务一个连接
- 安全：明文传输、无 TLS；密码在报文中可见，仅用于学习/演示

外部客户端只需要 TCP socket，不需要本项目代码和头文件。完整命令、权限、示例和移植清单见
`TCP_REMOTE_CLIENT.md`：第 0 节是最小接入示例，第 3.1 节是角色权限速查，第 12 节是开发板移植清单。

### 8.1 TCP 命令与业务函数对应

| TCP 命令 | 业务函数 |
|---|---|
| `REGISTER` / `LOGIN` | `cr_user_register` / `cr_user_login` |
| `ROOMS` / `MYROOMS` | `cr_room_list_public` / `cr_room_list_for_user` |
| `CREATE` | `cr_room_create` |
| `JOIN` / `LEAVE` | `cr_room_join` / `cr_room_leave` |
| `INVITE` | `cr_room_invite_member` |
| `USERS` | `cr_room_member_role` + `cr_user_list_all` |
| `MEMBERS` | `cr_room_member_list` |
| `SAY` / `HIST` | `cr_msg_send_room` / `cr_msg_list_room` |
| `PM` / `PMHIST` | `cr_msg_send_private` / `cr_msg_list_private` |
| `PMCONVS` | `cr_msg_list_private_convs` |
| `RECALL` | `cr_msg_recall` |

> `USERS` 的权限判断不在 `cr_user_list_all` 里：TCP 层要先调用 `cr_room_member_role`，
> 确认调用者是该房间群主/管理员后再返回全量账户。
