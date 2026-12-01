# 多功能桌面终端 · RK3568 + LVGL

一个直接跑在 Linux framebuffer 上的嵌入式多功能桌面系统：**C 语言 + LVGL 8.2**，
面向 RK3568 开发板的 1024×600 电容触摸屏，不依赖 Qt、浏览器内核或桌面环境，
交叉编译后单个可执行文件即可全屏启动。

内置天气、文件、相册、音乐、视频、五子棋、聊天七个应用，其中**五子棋联机对战**与
**即时聊天**接入公网 TCP 服务器，聊天还带一个可对话的 AI 角色「大肥鱼-ai」。

---

## 界面预览

> 以下截图来自与开发板完全相同的一套 UI 代码（1024×600，桌面模拟器渲染）。

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/01_lock.png" width="420"><br><sub>锁屏 · 时间 / 天气 / 划动解锁</sub></td>
    <td align="center"><img src="docs/screenshots/02_home.png" width="420"><br><sub>主页 · 天气主卡 + 应用网格</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/03_home_page2.png" width="420"><br><sub>主页第二页 · 分页圆点</sub></td>
    <td align="center"><img src="docs/screenshots/04_weather.png" width="420"><br><sub>天气 · 城市选择 + 实时指标</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/06_photos.png" width="420"><br><sub>相册 · 缩略图网格 / 翻页</sub></td>
    <td align="center"><img src="docs/screenshots/07_music.png" width="420"><br><sub>音乐 · 播放器 + 播放列表 / 歌词</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/08_game_setup.png" width="420"><br><sub>五子棋 · 双人 / 人机 / 联机</sub></td>
    <td align="center"><img src="docs/screenshots/08_game_board.png" width="420"><br><sub>五子棋 · 人机对局</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/09_chat.png" width="420"><br><sub>聊天 · 登录 / 内置 AI 入口</sub></td>
    <td align="center"><img src="docs/screenshots/05_files.png" width="420"><br><sub>文件 · 浏览板子目录</sub></td>
  </tr>
</table>

---

## 功能一览

| 模块 | 功能 | 实现要点 |
|---|---|---|
| 锁屏 | 时间 / 日期 / 实时天气 / 划动解锁 | 拖动进度控制提示文字淡出，松手判定解锁或回弹 |
| 主页 | 天气主卡 + 应用网格 + 分页 + 角标 | 左侧 444×384 天气主卡，右侧 2×2 应用；第二页 4×2；页码点可点击跳页 |
| 天气 | 实时天气 + 体感 / 湿度 / 风速 / 降水 | Open-Meteo 免费接口，WMO 天气码映射中文；省市二级列表 + 字母索引 |
| 文件 | 浏览板子真实目录 | 只读浏览，逐级进入 / 返回，显示文件大小 |
| 相册 | 缩略图网格 / 大图查看 / 删除 | 扫描 `user_imgs`，每页 8 张；查看器支持左右切换，删除带二次确认 |
| 音乐 | 播放 / 进度 / 音量 / 循环 / 随机 / 歌词 | 常驻 `mplayer -slave` 进程，切歌只发命令；`.lrc` 歌词随进度滚动高亮 |
| 视频 | 卡片预览 / 全屏硬解播放 / 进度条 | GStreamer + `mppvideodec` 硬解；后台线程补时长、分辨率与缩略图 |
| 游戏 | 五子棋：本地双人 / 人机 / 联机 | 人机三档难度，困难档会模拟对手回击再打分；联机用 4 位房间码 |
| 聊天 | 注册登录 / 群聊 / 私聊 / AI | 房间列表、公开房间、建群、邀请成员、联系人目录；集成中文拼音输入法 |

所有应用统一使用「**同色遮罩从图标扩展 + 内容淡入**」的打开 / 关闭转场。

---

## 系统架构

```
┌─────────────────────────────────────────────────────────┐
│ 应用 / 页面层   screen_ui/src/*_page.c + *_page_event.c │  LVGL 控件与交互
├─────────────────────────────────────────────────────────┤
│ 服务层          screen_ui/src/*_service.c                │  线程 + 互斥锁 + 版本号快照
├─────────────────────────────────────────────────────────┤
│ 图形库          LVGL 8.2 + lv_drivers                    │  控件、动画、字体、图片解码
├─────────────────────────────────────────────────────────┤
│ 系统层          /dev/fb0 · evdev · ALSA · socket         │  显示、触摸、音频、网络
└─────────────────────────────────────────────────────────┘
```

