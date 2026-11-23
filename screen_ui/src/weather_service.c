/**
 * @file weather_service.c
 * @brief 天气数据服务：天气页位置 + 锁屏位置（默认从化）
 *
 * 维护两份位置和两份快照：
 *   - 天气页位置：左侧城市列表选择，页面使用
 *   - 锁屏位置：锁屏天气卡片使用；由用户在天气页显式“锁定”，
 *     未锁定时回落到默认从化
 *
 * 位置切换只改配置并落盘，不依赖网络；网络只决定快照能否更新。
 */

#include "../include/weather_service.h"
#include "../include/weather_cities.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* 天气参数；位置（latitude/longitude）在运行时拼接 */
#define WEATHER_PARAMS \
    "&current=temperature_2m,weather_code,apparent_temperature,relative_humidity_2m," \
    "wind_speed_10m,precipitation,is_day&timezone=auto"

#define WEATHER_URL_HTTPS_FMT \
    "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f" WEATHER_PARAMS

/*
 * 板子上的 busybox wget 通常没编 TLS，不认 https，
 * 所以 wget 走明文 HTTP（Open-Meteo 支持，返回同样的 JSON）。
 */
#define WEATHER_URL_HTTP_FMT \
    "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f" WEATHER_PARAMS

/* 位置与开关持久化文件；写入失败不影响运行，只是重启后回到默认 */
#define LOCATION_FILE "/root/.weather_location"

static const weather_location_t k_default_location = {"440117", 23.548, 113.586};

/**
 * WMO 天气代码 -> 中文描述。
 * @param code Open-Meteo 返回的 weather_code
 * @return 常量字符串（晴 / 多云 / 小雨…），未知返回 "未知"
 *
 * 注意：返回的是静态字符串，调用方不要释放；
 *       锁屏、主页胶囊、天气页共用这一份映射。
 */
static const char *wmo_to_desc(int code)
{
    if(code == 0) {
        return "晴";
    }
    if(code == 1) {
        return "晴间多云";
    }
    if(code == 2) {
        return "多云";
    }
    if(code == 3) {
        return "阴";
    }
    if(code == 45 || code == 48) {
        return "雾";
    }
    if(code >= 51 && code <= 57) {
        return "毛毛雨";
    }
    if(code == 61) {
        return "小雨";
    }
    if(code == 63) {
        return "中雨";
    }
    if(code == 65) {
        return "大雨";
    }
    if(code == 66 || code == 67) {
        return "冻雨";
    }
    if(code >= 71 && code <= 77) {
        return "雪";
    }
    if(code >= 80 && code <= 82) {
        return "阵雨";
    }
    if(code == 85 || code == 86) {
        return "阵雪";
    }
    if(code >= 95) {
        return "雷雨";
    }

    return "未知";
}

/**
 * 城市 id（或旧版英文名）-> 中文显示名。
 * 先查 weather_cities 城市表，再查旧版别名表；都查不到就原样返回。
 * @param name 城市 id，如 "440100"；也兼容 "Guangzhou" / "广州"
 * @return 永远非 NULL（name 为 NULL 时返回空串）
 */
const char *weather_service_city_display(const char *name)
{
    if(name == NULL) {
        return "";
    }

    const weather_city_t *city = weather_city_by_id(name);
    if(city == NULL) {
        city = weather_city_find_legacy(name);
    }

    return city != NULL ? city->name : name;
}

/**
 * 执行一条 shell 命令并读回 stdout。
 * @param cmd     要执行的命令（调用方负责把 stderr 重定向掉）
 * @param out     输出缓冲
 * @param out_size 缓冲大小（最多写 out_size - 1 字节，末尾补 '\0'）
 * @return 命令退出码为 0 且输出非空返回 1，否则 0
 *
 * 用途：底层的 curl / wget 抓取，读回 JSON 文本。
 */
static int run_capture(const char *cmd, char *out, size_t out_size)
{
    FILE *fp = popen(cmd, "r");
    if(fp == NULL) {
        return 0;
    }

    size_t len = fread(out, 1, out_size - 1, fp);
    out[len] = '\0';

    return pclose(fp) == 0 && len > 0;
}

/**
 * 用 HTTP(S) 取一段文本。
 * 先试 curl 走 HTTPS，失败再退回 wget 走明文 HTTP，
 * 用来兼容 busybox 的 wget 没编 TLS 的板子。
 * @param url_https 同一接口的 https 地址
 * @param url_http  同一接口的 http 地址
 * @param out       输出缓冲
 * @param out_size  缓冲大小
 * @return 成功 1，失败 0
 */
