/**
 * @file weather_cities.h
 * @brief 全国省市静态数据（省 -> 地级市）
 *
 * id 使用行政区划代码，作为内部标识持久化；name 为界面显示名。
 * 数据来源：阿里云 DataV 行政区划边界（center 坐标）。
 */

#ifndef WEATHER_CITIES_H
#define WEATHER_CITIES_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *id;          /* 省级行政区划代码，如 "440000" */
    const char *name;        /* 显示名，如 "广东" */
    char        initial;     /* 拼音首字母，如 'G' */
    int         city_start;  /* 在 weather_cities[] 中的起始下标 */
    int         city_count;  /* 下辖市数量 */
} weather_province_t;

typedef struct {
    const char *province_id; /* 所属省 id */
    const char *id;          /* 市级行政区划代码，如 "440100" */
    const char *name;        /* 显示名，如 "广州" */
    char        initial;     /* 拼音首字母 */
    float       latitude;
    float       longitude;
} weather_city_t;

extern const weather_province_t weather_provinces[];
extern const weather_city_t weather_cities[];
extern const int weather_province_count;
extern const int weather_city_count;

const weather_province_t *weather_province_by_id(const char *id);
const weather_city_t *weather_city_by_id(const char *id);
const weather_city_t *weather_city_find_legacy(const char *name);
const char *weather_city_display(const char *id);
const char *weather_province_display(const char *id);
const char *weather_city_province_id(const char *id);

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_CITIES_H */
