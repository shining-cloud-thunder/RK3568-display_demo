# 远程客户端 TCP 连接手册（零基础版）

这份文档只回答一个问题：**我的客户端要发什么、会收到什么、怎么把数据取出来。**

服务端已经在 `src/tcp_server.c` 里实现好，客户端示例在 `src/tcp_client.c`。
照着本文一步步敲，就能从自己的电脑连上服务器并拿到数据。

---

## 1. 先搞懂：一次对话是什么样子

TCP 是"打电话"，连上之后双方可以一直说话：

```
客户端                                服务端
  |  ---- connect() 建立连接 ------->  |
  |  ---- 发一行 "LOGIN alice xxx\n" -> |
  |  <--- 回 "OK 9 爱丽丝二世\n" -------|
  |  <--- 回 ".\n"  （这一轮结束）-----|
  |  ---- 再发 "HIST 1 5\n" ----------> |
  |  <--- 回若干行 MSG ...\n ----------|
  |  <--- 回 ".\n" --------------------|
```

客户端每做一件事，只有 **三步**：

1. `send` 发一行请求（必须以 `\n` 结尾）
2. `recv` 一直读到单独一行 `.`
3. 拿到数据，想怎么显示就怎么显示

就这三步，所有命令都一样。

---

## 2. 协议规则（记住这 4 条）

1. **一条请求 = 一行文本**，结尾必须有 `\n`。
2. **一次应答 = 若干行**，最后单独一行是 `.`，看到 `.` 就说明这轮结束了。
3. 成功以 `OK` 开头，失败以 `ERR` 开头。
4. **空格是字段分隔符**。所以：昵称、房间名、密码、用户名里**不能有空格**；
   消息正文可以带空格，因为它永远放在最后一个字段。

> 连接空闲超过 **120 秒**没有任何请求，服务端会主动关闭连接。客户端需要能检测到断开，
> 然后重新 `connect` + `LOGIN`，否则界面上会表现为"突然没数据了"。

---

## 3. 命令总表

| 命令 | 要先登录吗 | 作用 |
|---|---|---|
| `PING` | 否 | 测试连接是否活着 |
| `REGISTER <用户名> <密码> <昵称>` | 否 | 注册 |
| `LOGIN <用户名> <密码>` | 否 | 登录 |
| `LOGOUT` | 是 | 退出登录（连接还在） |
| `ME` | 是 | 查看自己的资料 |
| `ROOMS` | 是 | 所有公开房间 |
| `MYROOMS` | 是 | 我加入的房间 |
| `CREATE <房间名> <public\|private> [描述]` | 是 | 创建房间，自己成为群主 |
| `JOIN <房间id>` | 是 | 加入公开房间 |
| `LEAVE <房间id>` | 是 | 退出房间 |
| `INVITE <房间id> <用户名>` | 是 | 邀请用户进房间（群主/管理员） |
| `USERS [房间id]` | 是 | 全部正常账户（任何登录用户；房间参数可忽略） |
| `MEMBERS <房间id>` | 是 | 房间成员列表 |
| `SAY <房间id> <内容>` | 是 | 发群消息 |
| `HIST <房间id> [条数]` | 是 | 拉群聊历史 |
| `PM <用户id> <内容>` | 是 | 发私聊 |
| `PMHIST <用户id> [条数]` | 是 | 拉私聊历史 |
| `PMCONVS [条数]` | 是 | 最近私聊会话列表 |
| `RECALL <消息id>` | 是 | 撤回消息 |
| `QUIT` | 否 | 断开连接 |

> 登录状态只在**当前这条 TCP 连接**里有效，断开重连要重新 `LOGIN`。

---

## 4. 逐条命令：发什么、收什么

下面每条都给出「发送的原文」和「收到的原文」。`...` 表示可以有多行。

### 4.1 PING —— 测试连接

发送：

```text
PING
```

收到：

```text
OK pong
.
```

用途：连接成功后第一件事就该发它，确认链路通。

---

### 4.2 REGISTER —— 注册

发送：

```text
REGISTER dave Passw0rd 戴夫
```

收到（成功）：

```text
OK 12
.
```

`12` 是新用户的 id。

失败示例（用户名已存在）：

```text
ERR -4 记录重复
.
```