static int http_get(const char *url_https, const char *url_http, char *out, size_t out_size)
{
    char cmd[640];

    /* 有 curl 就优先走 HTTPS；命令不存在时 stderr 重定向掉，避免刷屏 */
    // snprintf：格式化输出到缓冲区，返回写入的字节数
    snprintf(cmd, sizeof(cmd), "curl -s --max-time 4 '%s' 2>/dev/null", url_https);
    if(run_capture(cmd, out, out_size)) {
        return 1;
    }

    /* 没有 curl 时退回 wget，用明文 HTTP 绕开 busybox 不支持 TLS 的问题 */
    snprintf(cmd, sizeof(cmd), "wget -q -O - -T 4 '%s' 2>/dev/null", url_http);
    return run_capture(cmd, out, out_size);
}

/**
 * 在 JSON 文本里找 "key": 后面的第一个能解析的数字。
 * @param json  JSON 文本
 * @param key   字段名，如 "temperature_2m"
 * @param value 找到后写到这里
 * @return 找到 1，没找到 0
 *
 * 为什么要循环往后找：同一个 key 可能先以字符串形式出现在 current_units 里
 * （如 "°C"），strtod 解析不出来，要继续往后找真正的数值字段。
 */
static int json_number(const char *json, const char *key, double *value)
{
    char pattern[40];
    snprintf(pattern, sizeof(pattern), "\"%s\":", key);

    const char *p = json;
    while((p = strstr(p, pattern)) != NULL) {
        p += strlen(pattern);
        char *end = NULL;
        double v = strtod(p, &end);
        if(end != p) {
            *value = v;
            return 1;
        }
    }

    return 0;
}

/* 后台线程与 LVGL 线程共享的数据 */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static weather_location_t s_page_location = {"440117", 23.548, 113.586};
static weather_location_t s_lock_location = {"440117", 23.548, 113.586};
static int s_lock_pinned = 0;
static int s_loaded = 0;

static weather_info_t s_page_latest;
static int s_page_has_data = 0;
static unsigned s_page_version = 0;

static weather_info_t s_lock_latest;
static int s_lock_has_new = 0;
static int s_lock_has_data = 0;   /* 是否已成功拉取过（供重建后的锁屏回填） */

static int s_started = 0;

/* 切换城市/开关时用来立即唤醒后台线程 */
static pthread_mutex_t s_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake_cond = PTHREAD_COND_INITIALIZER;
static int s_wake = 0;

/**
 * 立即唤醒后台线程，不用等下一个刷新周期。
 *
 * 要点：先置 s_wake = 1 再 signal。即使此刻线程没在 wait（信号会丢），
 * 它下一轮会看到 s_wake 为 1 而跳过等待，所以不会漏刷新。
 * 调用方：切换城市、锁定/取消锁屏城市时。
 */
void weather_service_request_refresh(void)
{
    pthread_mutex_lock(&s_wake_lock);
    s_wake = 1;
    pthread_cond_signal(&s_wake_cond);
    pthread_mutex_unlock(&s_wake_lock);
}

/**
 * 拉取指定位置的当前天气，只填 info，不碰共享快照。
 * @param location 位置（名称 + 经纬度）
 * @param info     输出：天气数据
 * @return 成功 1，失败 0
 *
 * 注意：内部用 static 缓冲保存 URL / JSON，不可重入。
 *       目前只有刷新线程，以及启动时还没开线程的主线程会调用，二者不并发。
 */
