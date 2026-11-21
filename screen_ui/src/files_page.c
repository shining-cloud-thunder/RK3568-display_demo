/**
 * @file files_page.c
 * @brief 文件管理页：单列列表浏览真实文件系统
 *
 * 布局（1024x600）：
 *   0   ~ 72  顶部同色标题条（返回 + Files）
 *   72  ~ 128 工具栏（Up + 当前路径）
 *   128 ~ 600 可滚动文件列表
 */

#include "../include/files_page.h"

#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define FILES_START_PATH "/"
#define MAX_ENTRIES 256 // 最大文件数量限制
#define ENTRY_NAME_LEN 256 // 文件名最大长度
#define ROW_H 60 // 每行高度
#define HEADER_H 72 // 顶部同色标题条高度
#define TOOLBAR_H 56 // 工具栏高度

typedef struct {
    char name[ENTRY_NAME_LEN]; // 文件名
    bool is_dir; // 是否为目录
} dir_entry_t;

static lv_obj_t *s_page = NULL; // 页面对象
static lv_obj_t *s_list = NULL; // 文件列表对象
static lv_obj_t *s_path_label = NULL; // 当前路径标签对象
static lv_obj_t *s_up_btn = NULL; // 上一级按钮对象

static lv_obj_t *s_toast = NULL; // 底部临时提示条对象
static lv_timer_t *s_toast_timer = NULL; // 底部临时提示条定时器对象

static char s_path[PATH_MAX]; // 当前路径字符串
static dir_entry_t s_entries[MAX_ENTRIES]; // 文件列表数组

static void files_rebuild(void);

/* ------------------------------ 小工具 ------------------------------ */

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    size_t len = strlen(src);
    if(len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* 拼接 dir + "/" + name；根目录后面不重复加 "/" */
static void join_path(char *out, size_t out_size, const char *dir, const char *name)
{
    copy_str(out, out_size, dir);

    size_t len = strlen(out);
    if(strcmp(dir, "/") != 0 && len < out_size - 1) {
        out[len++] = '/';
        out[len] = '\0';
    }

    strncat(out, name, out_size - strlen(out) - 1);
}

static void format_size(off_t size, char *buf, size_t buf_size)
{
    static const char *units[] = {"B", "KB", "MB", "GB"};
    double value = (double)size;
    int unit = 0;

    while(value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        unit++;
    }

    if(unit == 0) {
        snprintf(buf, buf_size, "%lld B", (long long)size);
    } else {
        snprintf(buf, buf_size, "%.1f %s", value, units[unit]);
    }
}

static int entry_cmp(const void *a, const void *b)
{
    const dir_entry_t *ea = (const dir_entry_t *)a;
    const dir_entry_t *eb = (const dir_entry_t *)b;

    /* 文件夹永远排在文件前面，同类按名字不区分大小写排序 */
    if(ea->is_dir != eb->is_dir) {
        return ea->is_dir ? -1 : 1;
    }

    return strcasecmp(ea->name, eb->name);
}

static void toast_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_toast_timer = NULL;

    if(s_toast) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }
}

/* 底部临时提示条（点击文件时显示完整路径） */
static void show_toast(const char *text)
{
    if(s_toast) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }
    if(s_toast_timer) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }

    s_toast = lv_label_create(lv_layer_top());
    lv_label_set_text(s_toast, text);
    lv_obj_set_style_text_font(s_toast, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_toast, lv_color_white(), 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x2b2f36), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_toast, 8, 0);
    lv_obj_set_style_pad_all(s_toast, 12, 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -24);

    s_toast_timer = lv_timer_create(toast_timer_cb, 1800, NULL);
    lv_timer_set_repeat_count(s_toast_timer, 1);
}

/* ------------------------------ 行事件 ------------------------------ */

static void row_deleted_cb(lv_event_t *e)
{
    free(lv_event_get_user_data(e));
}