规则：用户名 3~32 位字母/数字/下划线，密码 6~72 位，昵称不能带空格。

---

### 4.3 LOGIN —— 登录（最重要）

发送：

```text
LOGIN alice NewPass123
```

收到（成功）：

```text
OK 9 爱丽丝二世
.
```

依次是：`OK`、用户 id、昵称。

失败：

```text
ERR -5 用户名或密码错误
.
```

登录成功后，**这条连接**后续的命令才会被允许执行。服务端会记住你的 id。

---

### 4.4 LOGOUT —— 退出登录

发送：

```text
LOGOUT
```

收到：

```text
OK bye
.
```

连接不断开，只是忘了你是谁。之后需要用 `LOGIN` 重新登录。

---

### 4.5 ME —— 看自己的资料

发送：

```text
ME
```

收到：

```text
OK 9 alice 爱丽丝二世 正在学习Linux网络编程
.
```

字段依次是：`OK`、id、用户名、昵称、签名（没签名时是 `-`）。

---

### 4.6 ROOMS —— 所有公开房间

发送：

```text
ROOMS
```

收到：

```text
OK count=2
ROOM 1 9 1 学习小组
ROOM 2 12 1 测试房间
.
```

`count=2` 表示有 2 个房间。每个 `ROOM` 行：
`ROOM 房间id 群主id 是否公开 房间名`

`是否公开`：`1` 公开，`0` 私有。

---

### 4.7 MYROOMS —— 我加入的房间

发送：

```text
MYROOMS
```

收到格式和 `ROOMS` 完全一样，只是范围变成"我加入的"：

```text
OK count=1
ROOM 1 9 1 学习小组
.
```

---

### 4.8 CREATE —— 创建房间

发送：

```text
CREATE 测试房间 public 这是描述
```

收到：

```text
OK 2
.
```

`2` 是新房间 id，你会自动成为群主（role=2）。

第二个参数只能是 `public` 或 `private`。描述可以不写。

> 房间名不能带空格；描述可以带空格，因为它在最后。

---

### 4.9 JOIN —— 加入房间

发送：

```text
JOIN 1
```

收到：

```text
OK joined 1
.
```

只能加入公开房间（private 会返回 `ERR -6`）。已经在里面会返回 `ERR -7`。

---

### 4.10 LEAVE —— 退出房间

发送：

```text
LEAVE 1
```

收到：

```text
OK left 1
.
```

群主不能退出（返回 `ERR -6`），要先解散房间。

---

### 4.11 INVITE —— 邀请成员

发送：

```text
INVITE 2 alice
```

收到（成功）：

```text
OK invited alice
.
```

失败示例：

```text
ERR -3 用户或房间不存在
ERR -4 已经是成员
ERR -6 无权限
```

要点：

- 只有**群主或管理员**能邀请，普通成员发会得到 `ERR -6`。
- 目标是**用户名**，不是昵称。
- 被邀请人**不需要同意**，服务端直接把记录写进 `room_members`（角色为普通成员 `0`）。
- 对方下次拉 `MYROOMS` 就能看到这个房间。
- 私有房间不能靠 `JOIN` 进入，只能由群主/管理员 `INVITE`。

---

### 4.12 USERS —— 全量账户

发送（房间参数可选，`USERS`、`USERS 0`、`USERS 1` 效果相同，参数内容会被忽略）：

```text
USERS 1
```

收到：

```text
OK count=3
USER 9 alice 爱丽丝
USER 12 dave 戴夫
USER 13 probe508555 测试用户
.
```

每个 `USER` 行：`USER 用户id 用户名 昵称`

失败示例：

```text
ERR -5 请先 LOGIN
```

要点：

- **任何已登录用户**都可以调用，不再要求群主/管理员，也不再校验房间是否存在。
- 房间参数只是兼容旧客户端，写不写、写什么都行；系统里没有房间时也可以直接发 `USERS`。
- 返回的是**全部状态正常的账户**（`status = 0`）。
- 想看谁已经在群里，用 `MEMBERS`；想把人拉进来，用 `INVITE`（只有群主/管理员能拉人）。
- 按用户 id 升序，单次最多 100 条。

---

### 4.13 MEMBERS —— 成员列表

发送：

```text
MEMBERS 1
```

收到：

