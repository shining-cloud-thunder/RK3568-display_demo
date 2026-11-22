/**
 * @file files_page_event.c
 * @brief 文件管理页事件：路径状态、目录扫描、行点击、顶部提示
 */

#include "../include/files_page.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define FILES_START_PATH "/"
#define MAX_ENTRIES 256
#define ENTRY_NAME_LEN 256

typedef struct {
    char name[ENTRY_NAME_LEN];
    bool is_dir;
} dir_entry_t;

static files_page_ui_t s_ui;

static char s_path[PATH_MAX];
static dir_entry_t s_entries[MAX_ENTRIES];

static lv_obj_t *s_toast = NULL;
static lv_timer_t *s_toast_timer = NULL;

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

/* ------------------------------ 底部提示 ------------------------------ */

static void toast_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_toast_timer = NULL;

    if(s_toast != NULL) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }
}

static void show_toast(const char *text)
{
    if(s_toast != NULL) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }
    if(s_toast_timer != NULL) {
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

static void add_row(const dir_entry_t *entry)
{
    static char full[PATH_MAX];
    join_path(full, sizeof(full), s_path, entry->name);

    long long size_bytes = -1;
    if(!entry->is_dir) {
        struct stat st;
        if(stat(full, &st) == 0) {
            size_bytes = (long long)st.st_size;
        }
    }

    lv_obj_t *row = files_page_ui_add_row(s_ui.list, entry->name, entry->is_dir, size_bytes);
    if(row == NULL) {
        return;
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
    lv_obj_clean(s_ui.list);
    lv_label_set_text(s_ui.path_label, s_path);

    /* 根目录没有上一级 */
    if(strcmp(s_path, "/") == 0) {
        lv_obj_add_state(s_ui.up_btn, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_ui.up_btn, LV_STATE_DISABLED);
    }

    DIR *dir = opendir(s_path);
    if(dir == NULL) {
        files_page_ui_add_message(s_ui.list, "Unable to open this folder");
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
        files_page_ui_add_message(s_ui.list, "Empty folder");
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
    home_screen_close_app((lv_obj_t *)lv_event_get_user_data(e));
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    if(s_toast != NULL) {
        lv_obj_del(s_toast);
        s_toast = NULL;
    }
}

/* ------------------------------ 初始化 ------------------------------ */

void files_page_event_init(const files_page_ui_t *ui)
{
    s_ui = *ui;

    snprintf(s_path, sizeof(s_path), "%s", FILES_START_PATH);

    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(s_ui.up_btn, up_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.back_btn, back_btn_cb, LV_EVENT_CLICKED, s_ui.screen);

    files_rebuild();
}