static void row_clicked_cb(lv_event_t *e)
{
    const char *path = (const char *)lv_event_get_user_data(e);

    /* 先复制：重建列表时这一行（连同 user_data）会被删除 */
    static char target[PATH_MAX];
    copy_str(target, sizeof(target), path);

    struct stat st;
    if(stat(target, &st) == 0 && S_ISDIR(st.st_mode)) {
        copy_str(s_path, sizeof(s_path), target);
        files_rebuild();
    } else {
        show_toast(target);
    }
}

/* ------------------------------ 列表构建 ------------------------------ */

static void add_message(const char *text)
{
    lv_obj_t *label = lv_label_create(s_list);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, lv_pct(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x8d939b), 0);
    lv_obj_set_style_pad_top(label, 24, 0);
}

static void add_row(const dir_entry_t *entry)
{
    static char full[PATH_MAX];
    join_path(full, sizeof(full), s_path, entry->name);

    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), ROW_H);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x1b1f26), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x2a3038), LV_STATE_PRESSED);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_left(row, 16, 0);
    lv_obj_set_style_pad_right(row, 16, 0);
    lv_obj_set_style_pad_column(row, 14, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 图标 */
    lv_obj_t *icon = lv_label_create(row);
    lv_label_set_text(icon, entry->is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(entry->is_dir ? 0x81c784 : 0x9aa0a6), 0);

    /* 名称：占满剩余宽度，过长显示省略号 */
    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, entry->name);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(name, 1);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0xe6e8ea), 0);

    /* 文件大小（文件夹不显示） */
    if(!entry->is_dir) {
        struct stat st;
        if(stat(full, &st) == 0) {
            char size_text[32];
            format_size(st.st_size, size_text, sizeof(size_text));
            lv_obj_t *size = lv_label_create(row);
            lv_label_set_text(size, size_text);
            lv_obj_set_style_text_font(size, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_color(size, lv_color_hex(0x8d939b), 0);
        }
    }

    char *path_copy = strdup(full);
    if(path_copy == NULL) {
        return;
    }
    lv_obj_add_event_cb(row, row_clicked_cb, LV_EVENT_CLICKED, path_copy);
    lv_obj_add_event_cb(row, row_deleted_cb, LV_EVENT_DELETE, path_copy);
}

static void files_rebuild(void)
{
    lv_obj_clean(s_list);
    lv_label_set_text(s_path_label, s_path);

    /* 根目录没有上一级 */
    if(strcmp(s_path, "/") == 0) {
        lv_obj_add_state(s_up_btn, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_up_btn, LV_STATE_DISABLED);
    }

    DIR *dir = opendir(s_path);
    if(dir == NULL) {
        add_message("Unable to open this folder");
        return;
    }

    int count = 0;
    struct dirent *de;
    while((de = readdir(dir)) != NULL && count < MAX_ENTRIES) {
        /* 跳过 . 和 ..，同时隐藏所有点开头的隐藏文件 */
        if(de->d_name[0] == '.') {
            continue;
        }

        bool is_dir = de->d_type == DT_DIR;
        if(de->d_type == DT_UNKNOWN) {
            static char full[PATH_MAX];
            struct stat st;
            join_path(full, sizeof(full), s_path, de->d_name);
            is_dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        }

        snprintf(s_entries[count].name, ENTRY_NAME_LEN, "%s", de->d_name);
        s_entries[count].is_dir = is_dir;
        count++;
    }
    closedir(dir);

    if(count == 0) {
        add_message("Empty folder");
        return;
    }

    qsort(s_entries, (size_t)count, sizeof(dir_entry_t), entry_cmp);
    for(int i = 0; i < count; i++) {
        add_row(&s_entries[i]);
    }
}

/* ------------------------------ 导航 ------------------------------ */

