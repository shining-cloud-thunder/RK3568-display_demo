# weather_service 函数总结

> 源文件：`screen_ui/src/weather_service.c` / `screen_ui/include/weather_service.h`
>
> 定位：天气数据的**唯一来源**。它负责四件事：
> 1. 管理「天气页城市」和「锁屏城市」两个位置；
> 2. 在后台线程里按周期拉取 Open-Meteo 天气；
> 3. 缓存两份快照，供天气页、主页、锁屏读取；
> 4. 把位置和锁定状态持久化到 `/root/.weather_location`。
>
> 设计目标：**网络只决定「有没有数据」，不决定「显示哪个城市」**。城市名永远来自配置，温度/描述才需要网络。

---

## 1. 三个核心概念

理解这个文件，先分清三样东西。

### 1.1 位置（配置）

用户选了哪个城市、锁了哪个城市。纯本地变量，改了立即生效，不需要网络。

| 变量 | 含义 |
|---|---|
| `s_page_location` | 天气页当前城市（id + 经纬度） |
| `s_lock_location` | 锁屏城市（id + 经纬度） |
| `s_lock_pinned` | 锁屏城市是否被用户显式锁定：1 锁定，0 回落默认从化 |
| `s_loaded` | 配置文件是否已读过（只读一次） |

### 1.2 快照（数据）

只有网络请求成功才会更新。

| 变量 | 含义 |
|---|---|
| `s_page_latest` | 天气页城市的最近一次天气数据 |
| `s_lock_latest` | 锁屏城市的最近一次天气数据 |
| `s_page_has_data` | 天气页是否成功拉取过 |
| `s_lock_has_data` | 锁屏是否成功拉取过（粘性，用于重建回填） |

### 1.3 通知标记

三个标记语义不同，不能混用：

| 标记 | 类型 | 回答的问题 | 谁消费 |
|---|---|---|---|
| `s_page_version` | 递增计数器 | 天气页数据是不是变了？ | 天气页、主页胶囊 |
| `s_lock_has_new` | 一次性 | 有没有还没消费的锁屏新数据？ | `weather_service_poll()` |
| `s_lock_has_data` | 粘性 | 以前有没有成功拉过？ | `weather_service_lock_get()` |

---

## 2. 线程模型

程序里有两个线程会碰这些变量：

```
LVGL 主线程                       后台刷新线程
-----------                       ------------
读快照（刷新 UI）                 拉网络（curl/wget）
改位置（选城市/拨开关）   ---->   写快照
```

- **共享变量**：全部由 `s_lock` 这把互斥锁保护。
- **网络请求**：必须在锁外执行，否则会卡住 UI 线程。
- **唤醒机制**：`s_wake_lock` + `s_wake_cond` + `s_wake`。
  - `weather_service_request_refresh()` 置 `s_wake = 1` 再 `signal`；
  - 即使线程当时没在等待（signal 会丢），下一轮循环看到 `s_wake` 是 1 就跳过等待，所以不会漏刷新。

---

## 3. 函数总览

| 分组 | 函数 | 一句话 |
|---|---|---|
| 工具 | `wmo_to_desc` | 天气代码转中文 |
| 工具 | `weather_service_city_display` | 城市 id / 旧英文名转中文名 |
| 工具 | `run_capture` | 执行 shell 命令并读回输出 |
| 工具 | `http_get` | curl 优先、wget 兜底的 HTTP 抓取 |
| 工具 | `json_number` | 从 JSON 里取某个字段的数字 |
| 快照 | `store_page` | 写天气页快照并递增版本号 |
| 快照 | `store_lock` | 写锁屏快照并置新数据标记 |
| 刷新 | `fetch_at` | 拉指定位置的天气（不碰共享状态） |
| 刷新 | `weather_service_request_refresh` | 立即唤醒后台线程 |
| 刷新 | `refresh_once` | 执行一次完整刷新 |
| 刷新 | `refresh_thread` | 后台线程主循环 |
| 刷新 | `weather_service_start_periodic` | 启动后台线程 |
| 刷新 | `weather_service_fetch` | 启动时同步拉一次锁屏天气 |
| 读取 | `weather_service_poll` | 取新锁屏数据（一次性） |
| 读取 | `weather_service_lock_get` | 读锁屏最近快照（不消费） |
| 读取 | `weather_service_page_get` | 读天气页最近快照（不消费） |
| 读取 | `weather_service_page_version` | 读天气页版本号 |
| 读取 | `weather_service_page_get_location` | 读天气页城市 |
| 读取 | `weather_service_get_lock_pinned` | 读锁屏是否锁定 |
| 读取 | `weather_service_lock_get_location` | 读锁屏城市 |
| 配置 | `save_config` | 把配置写回文件 |
| 配置 | `weather_service_select_city` | 切换天气页城市 |
| 配置 | `weather_service_set_lock_pinned` | 锁定 / 取消锁屏城市 |
| 配置 | `weather_service_load_location` | 启动时读配置并迁移旧格式 |

