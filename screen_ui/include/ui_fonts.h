/**
 * @file ui_fonts.h
 * @brief 中文界面字体声明
 *
 * 三份字体由 docs/cn_font_needed_list/chars_list.txt 按字号生成，
 * 只包含界面固定中文文案用到的字符；文件名/路径等动态文本继续用 Montserrat。
 */

#ifndef UI_FONTS_H
#define UI_FONTS_H

#include "lvgl/lvgl.h"

LV_FONT_DECLARE(SourceHanSansCN_Medium_14);
LV_FONT_DECLARE(SourceHanSansCN_Medium_16);
LV_FONT_DECLARE(SourceHanSansCN_Medium_24);

#endif /* UI_FONTS_H */
