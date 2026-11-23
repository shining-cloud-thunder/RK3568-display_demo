/**
 * @file weather_service.h
 * @brief 天气数据服务：天气页位置 + 锁屏位置（锁定某个城市）
 */

#ifndef WEATHER_SERVICE_H
#define WEATHER_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

/* 天气数据：网络层填充，UI 层只读 */
typedef struct {
    char        city[32];     /* 城市内部名（英文标识，用于持久化） */
    int         temperature;  /* 摄氏度 */
    const char *description;  /* 天气描述（中文），如 晴 / 多云 */
    int         feels_like;   /* 体感温度，摄氏度 */
    int         humidity;     /* 相对湿度，% */
    int         wind_speed;   /* 风速，km/h */
    double      precipitation;/* 当前降水量，mm */
    int         is_day;       /* 1 白天，0 夜晚 */
} weather_info_t;

/* 天气位置（城市名 + 经纬度） */
typedef struct {
    char   name[32];
    double latitude;
    double longitude;
} weather_location_t;

/**
 * 同步拉取一次「锁屏位置」的实时天气（启动时调用，成功返回 1）。
 */
int weather_service_fetch(weather_info_t *info);

/**
 * 启动后台刷新线程：每 interval_sec 秒拉一次天气页位置和锁屏位置。
 * 网络请求在独立线程里做，不阻塞 LVGL。
 */
void weather_service_start_periodic(unsigned interval_sec);

/**
 * 取后台线程新拉到的「锁屏位置」数据（供锁屏天气卡片使用）。
 * 有新数据返回 1 并填充 info；没有则返回 0。
 */
int weather_service_poll(weather_info_t *info);

/**
 * 读取「锁屏位置」的最近快照（不消耗新数据标记）。
 * 锁屏重建后用它立即回填，避免一直显示占位符。
 * 有数据返回 1。
 */
int weather_service_lock_get(weather_info_t *info);

/**
 * 读取「天气页位置」的最近快照，有数据返回 1。
 */
int weather_service_page_get(weather_info_t *info);

/**
 * 天气页快照版本号：每次成功拉取天气页位置时自增。
 */
unsigned weather_service_page_version(void);

/**
 * 从 /root/.weather_location 读取上次选择的城市和锁屏锁定状态。
 */
void weather_service_load_location(void);

/**
 * 切换天气页城市并立即触发刷新（只改天气页位置，不影响锁屏城市）。
 */
void weather_service_select_city(const char *name, double latitude, double longitude);

/**
 * 读取天气页当前选择的位置。
 */
void weather_service_page_get_location(weather_location_t *location);

/**
 * 锁定/取消锁屏城市（纯本地配置，不依赖网络）：
 *   1 -> 锁定为天气页当前城市
 *   0 -> 取消锁定，锁屏回落到默认从化
 */
void weather_service_set_lock_pinned(int pinned);

/**
 * 读取锁屏城市是否被显式锁定（1 锁定，0 默认从化）。
 */
int weather_service_get_lock_pinned(void);

/**
 * 读取锁屏城市位置（纯配置，切换后立即生效，不用等网络）。
 */
void weather_service_lock_get_location(weather_location_t *location);

/**
 * 立即请求一次刷新（唤醒后台线程，不等下一个刷新周期）。
 */
void weather_service_request_refresh(void);

#ifdef __cplusplus
}
#endif

/**
 * 城市内部名（持久化用的英文标识）转显示名（中文）。
 * 未知城市原样返回，NULL 返回空字符串。
 */
const char *weather_service_city_display(const char *name);

#endif /* WEATHER_SERVICE_H */