static void go_up(void)
{
    if(strcmp(s_path, "/") == 0) {
        return;
    }

    char *slash = strrchr(s_path, '/');
    if(slash == s_path) {
        s_path[1] = '\0';       /* "/xxx" -> "/" */
    } else if(slash != NULL) {
        *slash = '\0';          /* "/a/b" -> "/a" */
    }

    files_rebuild();
}

static void up_btn_cb(lv_event_t *e)
{
    (void)e;
    go_up();
}

static void back_btn_cb(lv_event_t *e)
{
    lv_obj_t *page = (lv_obj_t *)lv_event_get_user_data(e);

    /* 由主页模块播放逆向"收缩回图标"转场，并负责切回主页、删除本页 */
    home_screen_close_app(page);
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_toast_timer) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    if(s_toast) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }

    s_page = NULL;
    s_list = NULL;
    s_path_label = NULL;
    s_up_btn = NULL;
}

/* ------------------------------ 页面构建 ------------------------------ */

lv_obj_t *files_page_create(const app_def_t *app)
{
    /* 返回转场由主页模块统一处理，这里只负责建页面 */
    snprintf(s_path, sizeof(s_path), "%s", FILES_START_PATH);

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f1115), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s_page = scr;
    lv_obj_add_event_cb(scr, page_deleted_cb, LV_EVENT_DELETE, NULL);

    /* 顶部同色标题条 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, lv_pct(100), HEADER_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *back = lv_btn_create(bar);
    lv_obj_set_size(back, 56, 56);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, back_btn_cb, LV_EVENT_CLICKED, scr);

    lv_obj_t *arrow = lv_label_create(back);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(arrow, lv_color_white(), 0);
    lv_obj_center(arrow);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, app->name);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);

    /* 工具栏：Up + 当前路径 */
    lv_obj_t *toolbar = lv_obj_create(scr);
    lv_obj_remove_style_all(toolbar);
    lv_obj_set_size(toolbar, lv_pct(100), TOOLBAR_H);
    lv_obj_set_pos(toolbar, 0, HEADER_H);
    lv_obj_set_style_bg_color(toolbar, lv_color_hex(0x14181f), 0);
    lv_obj_set_style_bg_opa(toolbar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(toolbar, 16, 0);
    lv_obj_set_style_pad_right(toolbar, 16, 0);
    lv_obj_set_style_pad_column(toolbar, 16, 0);
    lv_obj_set_flex_flow(toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(toolbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_up_btn = lv_btn_create(toolbar);
    lv_obj_set_size(s_up_btn, 96, 40);
    lv_obj_set_style_bg_color(s_up_btn, lv_color_hex(0x2b3038), 0);
    lv_obj_set_style_bg_opa(s_up_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s_up_btn, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_set_style_radius(s_up_btn, 8, 0);
    lv_obj_set_style_shadow_width(s_up_btn, 0, 0);
    lv_obj_add_event_cb(s_up_btn, up_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *up_text = lv_label_create(s_up_btn);
    lv_label_set_text(up_text, LV_SYMBOL_UP " Up");
    lv_obj_set_style_text_font(up_text, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(up_text, lv_color_white(), 0);
    lv_obj_center(up_text);

    s_path_label = lv_label_create(toolbar);
    lv_label_set_long_mode(s_path_label, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(s_path_label, 1);
    lv_obj_set_style_text_font(s_path_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_path_label, lv_color_hex(0xb0b6bd), 0);

    /* 列表区 */
    s_list = lv_obj_create(scr);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, lv_pct(100), 600 - HEADER_H - TOOLBAR_H);
    lv_obj_set_pos(s_list, 0, HEADER_H + TOOLBAR_H);
    lv_obj_set_style_pad_left(s_list, 24, 0);
    lv_obj_set_style_pad_right(s_list, 24, 0);
    lv_obj_set_style_pad_top(s_list, 12, 0);
    lv_obj_set_style_pad_bottom(s_list, 12, 0);
    lv_obj_set_style_pad_row(s_list, 6, 0);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);

    files_rebuild();

    return scr;
}
