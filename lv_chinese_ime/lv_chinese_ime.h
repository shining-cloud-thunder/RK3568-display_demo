/**
 * @file lv_chinese_ime.h
 * @brief 中文拼音输入法键盘插件入口头文件
 *
 * 说明：本目录是从 docs/cn_keyboard_plugin/lv_chinese_ime-master 精简并修复后的副本，
 * 只保留 src 下的键盘实现、词库与 cJSON，不再包含 test 目录中的大体积字体。
 */

#ifndef LV_CHINESE_IME_H
#define LV_CHINESE_IME_H

#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      INCLUDES
 *********************/
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#else
#include "../lvgl/lvgl.h"
#endif

/* 配置文件放在插件目录内部，避免再向项目根目录额外散落文件 */
#include "lv_chinese_ime_conf.h"

#include "src/chinese_ime.h"

/*********************
 *      DEFINES
 *********************/
/* 本插件依赖 LVGL 8.1 及以上版本 */
#if LV_VERSION_CHECK(8, 1, 0) == 0
#error "lv_chinese_ime: Wrong lvgl version"
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /*LV_CHINESE_IME_H*/