```text
OK count=2
MEMBER 9 2 alice 爱丽丝二世
MEMBER 12 0 dave 戴夫
.
```

每个 `MEMBER` 行：`MEMBER 用户id 角色 用户名 昵称`

角色：`0` 成员 / `1` 管理员 / `2` 群主。

---

### 4.14 SAY —— 发群消息

发送：

```text
SAY 1 hello from dave
```

收到：

```text
OK 5
.
```

`5` 是这条消息的 id。发送者必须已经在这个房间里，否则返回 `ERR -6`。

正文可以带空格，服务端会读到行尾。

---

### 4.15 HIST —— 拉群聊历史

发送（不写条数默认 10 条）：

```text
HIST 1 5
```

收到：

```text
OK count=3
MSG 3 9 2026-11-24T14:38:35.605000 群主来了
MSG 4 9 2026-11-24T14:44:39.777000 hello from tcp
MSG 5 12 2026-11-24T15:02:26.905000 hello from dave
.
```

每个 `MSG` 行：`MSG 消息id 发送者id 时间 正文`

时间里的空格被换成了 `T`，这样你可以直接按空格拆字段。
消息顺序是**旧 → 新**，直接从上往下显示就是聊天记录。

---

### 4.16 PM —— 发私聊

发送：

```text
PM 9 你好爱丽丝
```

收到：

```text
OK 6
.
```

`9` 是对方的用户 id。不能发给自己，对方必须存在。

---

### 4.17 PMHIST —— 拉私聊历史

发送：

```text
PMHIST 9 5
```

收到：

```text
OK count=1
MSG 6 12 2026-11-24T15:02:27.025000 你好爱丽丝
.
```

格式和 `HIST` 一样，只是范围变成"我和他之间的私聊"。

---

### 4.18 PMCONVS —— 私聊会话列表

发送（不写条数默认 20，上限 50）：

```text
PMCONVS 30
```

收到：

```text
OK count=2
CONV 12 dai 疯狂戴夫 2026-11-24T17:00:00.000000 你好
CONV 10 ice 爱吃冰淇淋 2026-11-24T16:00:00.000000 在的
.
```

每个 `CONV` 行：`CONV 对方用户id 用户名 昵称 最后消息时间 最后消息内容`

失败示例：

```text
ERR -5 请先 LOGIN
ERR -2 数据库错误
```

要点：

- 必须已登录，否则 `ERR -5`。
- 只统计私聊（`room_id = 0`）且未撤回的消息，不区分谁是发送方。
- 每个对方只保留**最后一条**，按最后消息从新到旧返回，客户端直接按顺序显示即可。
- 最后消息内容最多 60 个字符，放在行末，可以含空格。
- 时间格式和 `MSG` 一样（`T` 分隔、微秒精度）。

---

### 4.19 RECALL —— 撤回消息

发送：

```text
RECALL 5
```

收到：

```text
OK recalled 5
.
```

本人可以撤回自己的；群主/管理员可以撤回群里的任意消息；普通成员撤回别人的会返回 `ERR -6`。

撤回后，`HIST` 里就看不到这条了（软删除）。

---

### 4.20 QUIT —— 断开

发送：

```text
QUIT
```

收到：

```text
OK bye
.
```

然后服务端关掉这条连接。

---

## 5. 客户端代码怎么写（核心 4 个函数）

不用把所有命令都写一遍代码。写 1 个"发命令"函数 + 1 个"读应答"函数，剩下的都是填字符串。

### 5.1 发送一行

```c
static void send_line(int fd, const char *text)
{
    size_t len = strlen(text);
    send(fd, text, len, 0);
    send(fd, "\n", 1);      /* 千万别忘了换行 */
}
```

### 5.2 读一行（关键）

`recv` 可能一次只给你半个包，所以必须**一个字符一个字符读到 `\n`**：

```c
/* 返回 1 = 读到一行，0 = 对方关闭，-1 = 出错 */
static int read_line(int fd, char *buf, size_t cap)
{
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r == 0) return 0;
        if (r < 0)  return -1;
        if (c == '\r') continue;
        if (c == '\n') break;
        buf[n++] = c;
    }
    buf[n] = '\0';
    return 1;
}
```

### 5.3 读完整一轮应答（读到 `.` 为止）