---

## 4. 详细说明

### 4.1 工具层

#### `static const char *wmo_to_desc(int code)`

把 Open-Meteo 的 WMO 天气代码转成中文描述。

- `0` → 晴，`1` → 晴间多云，`2` → 多云，`3` → 阴，`45/48` → 雾，`51~57` → 毛毛雨，`61/63/65` → 小/中/大雨，`71~77` → 雪，`80~82` → 阵雨，`85/86` → 阵雪，`95+` → 雷雨，其余 → 未知。
- 返回的是**静态字符串**，调用方不要释放。
- 锁屏、主页胶囊、天气页共用这份映射。

#### `const char *weather_service_city_display(const char *name)`

城市 id → 中文显示名。

- 先查 `weather_city_by_id()`；
- 查不到再查 `weather_city_find_legacy()`（兼容旧版英文名和中文名）；
- 都查不到就原样返回传入的字符串。
- `name == NULL` 返回空串。返回值永远非 NULL。

#### `static int run_capture(const char *cmd, char *out, size_t out_size)`

执行 shell 命令并读回 stdout。

- 最多写 `out_size - 1` 字节，末尾补 `'\0'`。
- 只有「命令退出码为 0 且输出非空」才返回 1。
- 用途：底层调用 curl / wget 取 JSON。

#### `static int http_get(const char *url_https, const char *url_http, char *out, size_t out_size)`

抓取一段文本。

- 先试 `curl` 走 HTTPS；
- 失败再退回 `wget` 走明文 HTTP，兼容 busybox 的 wget 没编 TLS 的情况。
- 命令里把 stderr 重定向到 `/dev/null`，避免刷屏。

#### `static int json_number(const char *json, const char *key, double *value)`

从 JSON 文本里找 `"key":` 后面的第一个可解析数字。

- 为什么要循环往后找：`current_units` 里也可能出现同名 key，但值是字符串（如 `"°C"`），`strtod` 解析不出来，需要继续往后找真正的数值字段。
- 找到返回 1 并写 `*value`，找不到返回 0。

### 4.2 快照写入

#### `static void store_page(const weather_info_t *info)`

- 在锁内写 `s_page_latest`；
- 置 `s_page_has_data = 1`；
- `s_page_version++`，作为 UI 重绘信号。

#### `static void store_lock(const weather_info_t *info)`

- 在锁内写 `s_lock_latest`；
- 置 `s_lock_has_new = 1`（等待 `poll` 消费）；
- 置 `s_lock_has_data = 1`（粘性，供锁屏重建回填）。

### 4.3 后台刷新链路

#### `static int fetch_at(const weather_location_t *location, weather_info_t *info)`

拉取指定位置的天气，**只填 `info`，不碰共享快照**。

- 拼接 HTTPS / HTTP 两个 URL；
- 解析温度、天气代码，以及体感温度、湿度、风速、降水、昼夜；
- 温度做四舍五入；
- `info->city` 写入 `location->name`（也就是城市 id）；
- `info->description` 指向 `wmo_to_desc()` 返回的静态字符串。

注意：

- 内部用 `static` 缓冲保存 URL / JSON，**不可重入**；
- 目前只有刷新线程、以及启动时还没开线程的主线程会调用，二者不并发。

#### `void weather_service_request_refresh(void)`

立即唤醒后台线程，不等下一个周期。

- 置 `s_wake = 1` 后 `pthread_cond_signal`；
- `s_wake` 标志兜底，保证 signal 丢失时也不会漏刷新；
- 调用方：`select_city`、`set_lock_pinned`。

