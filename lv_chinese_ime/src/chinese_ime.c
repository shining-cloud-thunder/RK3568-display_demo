/**
 * @file lv_chinese_ime.c
 * @brief 在 lv_keyboard 基础上增加中文拼音候选的键盘实现（修复版）
 *
 * 相比上游版本做了以下修复：
 *  1. 候选条挂到键盘所在的屏幕，而不是 lv_scr_act()（聊天页创建时屏幕还没加载）；
 *  2. 候选条跟随键盘显隐，并默认隐藏，避免透明面板拦截触摸；
 *  3. 拼音缓冲加入边界检查，ta_count 改为按字符串长度实时计算，避免 0-1 回绕成 255；
 *  4. 候选上屏前校验输入框尾部确实是当前拼音，光标移动/空格/切换输入框时不会删错字符；
 *  5. 词库只在首次使用时解析一次，避免每次按键都全量 cJSON_Parse；
 *  6. 增加启用开关、重置、提交首候选等接口，方便按输入框类型控制中文输入；
 *  7. 单例销毁后置空，支持聊天页反复打开/关闭。
 */

/*********************
 *      INCLUDES
 *********************/
#include "../lv_chinese_ime.h"
#include "chinese_ime.h"

#if LV_CHINESE_IME
#include "cJSON.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/**********************
 *  STATIC PROTOTYPES
 **********************/
static void lv_chinese_ime_constructor(lv_obj_t * obj);
static void lv_chinese_ime_def_event_cb(lv_event_t * e);
static void select_font_event_cb(lv_event_t * e);

static void reset_composition(void);
static void update_candidates(void);
static void apply_candidate_text(const char * text);
static bool tail_matches_ci(const char * tail, const char * pinyin, size_t len);
static cJSON * ensure_dict_root(void);

/**********************
 *  STATIC VARIABLES
 **********************/
static lv_chinese_ime_pt s_ime;
/* 词库解析结果只保留一份，避免每次按键重复解析 40KB JSON */
static cJSON * s_dict_root;

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

/**
 * 创建中文输入法键盘
 * @param parent 父对象，通常就是聊天页的 screen
 * @return 键盘对象（可以继续按 lv_keyboard 的方式使用）
 */