static int fetch_at(const weather_location_t *location, weather_info_t *info)
{
    static char json[2048];
    static char url_https[512];
    static char url_http[512];

    snprintf(url_https, sizeof(url_https), WEATHER_URL_HTTPS_FMT,
             location->latitude, location->longitude);
    snprintf(url_http, sizeof(url_http), WEATHER_URL_HTTP_FMT,
             location->latitude, location->longitude);

    if(!http_get(url_https, url_http, json, sizeof(json))) {
        return 0;
    }

    double temperature = 0;
    double code = 0;
    double feels_like = 0;
    double humidity = 0;
    double wind_speed = 0;
    double precipitation = 0;
    double is_day = 1;
    if(!json_number(json, "temperature_2m", &temperature)) {
        return 0;
    }
    if(!json_number(json, "weather_code", &code)) {
        return 0;
    }
    /* 下面几项即使缺失也不影响主数据展示 */
    json_number(json, "apparent_temperature", &feels_like);
    json_number(json, "relative_humidity_2m", &humidity);
    json_number(json, "wind_speed_10m", &wind_speed);
    json_number(json, "precipitation", &precipitation);
    json_number(json, "is_day", &is_day);

    snprintf(info->city, sizeof(info->city), "%s", location->name);
    info->temperature = (int)(temperature >= 0 ? temperature + 0.5 : temperature - 0.5);
    info->description = wmo_to_desc((int)code);
    info->feels_like = (int)(feels_like >= 0 ? feels_like + 0.5 : feels_like - 0.5);
    info->humidity = (int)humidity;
    info->wind_speed = (int)(wind_speed + 0.5);
    info->precipitation = precipitation;
    info->is_day = is_day != 0;

    return 1;
}

/**
 * 写入天气页快照，并把版本号 +1。
 * 版本号是给 UI 的“有新数据”信号：UI 对比上次看到的版本号，变了才重绘。
 */
static void store_page(const weather_info_t *info)
{
    pthread_mutex_lock(&s_lock);
    s_page_latest = *info;
    s_page_has_data = 1;
    s_page_version++;
    pthread_mutex_unlock(&s_lock);
}

/**
 * 写入锁屏快照。
 *   s_lock_has_new  ：一次性标记，poll 取走后清零（给正在显示的锁屏用）
 *   s_lock_has_data ：粘性标记，表示“至少成功拉过一次”（给重建的锁屏回填用）
 */
static void store_lock(const weather_info_t *info)
{
    pthread_mutex_lock(&s_lock);
    s_lock_latest = *info;
    s_lock_has_new = 1;
    s_lock_has_data = 1;
    pthread_mutex_unlock(&s_lock);
}

/**
 * 同步拉取一次“锁屏位置”的天气（启动时用）。
 * 成功会写锁屏快照；失败不改任何状态。
 * @return 成功 1，失败 0
 * 调用方：main()，在 LVGL 主循环开始前。
 */
int weather_service_fetch(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    weather_location_t location;
    pthread_mutex_lock(&s_lock);
    location = s_lock_location;
    pthread_mutex_unlock(&s_lock);

    if(!fetch_at(&location, info)) {
        return 0;
    }

    store_lock(info);
    return 1;
}

/**
 * 执行一次刷新：
 *   1) 在锁内拷贝页面位置、锁屏位置，避免抓取途中被改；
 *   2) 天气页位置必拉，成功就 store_page；
 *   3) 锁屏位置和页面位置相同 -> 直接复用结果，省一次请求；
 *      不同 -> 单独再拉一次锁屏位置。
 *
 * 注意：网络请求全部在锁外做，避免阻塞 UI 线程。
 */
static void refresh_once(void)
{
    weather_location_t page_location;
    weather_location_t lock_location;

    pthread_mutex_lock(&s_lock);
    page_location = s_page_location;
    lock_location = s_lock_location;
    pthread_mutex_unlock(&s_lock);

    weather_info_t info;
    int page_ok = fetch_at(&page_location, &info);
    if(page_ok) {
        store_page(&info);
    }

    int same_location = (strcmp(page_location.name, lock_location.name) == 0) &&
                        (page_location.latitude == lock_location.latitude) &&
                        (page_location.longitude == lock_location.longitude);
    if(same_location) {
        if(page_ok) {
            store_lock(&info);
        }
        return;
    }

    weather_info_t lock_info;
    if(fetch_at(&lock_location, &lock_info)) {
        store_lock(&lock_info);
    }
}

/**
 * 后台线程主循环：每 interval 秒、或被 request_refresh 唤醒时跑一次 refresh_once。
 * 定时等待用 CLOCK_REALTIME + 条件变量实现。
 * @param arg 刷新间隔（秒），通过 uintptr_t 传入
 */
static void *refresh_thread(void *arg)
{
    unsigned interval_sec = (unsigned)(uintptr_t)arg;

    for(;;) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += interval_sec;

        pthread_mutex_lock(&s_wake_lock);
        if(!s_wake) {
            pthread_cond_timedwait(&s_wake_cond, &s_wake_lock, &ts);
        }
        s_wake = 0;
        pthread_mutex_unlock(&s_wake_lock);

        refresh_once();
    }

    return NULL;
}