#### `static void refresh_once(void)`

一次完整刷新：

1. 在锁内拷贝 `s_page_location`、`s_lock_location`（避免抓取途中被改）；
2. 天气页位置必拉，成功就 `store_page`；
3. 如果锁屏位置和页面位置相同 → 直接复用结果 `store_lock`，省一次请求；
4. 不同 → 再单独拉一次锁屏位置并 `store_lock`。

网络请求全部在锁外。

#### `static void *refresh_thread(void *arg)`

后台线程主循环：

- 每 `interval` 秒、或被 `request_refresh` 唤醒时执行一次 `refresh_once`；
- 用 `CLOCK_REALTIME` + 条件变量做定时等待。

#### `void weather_service_start_periodic(unsigned interval_sec)`

- 只启动一次（`s_started` 去重，`interval_sec == 0` 忽略）；
- `pthread_detach`，不阻塞主线程。

#### `int weather_service_fetch(weather_info_t *info)`

启动时同步拉一次「锁屏位置」的天气。

- 从 `s_lock_location` 读位置；
- 成功则 `store_lock` 并返回 1；
- 失败不改任何状态，返回 0。

### 4.4 UI 读取接口

#### `int weather_service_poll(weather_info_t *info)`

取「新到的锁屏数据」，**一次性**。

- 有未消费的新快照 → 拷贝出来、清 `s_lock_has_new`、返回 1；
- 否则返回 0。
- 调用方：main 的 500ms 定时器。

#### `int weather_service_lock_get(weather_info_t *info)`

读锁屏最近快照，**不消费**新标记。

- 返回 `s_lock_has_data`；
- 有数据时填 `*info`；
- 用途：锁屏重建时先回填，避免显示占位符。

#### `int weather_service_page_get(weather_info_t *info)`

读天气页最近快照，不消费。天气页指标卡、主页天气胶囊使用。

#### `unsigned weather_service_page_version(void)`

返回天气页版本号。UI 和自己的上次值比较，变了才重绘。

#### `void weather_service_page_get_location(weather_location_t *location)`

读天气页城市（id + 经纬度），纯配置。

#### `int weather_service_get_lock_pinned(void)`

读锁屏是否被显式锁定：1 锁定，0 未锁定。

#### `void weather_service_lock_get_location(weather_location_t *location)`

读锁屏城市（id + 经纬度），纯配置、不依赖网络。

- 锁屏卡片的城市名、天气页「锁屏·城市」标签都用它。

### 4.5 配置写入与持久化

#### `static void save_config(void)`

把配置写回 `/root/.weather_location`，格式为 6 行 7 个字段：

```text
<天气页城市 id>
<纬度> <经度>
<是否锁定 0/1>
<锁屏城市 id>
<纬度> <经度>
```

- 打开失败静默返回：功能不受影响，只是重启后回默认值。

#### `void weather_service_select_city(const char *name, double latitude, double longitude)`

切换**天气页**城市。

- 只改 `s_page_location`；
- **不动锁屏城市**（锁屏只有用户拨开关才会变）；
- 落盘 + 唤醒后台线程。

#### `void weather_service_set_lock_pinned(int pinned)`

锁定 / 取消锁屏城市。

- `pinned = 1`：锁屏城市 = 当前天气页城市；
- `pinned = 0`：锁屏城市 = 默认从化；
- 纯本地操作，立即生效；落盘 + 唤醒后台线程。

#### `void weather_service_load_location(void)`

启动时读配置，只读一次（`s_loaded` 去重）。

- 用一次 `fscanf` 读 7 个字段，按返回个数判断新旧格式；
- 老格式只有 3~4 个字段：第 4 个当作「是否锁定」，没有锁屏城市时按「锁定 = 当前页城市，否则从化」派生；
- 旧版保存的英文城市名（如 `Guangzhou`）通过别名表迁移成行政区划 id；
- 锁屏城市字段无效时同样回落到派生规则。

---

## 5. 关键数据流

### 5.1 启动

```text
main()
  weather_service_load_location()      读配置 → 位置/锁定状态就位
  lock_screen_show()                   锁屏用 lock_get_location() 立即显示城市名
  weather_service_fetch()              同步拉锁屏天气 → store_lock()
  weather_service_start_periodic(60)   启动后台线程
  lv_timer_create(weather_refresh_cb)  500ms 定时器
```

