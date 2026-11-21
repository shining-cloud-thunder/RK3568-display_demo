/**
 * @file weather_service.c
 * @brief 从 Open-Meteo 拉取从化天气，解析温度与 WMO 天气代码
 *
 * 启动时拉取一次，之后由后台线程按间隔（默认 60 秒）刷新；
 * 返回的 description 可直接交给 weather_box_update()，
 * 其关键字也能被天气卡片选图标逻辑识别。
 */

#include "../include/weather_service.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 从化区政府附近：23.548N, 113.586E */
#define WEATHER_URL_HTTPS \
    "https://api.open-meteo.com/v1/forecast?latitude=23.548&longitude=113.586" \
    "&current=temperature_2m,weather_code,apparent_temperature,relative_humidity_2m," \
    "wind_speed_10m,precipitation,is_day&timezone=Asia%2FShanghai"

/*
 * 板子上的 busybox wget 通常没编 TLS，不认 https，
 * 所以 wget 走明文 HTTP（Open-Meteo 支持，返回同样的 JSON）。
 */
#define WEATHER_URL_HTTP \
    "http://api.open-meteo.com/v1/forecast?latitude=23.548&longitude=113.586" \
    "&current=temperature_2m,weather_code,apparent_temperature,relative_humidity_2m," \
    "wind_speed_10m,precipitation,is_day&timezone=Asia%2FShanghai"

/* WMO 天气代码 -> 卡片用英文描述（避免引入 CJK 字体） */
static const char *wmo_to_desc(int code)
{
    if(code == 0) {
        return "Clear";
    }
    if(code == 1) {
        return "Mainly Clear";
    }
    if(code == 2) {
        return "Partly Cloudy";
    }
    if(code == 3) {
        return "Cloudy";
    }
    if(code == 45 || code == 48) {
        return "Fog";
    }
    if(code >= 51 && code <= 57) {
        return "Drizzle";
    }
    if(code == 61) {
        return "Light Rain";
    }
    if(code == 63) {
        return "Rain";
    }
    if(code == 65) {
        return "Heavy Rain";
    }
    if(code == 66 || code == 67) {
        return "Freezing Rain";
    }
    if(code >= 71 && code <= 77) {
        return "Snow";
    }
    if(code >= 80 && code <= 82) {
        return "Rain Showers";
    }
    if(code == 85 || code == 86) {
        return "Snow Showers";
    }
    if(code >= 95) {
        return "Thunderstorm";
    }

    return "Unknown";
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

static int http_get(char *out, size_t out_size)
{
    char cmd[512];

    /* 有 curl 就优先走 HTTPS；命令不存在时 stderr 重定向掉，避免刷屏 */
    snprintf(cmd, sizeof(cmd), "curl -s --max-time 4 '%s' 2>/dev/null", WEATHER_URL_HTTPS);
    if(run_capture(cmd, out, out_size)) {
        return 1;
    }

    /* 没有 curl 时退回 wget，用明文 HTTP 绕开 busybox 不支持 TLS 的问题 */
    snprintf(cmd, sizeof(cmd), "wget -q -O - -T 4 '%s' 2>/dev/null", WEATHER_URL_HTTP);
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

/* 后台线程与 LVGL 线程共享的最新数据 */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static weather_info_t s_latest;
static int s_has_new = 0;
static int s_has_data = 0;
static unsigned s_version = 0;
static int s_started = 0;

int weather_service_fetch(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    static char json[2048];
    if(!http_get(json, sizeof(json))) {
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

    info->city = "Conghua";
    info->temperature = (int)(temperature >= 0 ? temperature + 0.5 : temperature - 0.5);
    info->description = wmo_to_desc((int)code);
    info->feels_like = (int)(feels_like >= 0 ? feels_like + 0.5 : feels_like - 0.5);
    info->humidity = (int)humidity;
    info->wind_speed = (int)(wind_speed + 0.5);
    info->precipitation = precipitation;
    info->is_day = is_day != 0;

    /* 缓存快照，供天气页 / 后台线程等其它读者使用 */
    pthread_mutex_lock(&s_lock);
    s_latest = *info;
    s_has_data = 1;
    s_has_new = 1;
    s_version++;
    pthread_mutex_unlock(&s_lock);

    return 1;
}

static void *refresh_thread(void *arg)
{
    unsigned interval_sec = (unsigned)(uintptr_t)arg;

    for(;;) {
        sleep(interval_sec);

        weather_info_t info;
        weather_service_fetch(&info);   /* 成功时内部会更新共享快照 */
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
    if(s_has_new) {
        *info = s_latest;
        s_has_new = 0;
        has_new = 1;
    }
    pthread_mutex_unlock(&s_lock);

    return has_new;
}

int weather_service_get(weather_info_t *info)
{
    if(info == NULL) {
        return 0;
    }

    pthread_mutex_lock(&s_lock);
    int has_data = s_has_data;
    if(has_data) {
        *info = s_latest;
    }
    pthread_mutex_unlock(&s_lock);

    return has_data;
}

unsigned weather_service_version(void)
{
    pthread_mutex_lock(&s_lock);
    unsigned version = s_version;
    pthread_mutex_unlock(&s_lock);

    return version;
}