/**
 * 启动后台刷新线程，只启动一次（interval 为 0 时忽略）。
 * 线程 detach，不阻塞主线程。
 * @param interval_sec 刷新周期（秒）
 */
void weather_service_start_periodic(unsigned interval_sec)
{
    if(s_started || interval_sec == 0) {
        return;
    }
    s_started = 1;

    pthread_t tid;
    if(pthread_create(&tid, NULL, refresh_thread, (void *)(uintptr_t)interval_sec) == 0) {
        pthread_detach(tid);
    }
}

/**
 * 取“新到的锁屏数据”，一次性：
 * 有未消费的新快照就拷出来并清标记，返回 1；否则返回 0。
 * @param info 输出：新快照
 * 调用方：main 的 500ms 定时器，用来刷锁屏卡片。
 */
int weather_service_poll(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    int has_new = 0;
    pthread_mutex_lock(&s_lock);
    if(s_lock_has_new) {
        *info = s_lock_latest;
        s_lock_has_new = 0;
        has_new = 1;
    }
    pthread_mutex_unlock(&s_lock);

    return has_new;
}

/**
 * 读取锁屏最近快照，不消费新标记。
 * @param info 输出：最近一次锁屏快照
 * @return 是否成功拉取过（has_data）
 * 用途：锁屏重建时先回填，避免一直显示占位符。
 */
int weather_service_lock_get(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    pthread_mutex_lock(&s_lock);
    int has_data = s_lock_has_data;
    if(has_data) {
        *info = s_lock_latest;
    }
    pthread_mutex_unlock(&s_lock);

    return has_data;
}

/**
 * 读取天气页最近快照，不消费。
 * @param info 输出：最近一次天气页快照
 * @return 是否成功拉取过
 * 用途：天气页指标卡、主页天气胶囊。
 */
int weather_service_page_get(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    pthread_mutex_lock(&s_lock);
    int has_data = s_page_has_data;
    if(has_data) {
        *info = s_page_latest;
    }
    pthread_mutex_unlock(&s_lock);

    return has_data;
}

/**
 * 天气页快照版本号，每成功拉取一次 +1。
 * UI 对比自己上次记录的版本号，变了才重绘，避免无谓刷新。
 */
unsigned weather_service_page_version(void)
{
    pthread_mutex_lock(&s_lock);
    unsigned version = s_page_version;
    pthread_mutex_unlock(&s_lock);

    return version;
}

/**
 * 读取天气页当前城市（id + 经纬度），纯配置。
 * @param location 输出：天气页位置
 * 用途：天气页初始化时定位到上次选中的城市。
 */
void weather_service_page_get_location(weather_location_t *location)
{
    if(location == NULL) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    *location = s_page_location;
    pthread_mutex_unlock(&s_lock);
}

/**
 * 读取锁屏城市是否被用户显式锁定。
 * @return 1 已锁定，0 未锁定（锁屏回落到默认从化）
 * 用途：天气页开关的状态判断。
 */
int weather_service_get_lock_pinned(void)
{
    pthread_mutex_lock(&s_lock);
    int pinned = s_lock_pinned;
    pthread_mutex_unlock(&s_lock);

    return pinned;
}

/**
 * 读取锁屏城市（id + 经纬度），纯配置，不依赖网络。
 * @param location 输出：锁屏位置
 * 用途：锁屏卡片城市名、天气页“锁屏·城市”标签。
 */
void weather_service_lock_get_location(weather_location_t *location)
{
    if(location == NULL) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    *location = s_lock_location;
    pthread_mutex_unlock(&s_lock);
}

/**
 * 把配置写回 /root/.weather_location，格式为 6 行 7 个字段：
 *   天气页城市 id
 *   纬度 经度
 *   是否锁定（0/1）
 *   锁屏城市 id
 *   纬度 经度
 *
 * 打开失败静默返回：不影响运行，只是重启后回到默认值。
 */
static void save_config(void)
{
    weather_location_t page_location;
    weather_location_t lock_location;
    int pinned;

    pthread_mutex_lock(&s_lock);
    page_location = s_page_location;
    lock_location = s_lock_location;
    pinned = s_lock_pinned;
    pthread_mutex_unlock(&s_lock);

    FILE *fp = fopen(LOCATION_FILE, "w");
    if(fp == NULL) {
        return;
    }
    /* 六行：天气页城市、经纬度、是否锁定、锁屏城市、经纬度 */
    fprintf(fp, "%s\n%.6f %.6f\n%d\n%s\n%.6f %.6f\n",
            page_location.name, page_location.latitude, page_location.longitude,
            pinned,
            lock_location.name, lock_location.latitude, lock_location.longitude);
    fclose(fp);
}

