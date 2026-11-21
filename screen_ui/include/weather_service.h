/**
 * @file weather_service.h
 * @brief 从化（广东广州）实时天气获取，启动时拉取一次
 */

#ifndef WEATHER_SERVICE_H
#define WEATHER_SERVICE_H

#include "weather_box.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 拉取一次从化当前天气（Open-Meteo，免 key）。
 * 成功返回 1 并填充 info；失败返回 0，info 保持不变。
 * 依赖板子上有 curl 或 wget 可执行文件，且系统时间正确（HTTPS 证书校验）。
 */
int weather_service_fetch(weather_info_t *info);

/**
 * 启动后台刷新线程：每 interval_sec 秒拉取一次，只拉一次即停止调用本函数。
 * 网络请求在独立线程里做，不阻塞 LVGL；结果用 weather_service_poll() 取。
 */
void weather_service_start_periodic(unsigned interval_sec);

/**
 * 取后台线程新拉到的数据。
 * 有新数据返回 1 并填充 info；没有则返回 0（info 不变）。
 */
int weather_service_poll(weather_info_t *info);

/**
 * 读取最近一次成功拉取到的天气快照（不消费、不影响 poll）。
 * 有数据返回 1，从未成功过返回 0。
 */
int weather_service_get(weather_info_t *info);

/**
 * 快照版本号：每次拉取成功自增，页面可用它判断是否需要刷新。
 */
unsigned weather_service_version(void);

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_SERVICE_H */