### 5.2 用户在天气页选城市

```text
city_clicked_cb()
  weather_service_select_city(id, lat, lon)
    改 s_page_location
    save_config()
    request_refresh()  ──唤醒──>  refresh_once()
                                  拉天气页城市 → store_page()
                                  锁屏位置若不同 → 再拉锁屏 → store_lock()
  update_lock_city_ui()  刷新「锁屏·城市」和开关状态
```

### 5.3 用户拨锁屏开关

```text
lock_pin_cb()
  weather_service_set_lock_pinned(1/0)
    1 → s_lock_location = s_page_location
    0 → s_lock_location = k_default_location（从化）
    save_config()
    request_refresh()
  update_lock_city_ui()
```

### 5.4 后台刷新

```text
refresh_thread()
  wait(60s) 或 被唤醒
  refresh_once()
    fetch_at(page) 成功 → store_page()（版本号 +1）
    锁屏与页面位置相同 → 复用 → store_lock()
    不同 → fetch_at(lock) 成功 → store_lock()
```

### 5.5 UI 感知新数据

```text
天气页 / 主页：比较 page_version，变了才 page_get() + 重绘
锁屏：main 500ms → lock_screen_weather_sync_location() 先同步城市名
                 → weather_service_poll() 有新数据才更新温度/描述
```

---

## 6. 调用关系图

```text
                     ┌──────────────────────────────┐
                     │      weather_service.c       │
                     └──────────────────────────────┘
                                  │
        ┌─────────────────────────┼─────────────────────────┐
        │                         │                         │
   配置写入                  后台刷新                    读取接口
        │                         │                         │
 select_city              refresh_once              page_get / version
 set_lock_pinned          ├─ fetch_at ──┬─ http_get   page_get_location
 load_location            │             ├─ json_number lock_get
 save_config              │             └─ wmo_to_desc  lock_get_location
                          ├─ store_page               poll
                          └─ store_lock               get_lock_pinned

 唤醒：request_refresh ──> s_wake_cond ──> refresh_thread
```

---

## 7. 学习要点与易错点

1. **位置 ≠ 数据**
   城市名走位置（永不依赖网络），温度/描述走快照（需要网络）。断网时城市名应该照常切换，数值显示 `--`。

2. **三个标记不要混用**
   - `page_version`：数据变了；
   - `lock_has_new`：有未消费的新数据（一次性）；
   - `lock_has_data`：曾经成功过（粘性）。

3. **`poll()` 是一次性消费**
   取走数据后标记清零。如果此刻锁屏控件不存在，这次不会补画，但 `s_lock_latest` 仍保留，下次重建锁屏用 `lock_get()` 回填，不会永久丢失。

4. **锁内不碰网络**
   `refresh_once` 先在锁内拷贝位置，再在锁外请求，最后在 `store_*` 里加锁写回。

5. **`fetch_at` 不可重入**
   内部是 `static` 缓冲。不要从多个线程同时调用。

6. **筛选位置变更**
   `select_city` 只改天气页城市；锁屏城市只有 `set_lock_pinned` 会改。这是「浏览别的城市不影响锁屏」的实现基础。

7. **持久化失败是静默的**
   `save_config` 打不开文件直接返回。表现是：本次会话正常，重启后回到默认。排查时先 `cat /root/.weather_location`。

8. **旧格式兼容**
   老文件 3~4 个字段、英文城市名，`load_location` 会迁移。新增字段时要注意保持向后兼容。

---

## 8. 相关文件

| 文件 | 作用 |
|---|---|
| `screen_ui/include/weather_service.h` | 对外接口、数据结构声明 |
| `screen_ui/src/weather_service.c` | 本文件 |
| `screen_ui/src/weather_cities.c` | 省市静态数据、id/旧名查询 |
| `screen_ui/src/weather_page_event.c` | 天气页事件：选城市、拨开关、标签与开关状态 |
| `screen_ui/src/lock_screen_event.c` | 锁屏天气卡片：城市名同步、数据匹配校验 |
| `main.c` | 启动顺序、500ms 天气刷新定时器 |