### 核心设计：UI 只读快照

网络请求、进程管理、目录扫描全部放在服务层的后台线程里执行，UI 线程只做一件小事：
**比对版本号，变了才刷新控件**。

- 天气：60 秒后台刷新，首帧不等网络
- 聊天 / 游戏：工作线程维护 TCP 连接，UI 每秒轮询快照
- 音乐 / 视频：扫描、探测时长、生成缩略图都在后台，先出卡片再补信息

因此断网、服务器超时、大目录扫描都不会让界面卡住。

### 资源加载

- **字体**：思源黑体 14 / 16 / 24px 以 C 数组形式编译进固件，不依赖系统字体
- **图片**：PNG 在运行时从 `weather_icons/`、`user_imgs/` 读取并通过 LVGL 解码
- **配置**：天气城市与锁屏锁定状态持久化到 `/root/.weather_location`

---

## 目录结构

```
.
├── main.c                  # 入口：LVGL / fbdev / evdev 初始化，后台天气刷新
├── Makefile                # 板端交叉编译（aarch64-linux-gcc）
├── lv_conf.h               # LVGL 配置（1024×600、32 位色、64MB 内存池）
├── lv_drv_conf.h           # 显示与输入驱动配置（fbdev / evdev）
├── screen_ui/
│   ├── include/            # 各模块头文件
│   ├── src/                # 页面层 *_page.c、事件层 *_page_event.c、服务层 *_service.c
│   ├── font/               # 中文点阵字体（C 数组）
│   ├── imgs/               # 界面图片资源
│   └── ai/ai_chat.py       # 内置 AI 请求脚本（DeepSeek）
├── lv_chinese_ime/         # 中文拼音输入法插件（含词库、cJSON）
├── lvgl/ · lv_drivers/     # LVGL 8.2 与 Linux 驱动
├── weather_icons/          # 天气图标
├── user_imgs/              # 相册图片（png / jpg / jpeg / bmp）
├── user_mp3/              # 音乐（mp3 / aac，可配同名 .lrc）
├── user_mp4/               # 视频（mp4），缩略图缓存生成在 .thumb/
└── docs/                   # 协议、模块说明、演示讲解稿
```

---

## 快速开始

### 1. 编译（交叉编译到开发板）

需要 `aarch64-linux-gcc` 工具链，已在 `PATH` 中即可：

```bash
make -j$(nproc)
# 产物：./demo
```

LVGL 与 lv_drivers 已随仓库提供，无需额外初始化子模块。屏幕分辨率、颜色深度、
内存池大小在 `lv_conf.h` 与 `main.c` 中配置。

### 2. 部署到开发板

程序使用**相对路径**查找资源，所以必须连同资源目录一起放到同一工作目录：

```bash
scp demo root@<board-ip>:/root/
scp -r user_imgs user_mp3 user_mp4 weather_icons screen_ui/ai root@<board-ip>:/root/

ssh root@<board-ip>
cd /root && ./demo
```

### 3. 板端依赖

| 功能 | 依赖 |
|---|---|
| 天气 | `curl`（优先）或 `wget` |
| 音乐 | `mplayer`、`amixer`（alsa-utils） |
| 视频 | `gst-launch-1.0`、Rockchip MPP 插件（`mppvideodec`）、`pngenc`（生成缩略图） |
| 聊天 / 联机游戏 | 可访问公网的网络 |
| 内置 AI | `python3` + 可访问 DeepSeek API 的网络 |

> 这块板没有扬声器，音频默认走耳机（RK809 的 `HP` 通路）。

---

## 配置说明

| 配置 | 位置 | 说明 |
|---|---|---|
| 屏幕分辨率 | `main.c` | 默认 1024×600 |
| 天气刷新周期 | `main.c` `WEATHER_REFRESH_SEC` | 默认 60 秒 |
| 默认城市 | `weather_service.c` | 首次启动回落城市，之后以 `/root/.weather_location` 为准 |
| 音频后端 / 输出通路 | `music_service.h` | `MUSIC_AO`、`MUSIC_PULSE_SINK`、`MUSIC_PLAYBACK_PATH` |
| 视频渲染路径 | `video_service.h` | `VIDEO_PREFER_KMSSINK`、`VIDEO_FULLSCREEN_STRETCH`、`VIDEO_OSD_HEIGHT` |
| 聊天服务器 | `chat_service.c` | `CHAT_SERVER_IP` / `CHAT_SERVER_PORT` |
| 游戏服务器 | `game_service.c` | `GAME_SERVER_IP` / `GAME_SERVER_PORT` |
| AI 接口 | `screen_ui/ai/ai_chat.py` | 模型、System Prompt、API Key |