lv_obj_t * lv_chinese_ime_create(lv_obj_t * parent)
{
    /* 插件是全局单例：如果上一页没有正常释放，先清掉旧实例，避免泄漏 */
    if(s_ime != NULL) {
        lv_obj_t * old_kb = s_ime->keyboard;
        lv_chinese_ime_del(old_kb);
    }

    LV_LOG_INFO("begin");
    lv_obj_t * obj = lv_keyboard_create(parent);

    lv_chinese_ime_constructor(obj);

    lv_obj_add_event_cb(obj, lv_chinese_ime_def_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return obj;
}

/**
 * 销毁键盘、候选条与词库缓存
 * @param obj 键盘对象；允许传 NULL，只清理插件内部资源
 */
void lv_chinese_ime_del(lv_obj_t * obj)
{
    if(s_ime != NULL) {
        /* 候选条是屏幕的子对象，必须在屏幕销毁前主动删除 */
        if(s_ime->font_panel != NULL) {
            lv_obj_del(s_ime->font_panel);
            s_ime->font_panel = NULL;
        }
        lv_mem_free(s_ime);
        s_ime = NULL;
    }

    if(s_dict_root != NULL) {
        cJSON_Delete(s_dict_root);
        s_dict_root = NULL;
    }

    if(obj != NULL) {
        lv_obj_del(obj);
    }
}

/**
 * 设置自定义词库（传 NULL 时恢复内置词库）
 */
void lv_chinese_ime_set_dict(const char * dict)
{
    if(s_ime == NULL) {
        return;
    }

    if(s_dict_root != NULL) {
        cJSON_Delete(s_dict_root);
        s_dict_root = NULL;
    }

    s_ime->dict = (dict != NULL) ? dict : zh_cn_pinyin_dict;
    reset_composition();
}

/**
 * 设置候选字条字体
 */
void lv_chinese_ime_set_text_font(const lv_font_t * value, lv_style_selector_t selector)
{
    if(s_ime == NULL || s_ime->font_panel == NULL) {
        return;
    }
    lv_obj_set_style_text_font(s_ime->font_panel, value, selector);
}

/**
 * 开启/关闭中文候选
 * 关闭后键盘仍可正常输入英文，只是不再累积拼音、不再弹候选
 */
void lv_chinese_ime_set_enabled(bool enabled)
{
    if(s_ime == NULL) {
        return;
    }

    if(s_ime->enabled != enabled) {
        s_ime->enabled = enabled;
        reset_composition();
    }
}

/**
 * 当前是否还有未上屏的拼音
 */
bool lv_chinese_ime_is_composing(void)
{
    return (s_ime != NULL) && (s_ime->input_char[0] != '\0');
}

/**
 * 把第一个候选字上屏
 * 用于“发送/创建/登录”按钮前，避免把原始拼音直接提交出去
 */
bool lv_chinese_ime_commit_first(void)
{
    if(s_ime == NULL || s_ime->font_panel == NULL || s_ime->input_char[0] == '\0') {
        return false;
    }

    lv_obj_t * first = lv_obj_get_child(s_ime->font_panel, 0);
    if(first == NULL) {
        reset_composition();
        return false;
    }

    apply_candidate_text(lv_label_get_text(first));
    return true;
}

/**
 * 清空拼音缓冲、候选条并隐藏候选条
 */
void lv_chinese_ime_reset(void)
{
    reset_composition();
}

/**
 * 获取候选字条对象，便于界面层设置背景、高度、文字颜色等样式
 */
lv_obj_t * lv_chinese_ime_get_panel(void)
{
    return (s_ime != NULL) ? s_ime->font_panel : NULL;
}

/*=====================
 *   内部实现
 *====================*/

/**
 * 清空拼音与候选条，并把候选条隐藏
 */
static void reset_composition(void)
{
    if(s_ime == NULL) {
        return;
    }

    lv_memset_00(s_ime->input_char, sizeof(s_ime->input_char));

    if(s_ime->font_panel != NULL) {
        lv_obj_clean(s_ime->font_panel);
        lv_obj_add_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

/**
 * 延迟解析词库，只解析一次
 */
static cJSON * ensure_dict_root(void)
{
    if(s_ime == NULL || s_ime->dict == NULL) {
        return NULL;
    }

    if(s_dict_root == NULL) {
        s_dict_root = cJSON_Parse(s_ime->dict);
        if(s_dict_root == NULL) {
            printf("lv_chinese_ime: parse dict fail.\n");
        }
    }

    return s_dict_root;
}

/**
 * 根据当前拼音重建候选字条
 */
static void update_candidates(void)
{
    if(s_ime == NULL || s_ime->font_panel == NULL) {
        return;
    }

    lv_obj_clean(s_ime->font_panel);

    if(!s_ime->enabled || s_ime->input_char[0] == '\0') {
        lv_obj_add_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    cJSON * root = ensure_dict_root();
    if(root == NULL) {
        lv_obj_add_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    cJSON * arr = cJSON_GetObjectItem(root, s_ime->input_char);
    int count = cJSON_GetArraySize(arr);

    for(int i = 0; i < count; i++) {
        cJSON * item = cJSON_GetArrayItem(arr, i);
        if(item == NULL || item->valuestring == NULL) {
            continue;
        }

        lv_obj_t * label = lv_label_create(s_ime->font_panel);
        lv_label_set_text(label, item->valuestring);
        lv_obj_add_flag(label, LV_OBJ_FLAG_CLICKABLE);
        /* 加一点内边距，扩大触摸热区，手指更容易点中 */
        lv_obj_set_style_pad_left(label, 6, 0);
        lv_obj_set_style_pad_right(label, 6, 0);
        lv_obj_set_style_pad_top(label, 8, 0);
        lv_obj_set_style_pad_bottom(label, 8, 0);
        lv_obj_set_style_radius(label, 6, 0);
        lv_obj_set_style_bg_opa(label, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(label, lv_color_white(), LV_STATE_PRESSED);
        lv_obj_add_event_cb(label, select_font_event_cb, LV_EVENT_CLICKED, NULL);
    }

    if(lv_obj_get_child_cnt(s_ime->font_panel) > 0) {
        lv_obj_clear_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

/**
 * 判断输入框尾部是否正好是当前拼音（忽略大小写）
 * 只有匹配时才删除，避免光标移动、空格、切换输入框后误删正文
 */
static bool tail_matches_ci(const char * tail, const char * pinyin, size_t len)
{
    size_t i;
    for(i = 0; i < len; i++) {
        if(tolower((unsigned char)tail[i]) != tolower((unsigned char)pinyin[i])) {
            return false;
        }
    }
    return true;
}

/**
 * 把候选字写入输入框，并清空拼音
 */
static void apply_candidate_text(const char * text)
{
    if(s_ime == NULL || text == NULL) {
        return;
    }

    lv_obj_t * ta = lv_keyboard_get_textarea(s_ime->keyboard);
    size_t n = strlen(s_ime->input_char);

    if(ta != NULL) {
        const char * cur = lv_textarea_get_text(ta);
        size_t cur_len = (cur != NULL) ? strlen(cur) : 0;

        /* 只有输入框末尾确实是当前拼音时才删除，否则直接插入候选字 */
        if(n > 0 && cur_len >= n && tail_matches_ci(cur + cur_len - n, s_ime->input_char, n)) {
            for(size_t i = 0; i < n; i++) {
                lv_textarea_del_char(ta);
            }
        }

        lv_textarea_add_text(ta, text);
    }

    reset_composition();
}

/**
 * 键盘按键事件：累积拼音、回删、刷新候选
 */
static void lv_chinese_ime_def_event_cb(lv_event_t * e)
{
    lv_obj_t * obj = lv_event_get_target(e);

    uint16_t btn_id = lv_btnmatrix_get_selected_btn(obj);
    if(btn_id == LV_BTNMATRIX_BTN_NONE) {
        return;
    }

    const char * txt = lv_btnmatrix_get_btn_text(obj, btn_id);
    if(txt == NULL) {
        return;
    }

    /* 回车 / 确认：结束本次拼音输入 */
    if(strcmp(txt, "Enter") == 0 || strcmp(txt, LV_SYMBOL_NEW_LINE) == 0 ||
       strcmp(txt, LV_SYMBOL_OK) == 0) {
        reset_composition();
    }
    /* 退格：只回删拼音缓冲，输入框内容由键盘默认逻辑处理 */
    else if(strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        if(s_ime != NULL && s_ime->enabled) {
            size_t len = strlen(s_ime->input_char);
            if(len > 0) {
                s_ime->input_char[len - 1] = '\0';
            }
            update_candidates();
        }
    }
    /* 单个字母：累积拼音（统一转小写，词库键均为小写） */
    else if(txt[1] == '\0' &&
            ((txt[0] >= 'a' && txt[0] <= 'z') || (txt[0] >= 'A' && txt[0] <= 'Z'))) {
        if(s_ime != NULL && s_ime->enabled) {
            size_t len = strlen(s_ime->input_char);
            if(len + 1 < sizeof(s_ime->input_char)) {
                s_ime->input_char[len] = (char)tolower((unsigned char)txt[0]);
                s_ime->input_char[len + 1] = '\0';
            }
            update_candidates();
        }
    }
    /* 空格、标点、切换 ABC/数字等：结束本次拼音，避免后续删错字符 */
    else {
        reset_composition();
    }
}

/**
 * 点击候选字
 */
static void select_font_event_cb(lv_event_t * e)
{
    lv_obj_t * label = lv_event_get_target(e);
    apply_candidate_text(lv_label_get_text(label));
}

/**
 * 构造函数：创建候选条
 */
static void lv_chinese_ime_constructor(lv_obj_t * obj)
{
    s_ime = (lv_chinese_ime_pt)lv_mem_alloc(sizeof(lv_chinese_ime_t));
    if(s_ime == NULL) {
        return;
    }
    lv_memset_00(s_ime, sizeof(lv_chinese_ime_t));

    s_ime->keyboard = obj;
    s_ime->dict = zh_cn_pinyin_dict;
    /* 默认关闭，由界面层在聚焦具体输入框时按需开启 */
    s_ime->enabled = false;

    /*
     * 关键修复：候选条必须挂到键盘所在的屏幕。
     * 聊天页是先 create 再 lv_scr_load，此时 lv_scr_act() 还是主页。
     */
    lv_obj_t * scr = lv_obj_get_screen(obj);
    s_ime->font_panel = lv_obj_create(scr);
    lv_obj_set_size(s_ime->font_panel, LV_PCT(100), 44);
    lv_obj_set_flex_flow(s_ime->font_panel, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_ime->font_panel,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(s_ime->font_panel, 16, 0);
    lv_obj_set_style_pad_right(s_ime->font_panel, 16, 0);
    lv_obj_set_style_pad_top(s_ime->font_panel, 0, 0);
    lv_obj_set_style_pad_bottom(s_ime->font_panel, 0, 0);
    lv_obj_set_style_pad_column(s_ime->font_panel, 8, 0);
    /* 候选多时允许横向滑动，不显示滚动条 */
    lv_obj_set_scroll_dir(s_ime->font_panel, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_ime->font_panel, LV_SCROLLBAR_MODE_OFF);
    lv_obj_align_to(s_ime->font_panel, obj, LV_ALIGN_OUT_TOP_MID, 0, 0);
    /* 默认隐藏：没有候选时不能留一条透明可点击的区域 */
    lv_obj_add_flag(s_ime->font_panel, LV_OBJ_FLAG_HIDDEN);
}

#endif /*LV_CHINESE_IME*/