/**
 * 切换天气页城市：只改 s_page_location，不动锁屏城市。
 * 落盘并唤醒刷新线程。
 * @param name      城市 id
 * @param latitude  纬度
 * @param longitude 经度
 *
 * 注意：锁屏城市只有用户拨天气页的开关才会变。
 */
void weather_service_select_city(const char *name, double latitude, double longitude)
{
    if(name == NULL || name[0] == '\0') {
        return;
    }

    pthread_mutex_lock(&s_lock);
    snprintf(s_page_location.name, sizeof(s_page_location.name), "%s", name);
    s_page_location.latitude = latitude;
    s_page_location.longitude = longitude;
    pthread_mutex_unlock(&s_lock);

    s_loaded = 1;
    save_config();
    weather_service_request_refresh();
}

/**
 * 锁定 / 取消锁屏城市：
 *   1 -> 锁屏城市 = 当前天气页城市
 *   0 -> 锁屏城市 = 默认从化
 * @param pinned 1 锁定，0 取消
 *
 * 纯本地操作，立即生效（不等网络）；落盘并唤醒刷新线程。
 */
void weather_service_set_lock_pinned(int pinned)
{
    pinned = pinned ? 1 : 0;

    pthread_mutex_lock(&s_lock);
    s_lock_pinned = pinned;
    s_lock_location = pinned ? s_page_location : k_default_location;
    pthread_mutex_unlock(&s_lock);

    s_loaded = 1;
    save_config();
    weather_service_request_refresh();
}

/**
 * 启动时读配置，只读一次（s_loaded 去重）。
 *
 * 兼容老格式：老文件只有 3~4 个字段，第 4 个当作“是否锁定”；
 * 没有锁屏城市时按“锁定=当前页城市，否则从化”派生。
 * 旧版保存的英文城市名会迁移成行政区划 id。
 */
void weather_service_load_location(void)
{
    if(s_loaded) {
        return;
    }

    FILE *fp = fopen(LOCATION_FILE, "r");
    if(fp != NULL) {
        char name[32] = {0};
        char lock_name[32] = {0};
        double latitude = 0;
        double longitude = 0;
        double lock_lat = 0;
        double lock_lon = 0;
        int pinned = 0;

        /* 老格式只有 3~4 个字段；新格式多了锁屏城市的两行 */
        int count = fscanf(fp, "%31s %lf %lf %d %31s %lf %lf",
                           name, &latitude, &longitude, &pinned,
                           lock_name, &lock_lat, &lock_lon);
        fclose(fp);

        if(count >= 3 && name[0] != '\0') {
            /* 旧版保存的是英文名，统一迁移成城市 id */
            if(weather_city_by_id(name) == NULL) {
                const weather_city_t *legacy = weather_city_find_legacy(name);
                if(legacy != NULL) {
                    snprintf(name, sizeof(name), "%s", legacy->id);
                    latitude = legacy->latitude;
                    longitude = legacy->longitude;
                }
            }

            int has_lock = 0;
            if(count >= 7 && lock_name[0] != '\0') {
                if(weather_city_by_id(lock_name) == NULL) {
                    const weather_city_t *legacy = weather_city_find_legacy(lock_name);
                    if(legacy != NULL) {
                        snprintf(lock_name, sizeof(lock_name), "%s", legacy->id);
                        lock_lat = legacy->latitude;
                        lock_lon = legacy->longitude;
                    }
                }
                has_lock = weather_city_by_id(lock_name) != NULL;
            }

            pthread_mutex_lock(&s_lock);
            snprintf(s_page_location.name, sizeof(s_page_location.name), "%s", name);
            s_page_location.latitude = latitude;
            s_page_location.longitude = longitude;

            s_lock_pinned = pinned ? 1 : 0;
            if(has_lock) {
                snprintf(s_lock_location.name, sizeof(s_lock_location.name), "%s", lock_name);
                s_lock_location.latitude = lock_lat;
                s_lock_location.longitude = lock_lon;
            } else {
                /* 老格式没有锁屏城市：锁定就用当前页城市，否则从化 */
                s_lock_location = s_lock_pinned ? s_page_location : k_default_location;
            }
            pthread_mutex_unlock(&s_lock);
        }
    }
    s_loaded = 1;
}