---

## 技术细节

### 视频播放与 UI 共存

`kmssink` 性能最好，但会接管 DRM，退出后 fbdev 映射可能损坏。因此默认优先
`fbdevsink` 直接写 `/dev/fb0`，不碰 DRM master；播放期间挂起 LVGL 的 flush，
并在屏幕底部保留 64px 由 LVGL 绘制播放进度条（OSD），做到播放中界面仍可刷新。

### 音频"在播放但没声音"

板子 PulseAudio 默认 sink 指向 HDMI，`mplayer` 走 ALSA default 会进 PulseAudio。
解决方案是在启动子进程前把 `PULSE_SINK` 指向 RK809 的 sink，并用 `amixer`
把 codec 的 Playback Path 设为 `HP`。

### 天气的位置与数据分离

城市名永远来自本地配置，网络只决定"有没有温度"：没网时仍显示城市与占位符，
后台每分钟重试，恢复网络后自动回填。

### AI 角色「大肥鱼-ai」

C 侧把对话历史写入临时 JSON，调用本地 `ai_chat.py` 补上 System Prompt 后请求
DeepSeek，回复以纯文本回传。它固定置顶在私聊列表，不需要登录聊天服务器。

---

## 服务端接口（聊天 + 联机五子棋）

聊天与联机五子棋共用一台服务器、一个端口、一套行协议，靠**首条命令**区分业务域。
服务端源码不在本仓库，下面是与客户端对接所需的接口口径，完整细节见
[远程服务协议](docs/remote_service_protocal.md)。

### 连接与报文

| 项目 | 约定 |
|---|---|
| 地址 | `193.112.17.145:9000`（纯 TCP，无 TLS） |
| 编码 | UTF-8，兼容 `\r\n` |
| 请求 | 一条命令一行，以 `\n` 结尾；命令名全大写，字段用空格分隔 |
| 应答 | 可以多行，以单独一行 `.` 结束；首行为 `OK ...` 或 `ERR <code> <描述>` |
| 长度 | 单行 ≤ 4096 字节 |
| 连接 | 每连接一个线程，最多 100 条；120 秒无命令自动断开 |
| 业务域 | 首条命令属于 `GCREATE/GJOIN/GMOVE/GPOLL/GLEAVE/GPING` → 游戏域，否则 → 聊天域；绑定后不可切换（跨域返回 `ERR -40`） |
| 并发 | 同时使用聊天和联机需要**两条 TCP 连接**，会话互不共享 |

### 聊天业务

登录状态只对当前连接有效；账号、房间、消息由服务端 MySQL 持久化。

| 命令 | 需要登录 | 作用 |
|---|---|---|
| `PING` | 否 | 心跳（聊天域专用） |
| `REGISTER <用户名> <密码> <昵称>` | 否 | 注册 |
| `LOGIN <用户名> <密码>` | 否 | 登录，返回 id 与昵称 |
| `LOGOUT` | 是 | 退出登录（连接保留） |
| `ME` | 是 | 查看自己的资料 |
| `ROOMS` / `MYROOMS` | 是 | 公开房间 / 我加入的房间 |
| `CREATE <房间名> <public\|private> [描述]` | 是 | 创建房间，创建者成为群主 |
| `JOIN <房间id>` / `LEAVE <房间id>` | 是 | 加入 / 退出房间 |
| `INVITE <房间id> <用户名>` | 是 | 邀请成员（群主 / 管理员） |
| `USERS [房间id]` / `MEMBERS <房间id>` | 是 | 全量账户 / 房间成员 |
| `SAY <房间id> <内容>` | 是 | 发群消息 |
| `HIST <房间id> [条数]` | 是 | 群聊历史（默认 10 条） |
| `PM <用户id> <内容>` | 是 | 发私聊 |
| `PMHIST <用户id> [条数]` | 是 | 私聊历史 |
| `PMCONVS [条数]` | 是 | 私聊会话列表（默认 20 条） |
| `RECALL <消息id>` | 是 | 撤回消息（软删除） |
| `QUIT` | 否 | 断开连接 |