```c
static void read_reply(int fd)
{
    char line[8192];
    while (read_line(fd, line, sizeof(line)) == 1) {
        if (strcmp(line, ".") == 0) break;   /* 这一轮结束 */
        printf("%s\n", line);                /* 想解析就在这里解析 */
    }
}
```

### 5.4 一条命令 = 发 + 读

```c
static void cmd(int fd, const char *fmt, ...)
{
    char buf[8192];
    size_t len;
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);

    len = strlen(buf);
    buf[len++] = '\n';
    buf[len] = '\0';

    send(fd, buf, len, 0);
    read_reply(fd);
}
```

### 5.5 用起来

```c
int fd = socket(AF_INET, SOCK_STREAM, 0);

struct sockaddr_in addr = {0};
addr.sin_family = AF_INET;
addr.sin_port   = htons(9000);
inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);   /* 换成服务器 IP */

if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    perror("connect");
    return 1;
}

cmd(fd, "PING");                              /* OK pong */
cmd(fd, "LOGIN %s %s", "alice", "NewPass123");/* OK 9 爱丽丝二世 */
cmd(fd, "SAY %d %s", 1, "hello from client"); /* OK 5 */
cmd(fd, "HIST %d %d", 1, 5);                  /* OK count=... + MSG ... */
cmd(fd, "QUIT");
```

> 想发中文，源文件存成 UTF-8，终端也设成 UTF-8 就行。

---

## 6. 把收到的数据解析成变量

上面的 `read_reply` 只是打印。要拿去做别的处理，就在循环里用 `sscanf` 拆字段。

### 6.1 解析 `OK <id>`

```c
char line[8192];
read_line(fd, line, sizeof(line));          /* OK 12 */
if (strncmp(line, "OK ", 3) == 0) {
    unsigned long long id = strtoull(line + 3, NULL, 10);
    printf("拿到 id = %llu\n", id);
}
/* 再把剩下的 "." 读掉 */
read_line(fd, line, sizeof(line));
```

### 6.2 解析 `ROOM` 行

```c
unsigned long long id, owner;
int is_public;
if (sscanf(line, "ROOM %llu %llu %d", &id, &owner, &is_public) == 3) {
    printf("房间 %llu，群主 %llu，公开=%d\n", id, owner, is_public);
}
```

### 6.3 解析 `MSG` 行（正文含空格）

```c
unsigned long long mid, sender;
char when[40], content[8192];

/* 最后一个字段用 %[^\n] 吃掉整行剩余内容，包含空格 */
if (sscanf(line, "MSG %llu %llu %39s %8191[^\n]",
           &mid, &sender, when, content) == 4) {
    printf("[%s] 用户%llu: %s\n", when, sender, content);
}
```

### 6.4 判断成功还是失败

```c
if (strncmp(line, "ERR ", 4) == 0) {
    int code;
    sscanf(line, "ERR %d", &code);      /* 见第 8 节错误码表 */
    printf("出错了，错误码 %d\n", code);
}
```

---

## 7. 现成的客户端直接用

项目里已经有 `src/tcp_client.c`，编译：

```bash
make tcp_client
```

运行（参数：服务器地址、端口）：

```bash
./tcp_client 127.0.0.1 9000
```

然后像聊天一样一条条输入第 4 节的命令即可。它会自动帮你处理"发一行、读到 `.`"的细节。

服务端在另一个终端启动：

```bash
make tcp_server
./tcp_server
```

---

## 8. 从自己的电脑连服务器（完整 5 步）

### 第 1 步：服务器上启动服务端

```bash
cd ~/Linux_Learning/Chatroom_service
./tcp_server
```

看到 `[server] 监听 0.0.0.0:9000` 就对了，这个终端别关。

### 第 2 步：把客户端源码拉到自己电脑

PowerShell：

```powershell
cd $HOME\Desktop
scp ubuntu@193.112.17.145:~/Linux_Learning/Chatroom_service/src/tcp_client.c .
```

### 第 3 步：本地编译

有 WSL 的话：

```powershell
wsl
sudo apt update && sudo apt install -y gcc
cd /mnt/c/Users/你的用户名/Desktop
gcc tcp_client.c -o tcp_client
```

### 第 4 步：建 SSH 隧道（这样不用改安全组）

再开一个窗口：

