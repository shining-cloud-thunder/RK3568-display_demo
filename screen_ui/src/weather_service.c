/**
 * @file weather_service.c
 * @brief 天气数据服务：天气页位置 + 锁屏位置（默认从化）
 *
 * 维护两份位置和两份快照：
 *   - 天气页位置：左侧城市列表选择，页面使用
 *   - 锁屏位置：锁屏天气卡片使用；跟随开关打开时与天气页位置同步
 *
 * 后台线程按间隔刷新；切换城市/开关时通过条件变量立即唤醒。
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

/* WMO 天气代码 -> 中文描述（锁屏、主页胶囊、天气页共用） */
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

/* 城市 id -> 显示名；兼容旧版保存的英文名 */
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

/* 执行命令并读回 stdout，命令不存在或没有输出都算失败 */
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

static int http_get(const char *url_https, const char *url_http, char *out, size_t out_size)
{
    char cmd[640];

    /* 有 curl 就优先走 HTTPS；命令不存在时 stderr 重定向掉，避免刷屏 */
    snprintf(cmd, sizeof(cmd), "curl -s --max-time 4 '%s' 2>/dev/null", url_https);
    if(run_capture(cmd, out, out_size)) {
        return 1;
    }

    /* 没有 curl 时退回 wget，用明文 HTTP 绕开 busybox 不支持 TLS 的问题 */
    snprintf(cmd, sizeof(cmd), "wget -q -O - -T 4 '%s' 2>/dev/null", url_http);
    return run_capture(cmd, out, out_size);
}

/*
 * 在 JSON 里找 "key": 后面的数字。
 * 同一个 key 可能先以字符串形式出现在 current_units 里（如 "°C"），
 * 所以要循环往后找，直到 strtod 能真正解析出数字。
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

static weather_location_t s_page_location = {"Conghua", 23.548, 113.586};
static weather_location_t s_lock_location = {"Conghua", 23.548, 113.586};
static int s_lock_follow = 0;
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

void weather_service_request_refresh(void)
{
    pthread_mutex_lock(&s_wake_lock);
    s_wake = 1;
    pthread_cond_signal(&s_wake_cond);
    pthread_mutex_unlock(&s_wake_lock);
}

/* 拉取指定位置，只填 info，不碰共享快照 */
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

static void store_page(const weather_info_t *info)
{
    pthread_mutex_lock(&s_lock);
    s_page_latest = *info;
    s_page_has_data = 1;
    s_page_version++;
    pthread_mutex_unlock(&s_lock);
}

static void store_lock(const weather_info_t *info)
{
    pthread_mutex_lock(&s_lock);
    s_lock_latest = *info;
    s_lock_has_new = 1;
    s_lock_has_data = 1;
    pthread_mutex_unlock(&s_lock);
}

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

/* 一次刷新：天气页位置必须拉；锁屏位置跟随且相同时复用结果 */
static void refresh_once(void)
{
    weather_location_t page_location;
    weather_location_t lock_location;
    int follow;

    pthread_mutex_lock(&s_lock);
    page_location = s_page_location;
    lock_location = s_lock_location;
    follow = s_lock_follow;
    pthread_mutex_unlock(&s_lock);

    weather_info_t info;
    int page_ok = fetch_at(&page_location, &info);
    if(page_ok) {
        store_page(&info);
    }

    int same_location = (strcmp(page_location.name, lock_location.name) == 0) &&
                        (page_location.latitude == lock_location.latitude) &&
                        (page_location.longitude == lock_location.longitude);
    if(follow && same_location) {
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

unsigned weather_service_page_version(void)
{
    pthread_mutex_lock(&s_lock);
    unsigned version = s_page_version;
    pthread_mutex_unlock(&s_lock);

    return version;
}

void weather_service_page_get_location(weather_location_t *location)
{
    if(location == NULL) {
        return;
    }

    pthread_mutex_lock(&s_lock);
    *location = s_page_location;
    pthread_mutex_unlock(&s_lock);
}

int weather_service_get_lock_follow(void)
{
    pthread_mutex_lock(&s_lock);
    int follow = s_lock_follow;
    pthread_mutex_unlock(&s_lock);

    return follow;
}

static void save_config(void)
{
    weather_location_t page_location;
    int follow;

    pthread_mutex_lock(&s_lock);
    page_location = s_page_location;
    follow = s_lock_follow;
    pthread_mutex_unlock(&s_lock);

    FILE *fp = fopen(LOCATION_FILE, "w");
    if(fp == NULL) {
        return;
    }
    fprintf(fp, "%s\n%.6f %.6f\n%d\n", page_location.name,
            page_location.latitude, page_location.longitude, follow);
    fclose(fp);
}

void weather_service_select_city(const char *name, double latitude, double longitude)
{
    if(name == NULL || name[0] == '\0') {
        return;
    }

    pthread_mutex_lock(&s_lock);
    snprintf(s_page_location.name, sizeof(s_page_location.name), "%s", name);
    s_page_location.latitude = latitude;
    s_page_location.longitude = longitude;
    if(s_lock_follow) {
        s_lock_location = s_page_location;
    }
    pthread_mutex_unlock(&s_lock);

    s_loaded = 1;
    save_config();
    weather_service_request_refresh();
}

void weather_service_set_lock_follow(int follow)
{
    follow = follow ? 1 : 0;

    pthread_mutex_lock(&s_lock);
    s_lock_follow = follow;
    s_lock_location = follow ? s_page_location : k_default_location;
    pthread_mutex_unlock(&s_lock);

    s_loaded = 1;
    save_config();
    weather_service_request_refresh();
}

void weather_service_load_location(void)
{
    if(s_loaded) {
        return;
    }

    FILE *fp = fopen(LOCATION_FILE, "r");
    if(fp != NULL) {
        char name[32] = {0};
        double latitude = 0;
        double longitude = 0;
        int follow = 0;

        if(fgets(name, sizeof(name), fp) != NULL &&
           fscanf(fp, "%lf %lf", &latitude, &longitude) == 2) {
            name[strcspn(name, "\r\n")] = '\0';
            fscanf(fp, "%d", &follow);   /* 老格式没有第三行，保持默认关闭 */

            /* 旧版保存的是英文名，迁移成城市 id */
            if(name[0] != '\0' && weather_city_by_id(name) == NULL) {
                const weather_city_t *legacy = weather_city_find_legacy(name);
                if(legacy != NULL) {
                    snprintf(name, sizeof(name), "%s", legacy->id);
                    latitude = legacy->latitude;
                    longitude = legacy->longitude;
                }
            }

            if(name[0] != '\0') {
                pthread_mutex_lock(&s_lock);
                snprintf(s_page_location.name, sizeof(s_page_location.name), "%s", name);
                s_page_location.latitude = latitude;
                s_page_location.longitude = longitude;
                s_lock_follow = follow ? 1 : 0;
                s_lock_location = s_lock_follow ? s_page_location : k_default_location;
                pthread_mutex_unlock(&s_lock);
            }
        }
        fclose(fp);
    }
    s_loaded = 1;
}