应答示例：

```text
LOGIN alice NewPass123
-> OK 9 爱丽丝二世

ROOMS
-> OK count=1
   ROOM 1 9 1 学习小组
   .

HIST 1 5
-> OK count=2
   MSG 3 9 2026-11-24T14:38:35.605000 群主来了
   MSG 5 12 2026-11-24T14:39:02.114000 你好
   .
```

### 联机五子棋

```text
WAITING ──第二人 GJOIN──▶ PLAYING ──五连 / 认输 / 超时──▶ OVER
```

| 命令 | 说明 |
|---|---|
| `GCREATE <昵称>` | 建房，返回 `OK <4位房间码> <座位> <token>`，房主为座位 1（黑，先手） |
| `GJOIN <房间码> <昵称> [token]` | 进房，座位 2；带 token 用于掉线后恢复原座位 |
| `GMOVE <手数> <x> <y>` | 落子，坐标 0–14，手数必须等于当前手数 + 1 |
| `GPOLL <已收到的最后一手>` | 拉状态，传 `0` 表示全量同步 |
| `GLEAVE` | 离开；对局中离开视为认输 |
| `GPING` | 心跳，建议 30 秒一次 |

`GPOLL` 应答（首行是裸 `OK`，没有 `count=N`，后续按行首关键字解析）：

```text
GPOLL 1
-> OK
   ROOM 4821 playing
   SEAT 1
   TURN 1
   MOVE 2 8 8 2
   .
```

规则与限制：每房 2 人、房间表最多 32 间；服务端权威判定五连与平局；
某座位 60 秒没有任何命令时，对手下一次 `GPOLL` / `GMOVE` 触发超时判负；
房间数据只存内存，服务重启后清空。

### 客户端轮询策略

| 场景 | 周期 |
|---|---|
| 群聊历史 / 私聊历史 | 2 秒 |
| 房间列表 / 私聊会话列表 | 30 秒 |
| 对局状态 `GPOLL` | 1 秒 |
| 断线重连 | 2 秒后重试，并自动重新登录 |

### 错误码

| code | 含义 | 适用 |
|---|---|---|
| -1 | 参数不合法 | 聊天 / 游戏 |
| -2 | 数据库错误 | 聊天 |
| -3 | 目标不存在 | 聊天 |
| -4 | 记录重复 | 聊天 |
| -5 | 用户名或密码错误 / 未登录 | 聊天 |
| -6 | 无权限 | 聊天 |
| -7 | 已存在 | 聊天 |
| -21 | 房间不存在 | 游戏 |
| -22 | 房间已满 | 游戏 |
| -23 | 状态不允许（未进房 / 未开局 / 已结束 / 房间表满） | 游戏 |
| -24 | 重连 token 无效 | 游戏 |
| -31 | 还没轮到你 | 游戏 |
| -32 | 手数不匹配 | 游戏 |
| -33 | 该位置已有棋子 | 游戏 |
| -34 | 坐标越界 | 游戏 |
| -40 | 协议不匹配（跨业务域命令） | 聊天 / 游戏 |

---

## 文档

- [远程服务协议（聊天 + 游戏）](docs/remote_service_protocal.md)
- [聊天客户端手册](docs/TCP_REMOTE_CLIENT.md)
- [聊天室服务端说明](docs/remote_chatroom_service_mannual/README.md)
- [天气服务模块说明](docs/funcs_understand/weather_service.md)
- [开发板演示讲解稿](docs/开发板演示讲解稿.md)

---

## 已知限制

- 仅适配 1024×600 分辨率与 RK3568 的 fbdev / evdev，其他板子需调整 `lv_drv_conf.h`
- 视频全屏播放期间 LVGL 只刷新底部 OSD 区域
- 联机游戏房间数据保存在服务端内存中，服务重启后清空
- 内置 AI 依赖外部 API，无网络时不可用

---

## 许可证

本项目基于 MIT 协议的 LVGL 工程模板开发，详见 [LICENSE](LICENSE)。
LVGL、lv_drivers 及第三方组件的授权请参考各自目录下的许可证文件。