```bash
ssh -L 9000:127.0.0.1:9000 ubuntu@193.112.17.145
```

保持开着。它把本地的 9000 转发到服务器的 9000。

### 第 5 步：运行客户端

在第 3 步那个窗口里：

```bash
./tcp_client 127.0.0.1 9000
```

依次输入：

```text
PING
LOGIN alice NewPass123
ROOMS
HIST 1 5
QUIT
```

能出数据就成功了。

> 不想用隧道：在安全组放行 **TCP 9000**，然后 `./tcp_client 193.112.17.145 9000`。
> 可以用 `Test-NetConnection 193.112.17.145 -Port 9000` 先测通不通。

---

## 9. 错误码表

服务端返回的 `ERR <code> <描述>` 里的 code 含义：

| code | 含义 | 常见触发 |
|---|---|---|
| -1 | 参数不合法 | 少传参数、房间名超长、密码太短 |
| -2 | 数据库错误 | 服务端连不上 MySQL |
| -3 | 目标不存在 | 房间/用户 id 写错 |
| -4 | 记录重复 | 用户名或房间名已存在 |
| -5 | 用户名或密码错误 / 未登录 | `LOGIN` 失败，或没登录就发业务命令 |
| -6 | 无权限 | 非成员发消息、普通成员撤回别人、群主退群 |
| -7 | 已存在 | 重复加入房间、重复撤回 |

---

## 10. 常见问题

**Q: 客户端一直卡住不动？**
八成是没读到 `.` 就发了下一条，或者服务端根本没回。先单独发 `PING` 看有没有 `OK pong`。

**Q: 连接被拒绝（Connection refused）？**
服务端没启动，或端口写错。服务器上用 `ss -ltn | grep 9000` 确认在监听。

**Q: 连接超时（Connection timed out）？**
安全组没放行 TCP 9000，或 IP 写错。用 SSH 隧道可以绕开。

**Q: 发中文变成乱码？**
源文件、终端、数据库都要是 UTF-8。本项目连接 MySQL 时已统一 `utf8mb4`。

**Q: 多个客户端能同时连吗？会互相阻塞吗？**

能，不会互相阻塞。服务端是「每连接一个线程」，每个连接独享一条数据库连接：

- 最多同时 **100** 个在线连接，超出会收到 `ERR -2 服务器繁忙，请稍后重试`
- 任意连接空闲 **120 秒**没有请求会被服务端断开，客户端需要重连并重新 `LOGIN`
- 一个客户端卡住或断开，不影响其他客户端

**Q: 客户端突然断开，服务端会崩吗？**

不会。服务端忽略了 `SIGPIPE`，客户端断电、拔网线、进程被杀都只会让对应线程正常退出，其他连接不受影响。

**Q: 为什么昵称/房间名不能带空格？**
因为协议按空格切分字段。想支持空格，可以在协议里加一层转义，或改用"4 字节长度 + 负载"的二进制协议。

**Q: 登录后断开再连，还要重新登录吗？**
要。登录状态只保存在当前连接对应的会话里，断线即失效。

---

## 11. 一条完整对话（照抄就能跑）

```text
PING
-> OK pong

REGISTER dave Passw0rd 戴夫
-> OK 12

LOGIN dave Passw0rd
-> OK 12 戴夫

ME
-> OK 12 dave 戴夫 -

ROOMS
-> OK count=1
-> ROOM 1 9 1 学习小组

CREATE 测试房间 public 这是描述
-> OK 2

MYROOMS
-> OK count=1
-> ROOM 2 12 1 测试房间

JOIN 1
-> OK joined 1

SAY 1 hello from dave
-> OK 5

HIST 1 5
-> OK count=3
-> MSG 3 9 2026-11-24T14:38:35.605000 群主来了
-> MSG 4 9 2026-11-24T14:44:39.777000 hello from tcp
-> MSG 5 12 2026-11-24T15:02:26.905000 hello from dave

PM 9 你好爱丽丝
-> OK 6

PMHIST 9 5
-> OK count=1
-> MSG 6 12 2026-11-24T15:02:27.025000 你好爱丽丝

RECALL 5
-> OK recalled 5

QUIT
-> OK bye
```

（每段 `->` 后面其实还有一行 `.`，示例里省略了。）
