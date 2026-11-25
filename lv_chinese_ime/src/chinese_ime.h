/**
 * @file chinese_ime.h
 * @brief 中文输入法键盘内部接口
 */

#ifndef CHINESE_IME_H
#define CHINESE_IME_H

#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      INCLUDES
 *********************/
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#else
#include "../../lvgl/lvgl.h"
#endif

#include <stdbool.h>

/**********************
 *      TYPEDEFS
 **********************/
/* 中文输入法运行时数据 */
typedef struct {
    lv_obj_t * keyboard;      /* 键盘本体（lv_keyboard） */
    lv_obj_t * font_panel;    /* 键盘上方的候选字条 */
    const char * dict;        /* JSON 词库字符串 */
    char input_char[24];      /* 当前拼音缓冲，保留足够余量防止越界 */
    bool enabled;             /* 当前输入框是否允许中文候选 */
} lv_chinese_ime_t, *lv_chinese_ime_pt;

/***********************
 * GLOBAL VARIABLES
 ***********************/
extern const char * zh_cn_pinyin_dict;

/**********************
 * GLOBAL PROTOTYPES
 **********************/

/* 创建中文输入法键盘（内部就是一个 lv_keyboard + 候选字条） */
lv_obj_t * lv_chinese_ime_create(lv_obj_t * parent);

/* 销毁键盘、候选条与词库缓存（必须在页面销毁前调用一次） */
void lv_chinese_ime_del(lv_obj_t * obj);

/* 设置自定义 JSON 词库；传 NULL 恢复内置词库 */
void lv_chinese_ime_set_dict(const char * dict);

/* 设置候选字条字体（等价于对候选面板调用 lv_obj_set_style_text_font） */
void lv_chinese_ime_set_text_font(const lv_font_t * value, lv_style_selector_t selector);

/* 开启/关闭中文候选：关闭时仍可正常输入英文，只是不再累积拼音 */
void lv_chinese_ime_set_enabled(bool enabled);

/* 当前是否还有未上屏的拼音 */
bool lv_chinese_ime_is_composing(void);

/* 把第一个候选字上屏；返回 true 表示确实提交了候选 */
bool lv_chinese_ime_commit_first(void);

/* 清空拼音缓冲与候选条，并隐藏候选条 */
void lv_chinese_ime_reset(void);

/* 获取候选字条对象，供界面层设置背景色、高度等样式 */
lv_obj_t * lv_chinese_ime_get_panel(void);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*CHINESE_IME_H*/
