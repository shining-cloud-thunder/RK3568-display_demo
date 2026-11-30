/**
 * @file music_page_event.c
 * @brief 音乐页事件：播放控制、歌单重建、进度/音量滑条与状态刷新
 */

#include "../include/music_page.h"
#include "../include/music_service.h"
#include "../include/lyrics.h"
#include "../include/ui_fonts.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define COLOR_MUTED 0x8d939b
#define COLOR_DIM   0x6c727a
#define COLOR_ERROR 0xe74c3c
#define ROW_ACTIVE_BG 0x2b1a1c

static void refresh_ui(void);
static void sync_lyrics(const music_snapshot_t *snap);
static void update_tab_ui(void);

static music_page_ui_t s_ui;
static lv_timer_t *s_timer;

static int s_lyrics_tab = 1;          /* 0 歌词，1 播放列表（默认） */
static lyrics_t s_lyr;
static int s_lyr_track = -2;
static int s_lyr_index = -2;
static int s_slot_line[MUSIC_LYRIC_LINES];
static music_snapshot_t s_last_snap;

/* 歌词滚动动画 */
static int s_lyr_start;          /* 当前窗口第一行 */
static int s_animating;

static void scroll_anim_exec(void *var, int32_t v);
static void scroll_anim_ready(lv_anim_t *a);
static void render_lyrics(int index);

static bool s_dragging;
static bool s_vol_dragging;

/* 触摸屏/连点会产生多次 CLICKED，播放暂停和选歌加防抖，避免来回切歌或反复 pause */
static uint32_t s_last_play_tick;
static uint32_t s_last_row_tick;

static int s_last_list_version = -1;
static int s_last_duration_version = -1;
static int s_last_current = -2;
static int s_last_duration = -1;

static int s_row_count;
static lv_obj_t *s_row_obj[MUSIC_MAX_TRACKS];
static lv_obj_t *s_row_idx[MUSIC_MAX_TRACKS];
static lv_obj_t *s_row_dur[MUSIC_MAX_TRACKS];

/* ------------------------------ 小工具 ------------------------------ */

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static void format_time(char *buf, size_t size, int sec)
{
    if(sec < 0) {
        sec = 0;
    }

    if(sec >= 3600) {
        snprintf(buf, size, "%d:%02d:%02d", sec / 3600, (sec % 3600) / 60, sec % 60);
    }
    else {
        snprintf(buf, size, "%02d:%02d", sec / 60, sec % 60);
    }
}

/*
 * 动态歌名/歌手可能包含字库没有的字，直接显示会出现空白。
 * 这里按 UTF-8 逐字检查，缺字用 '?' 代替。
 */
static void set_text_filtered(lv_obj_t *label, const char *text)
{
    if(text == NULL) {
        text = "";
    }

    const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
    if(font == NULL) {
        font = &SourceHanSansCN_Medium_16;
    }

    char out[640];
    size_t out_len = 0;
    const unsigned char *p = (const unsigned char *)text;

    while(*p != '\0' && out_len + 4 < sizeof(out)) {
        uint32_t cp;
        int len;

        if(p[0] < 0x80) {
            cp = p[0];
            len = 1;
        }
        else if((p[0] & 0xE0) == 0xC0) {
            cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            len = 2;
        }
        else if((p[0] & 0xF0) == 0xE0) {
            cp = ((uint32_t)(p[0] & 0x0F) << 12) |
                 ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            len = 3;
        }
        else if((p[0] & 0xF8) == 0xF0) {
            cp = ((uint32_t)(p[0] & 0x07) << 18) |
                 ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            len = 4;
        }
        else {
            cp = '?';
            len = 1;
        }

        if(cp < 32) {
            out[out_len++] = ' ';
        }
        else {
            lv_font_glyph_dsc_t dsc;
            if(lv_font_get_glyph_dsc(font, &dsc, cp, 0)) {
                memcpy(out + out_len, p, (size_t)len);
                out_len += (size_t)len;
            }
            else {
                out[out_len++] = '?';
            }
        }

        p += len;
    }

    out[out_len] = '\0';
    lv_label_set_text(label, out);
}

/* ------------------------------ 歌单 ------------------------------ */

static void row_clicked_cb(lv_event_t *e)
{
    uint32_t now = lv_tick_get();
    if(now - s_last_row_tick < 500) {
        return;
    }
    s_last_row_tick = now;

    int index = (int)(intptr_t)lv_event_get_user_data(e);
    music_service_play_index(index);
    refresh_ui();
}

static lv_obj_t *create_row(int index, const music_track_t *track, bool active,
                            const music_snapshot_t *snap)
{
    lv_obj_t *row = lv_obj_create(s_ui.list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 600, 56);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(ROW_ACTIVE_BG), 0);
    lv_obj_set_style_bg_opa(row, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, active ? 3 : 0, 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(s_ui.accent), 0);
    /* 按下时给整行一个反馈，明确整行都是可点击的 */
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_add_event_cb(row, row_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);

    /* 左侧统一显示播放符号，作为“点这一行可播放”的可见标志 */
    lv_obj_t *idx = make_label(row, LV_SYMBOL_PLAY,
                               &lv_font_montserrat_14, active ? s_ui.accent : COLOR_MUTED);
    lv_obj_set_width(idx, 28);
    lv_obj_set_style_text_align(idx, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *info = lv_obj_create(row);
    lv_obj_remove_style_all(info);
    lv_obj_set_size(info, 0, 44);
    lv_obj_set_flex_grow(info, 1);
    lv_obj_clear_flag(info, LV_OBJ_FLAG_SCROLLABLE);
    /*
     * 基础 lv_obj 默认可点击，会挡住整行的 CLICKED 事件，
     * 这里必须清掉，让点歌名/歌手也能落到 row 上。
     */
    lv_obj_clear_flag(info, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(info, 0, 0);

    lv_obj_t *title = make_label(info, "", &SourceHanSansCN_Medium_16, 0xffffff);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    set_text_filtered(title, track->title);

    lv_obj_t *artist = make_label(info, "", &SourceHanSansCN_Medium_16, COLOR_MUTED);
    lv_obj_set_width(artist, LV_PCT(100));
    lv_label_set_long_mode(artist, LV_LABEL_LONG_DOT);
    set_text_filtered(artist, track->artist);

    char dur_text[16];
    int dur_sec = track->duration_sec;
    if(active && snap->duration_sec > 0) {
        dur_sec = snap->duration_sec;
    }

    if(dur_sec > 0) {
        format_time(dur_text, sizeof(dur_text), dur_sec);
    }
    else {
        snprintf(dur_text, sizeof(dur_text), "--:--");
    }

    lv_obj_t *dur = make_label(row, dur_text, &SourceHanSansCN_Medium_14, COLOR_DIM);
    lv_obj_set_width(dur, 52);
    lv_obj_set_style_text_align(dur, LV_TEXT_ALIGN_RIGHT, 0);

    s_row_obj[index] = row;
    s_row_idx[index] = idx;
    s_row_dur[index] = dur;

    return row;
}

static void rebuild_list(const music_snapshot_t *snap)
{
    lv_obj_clean(s_ui.list);

    memset(s_row_obj, 0, sizeof(s_row_obj));
    memset(s_row_idx, 0, sizeof(s_row_idx));
    memset(s_row_dur, 0, sizeof(s_row_dur));
    s_row_count = 0;

    lv_obj_t *active_row = NULL;

    for(int i = 0; i < snap->track_count && i < MUSIC_MAX_TRACKS; i++) {
        music_track_t track;
        if(!music_service_get_track(i, &track)) {
            break;
        }

        bool active = (i == snap->current);
        lv_obj_t *row = create_row(i, &track, active, snap);
        if(active) {
            active_row = row;
        }
        s_row_count++;
    }

    char count_text[32];
    snprintf(count_text, sizeof(count_text), "%d 首", snap->track_count);
    lv_label_set_text(s_ui.list_count, count_text);

    if(snap->track_count == 0 && !snap->scanning) {
        lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_update_layout(s_ui.list);
    if(active_row != NULL) {
        lv_obj_scroll_to_view(active_row, LV_ANIM_OFF);
    }
}

static void update_active_rows(const music_snapshot_t *snap)
{
    for(int i = 0; i < s_row_count; i++) {
        lv_obj_t *row = s_row_obj[i];
        if(row == NULL) {
            continue;
        }

        bool active = (i == snap->current);
        lv_obj_set_style_bg_opa(row, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, active ? 3 : 0, 0);

        if(s_row_idx[i] != NULL) {
            lv_label_set_text(s_row_idx[i], LV_SYMBOL_PLAY);
            lv_obj_set_style_text_color(s_row_idx[i],
                                        lv_color_hex(active ? s_ui.accent : COLOR_MUTED), 0);
        }
    }

    if(snap->current >= 0 && snap->current < s_row_count && s_row_obj[snap->current] != NULL) {
        lv_obj_scroll_to_view(s_row_obj[snap->current], LV_ANIM_OFF);
    }
}

/* ------------------------------ 状态刷新 ------------------------------ */

static void update_ui(const music_snapshot_t *snap)
{
    char buf[64];

    /* 播放器信息 */
    if(snap->current >= 0 && snap->current < snap->track_count) {
        music_track_t track;
        if(music_service_get_track(snap->current, &track)) {
            set_text_filtered(s_ui.title, track.title);
            set_text_filtered(s_ui.artist, track.artist);
        }
    }
    else {
        lv_label_set_text(s_ui.title, "未选择歌曲");
        lv_label_set_text(s_ui.artist, "从右侧列表选择歌曲");
    }

    format_time(buf, sizeof(buf), snap->position_sec);
    lv_label_set_text(s_ui.time_cur, buf);

    if(snap->duration_sec > 0) {
        format_time(buf, sizeof(buf), snap->duration_sec);
        lv_label_set_text(s_ui.time_total, buf);
    }
    else {
        lv_label_set_text(s_ui.time_total, "--:--");
    }

    if(!s_dragging) {
        int value = 0;
        if(snap->duration_sec > 0) {
            value = snap->position_sec * 1000 / snap->duration_sec;
            if(value < 0) {
                value = 0;
            }
            if(value > 1000) {
                value = 1000;
            }
        }
        lv_slider_set_value(s_ui.progress, value, LV_ANIM_OFF);
    }

    /* 播放/暂停图标 */
    if(snap->state == MUSIC_STATE_PLAYING || snap->state == MUSIC_STATE_LOADING) {
        lv_label_set_text(s_ui.play_icon, LV_SYMBOL_PAUSE);
    }
    else {
        lv_label_set_text(s_ui.play_icon, LV_SYMBOL_PLAY);
    }

    /* 循环/随机状态 */
    bool repeat_on = (snap->repeat != MUSIC_REPEAT_OFF);
    lv_obj_t *repeat_icon = lv_obj_get_child(s_ui.repeat_btn, 0);
    if(repeat_icon != NULL) {
        lv_obj_set_style_text_color(repeat_icon, lv_color_hex(repeat_on ? s_ui.accent : COLOR_MUTED), 0);
    }
    if(snap->repeat == MUSIC_REPEAT_ONE) {
        lv_obj_clear_flag(s_ui.repeat_badge, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ui.repeat_badge, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_t *shuffle_icon = lv_obj_get_child(s_ui.shuffle_btn, 0);
    if(shuffle_icon != NULL) {
        lv_obj_set_style_text_color(shuffle_icon,
                                    lv_color_hex(snap->shuffle ? s_ui.accent : COLOR_MUTED), 0);
    }

    /* 音量 */
    if(!s_vol_dragging) {
        lv_slider_set_value(s_ui.volume_slider, snap->volume, LV_ANIM_OFF);
    }
    snprintf(buf, sizeof(buf), "%d%%", snap->volume);
    lv_label_set_text(s_ui.volume_label, buf);

    if(snap->volume <= 0) {
        lv_label_set_text(s_ui.volume_icon, LV_SYMBOL_MUTE);
    }
    else if(snap->volume < 50) {
        lv_label_set_text(s_ui.volume_icon, LV_SYMBOL_VOLUME_MID);
    }
    else {
        lv_label_set_text(s_ui.volume_icon, LV_SYMBOL_VOLUME_MAX);
    }

    /* 状态提示 */
    const char *status = "";
    uint32_t status_color = COLOR_MUTED;
    char scan_status[96];

    if(snap->error[0] != '\0') {
        status = snap->error;
        status_color = COLOR_ERROR;
    }
    else if(snap->scanning) {
        snprintf(scan_status, sizeof(scan_status), "正在扫描 %s…", MUSIC_DIR);
        status = scan_status;
    }
    else if(snap->state == MUSIC_STATE_LOADING) {
        status = "正在载入…";
    }

    lv_label_set_text(s_ui.status_label, status);
    lv_obj_set_style_text_color(s_ui.status_label, lv_color_hex(status_color), 0);

    /* 扫描按钮 */
    lv_label_set_text(s_ui.scan_label, snap->scanning ? "扫描中" : "扫描");

    /* 列表计数 / 空状态 */
    if(snap->scanning && snap->track_count == 0) {
        lv_label_set_text(s_ui.list_count, "扫描中…");
    }
    else {
        snprintf(buf, sizeof(buf), "%d 首", snap->track_count);
        lv_label_set_text(s_ui.list_count, buf);
    }

    if(snap->track_count == 0 && !snap->scanning) {
        lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
    }

    /* 底部提示：循环模式 + 随机 + 目录 */
    const char *mode = "列表循环";
    if(snap->repeat == MUSIC_REPEAT_OFF) {
        mode = "顺序播放";
    }
    else if(snap->repeat == MUSIC_REPEAT_ONE) {
        mode = "单曲循环";
    }

    if(snap->shuffle) {
        snprintf(buf, sizeof(buf), "%s · 随机 · %s", mode, MUSIC_DIR);
    }
    else {
        snprintf(buf, sizeof(buf), "%s · %s", mode, MUSIC_DIR);
    }
    lv_label_set_text(s_ui.hint_label, buf);

    /* 扫描线程逐首补全时长：只更新行内时长，不重建列表 */
    if(snap->duration_version != s_last_duration_version) {
        for(int i = 0; i < s_row_count; i++) {
            if(i == snap->current && snap->duration_sec > 0) {
                continue;
            }
            if(s_row_dur[i] == NULL) {
                continue;
            }

            music_track_t track;
            if(!music_service_get_track(i, &track)) {
                continue;
            }

            char dur_text[16];
            if(track.duration_sec > 0) {
                format_time(dur_text, sizeof(dur_text), track.duration_sec);
            }
            else {
                snprintf(dur_text, sizeof(dur_text), "--:--");
            }
            lv_label_set_text(s_row_dur[i], dur_text);
        }
        s_last_duration_version = snap->duration_version;
    }

    /* 当前行时长第一次拿到后补上 */
    if(snap->current >= 0 && snap->current < s_row_count && snap->duration_sec > 0 &&
       snap->duration_sec != s_last_duration && s_row_dur[snap->current] != NULL) {
        format_time(buf, sizeof(buf), snap->duration_sec);
        lv_label_set_text(s_row_dur[snap->current], buf);
    }
    s_last_duration = snap->duration_sec;
}

/* ------------------------------ 歌词 ------------------------------ */

static void lyric_empty_text(int track_index)
{
    if(track_index < 0) {
        lv_label_set_text(s_ui.lyrics_empty, "选择歌曲后显示歌词");
        lv_label_set_text(s_ui.lyrics_empty_sub, "");
    } else if(s_lyr.bad_encoding) {
        lv_label_set_text(s_ui.lyrics_empty, "歌词编码不是 UTF-8");
        lv_label_set_text(s_ui.lyrics_empty_sub, "另存为 UTF-8 后重新进入音乐页");
    } else {
        lv_label_set_text(s_ui.lyrics_empty, "暂无歌词");
        lv_label_set_text(s_ui.lyrics_empty_sub, "把同名 .lrc 放到 user_mp3 目录");
    }
}

static void render_lyrics_at(int index)
{
    int start = 0;

    for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
        lv_obj_set_y(s_ui.lyric_lines[i], i * 42);
    }

    if(s_lyr.count <= 0) {
        s_lyr_start = 0;
        lyric_empty_text(s_lyr_track);
        lv_obj_clear_flag(s_ui.lyrics_empty, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.lyrics_empty_sub, LV_OBJ_FLAG_HIDDEN);
        for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
            lv_label_set_text(s_ui.lyric_lines[i], "");
            s_slot_line[i] = -1;
        }
        lv_obj_add_flag(s_ui.lyric_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_obj_add_flag(s_ui.lyrics_empty, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ui.lyrics_empty_sub, LV_OBJ_FLAG_HIDDEN);

    /* 静态歌词：只平铺前 9 行，不高亮 */
    if(!s_lyr.synced) {
        s_lyr_start = 0;
        for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
            if(i < s_lyr.count) {
                lv_label_set_text(s_ui.lyric_lines[i], s_lyr.text[i]);
            } else {
                lv_label_set_text(s_ui.lyric_lines[i], "");
            }
            lv_obj_set_style_text_color(s_ui.lyric_lines[i], lv_color_hex(COLOR_MUTED), 0);
            lv_obj_set_style_text_opa(s_ui.lyric_lines[i], LV_OPA_COVER, 0);
            s_slot_line[i] = -1;
        }
        lv_obj_add_flag(s_ui.lyric_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    if(index >= 0) {
        start = index - 3;
        if(start < 0) {
            start = 0;
        }
        if(s_lyr.count > MUSIC_LYRIC_LINES && start > s_lyr.count - MUSIC_LYRIC_LINES) {
            start = s_lyr.count - MUSIC_LYRIC_LINES;
        }
    }

    for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
        int line = start + i;

        if(line < s_lyr.count) {
            lv_label_set_text(s_ui.lyric_lines[i], s_lyr.text[line]);
            s_slot_line[i] = line;

            if(line == index) {
                lv_obj_set_style_text_color(s_ui.lyric_lines[i], lv_color_white(), 0);
                lv_obj_set_style_text_opa(s_ui.lyric_lines[i], LV_OPA_COVER, 0);
            } else if(line < index) {
                lv_obj_set_style_text_color(s_ui.lyric_lines[i], lv_color_hex(COLOR_DIM), 0);
                lv_obj_set_style_text_opa(s_ui.lyric_lines[i], LV_OPA_80, 0);
            } else {
                lv_obj_set_style_text_color(s_ui.lyric_lines[i], lv_color_hex(COLOR_MUTED), 0);
                lv_obj_set_style_text_opa(s_ui.lyric_lines[i], LV_OPA_COVER, 0);
            }
        } else {
            lv_label_set_text(s_ui.lyric_lines[i], "");
            s_slot_line[i] = -1;
        }
    }

    if(index >= 0 && index - start >= 0 && index - start < MUSIC_LYRIC_LINES) {
        int slot = index - start;
        lv_obj_set_pos(s_ui.lyric_bar, 4, slot * 42 + 9);
        lv_obj_clear_flag(s_ui.lyric_bar, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.lyric_bar, LV_OBJ_FLAG_HIDDEN);
    }

    s_lyr_start = start;
}

/* 向上滚动一行：先整体上移 42px，结束后换文本并复位 */
static void scroll_anim_exec(void *var, int32_t v)
{
    (void)var;

    for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
        lv_obj_set_y(s_ui.lyric_lines[i], i * 42 - v);
    }
}

static void scroll_anim_ready(lv_anim_t *a)
{
    (void)a;
    s_animating = 0;
    /* 直接按最新行固化窗口，不能再走 render_lyrics，否则会再次触发动画 */
    render_lyrics_at(s_lyr_index);
}

static void render_lyrics(int index)
{
    int start = 0;

    if(s_lyr.synced && s_lyr.count > 0 && index >= 0) {
        start = index - 3;
        if(start < 0) {
            start = 0;
        }
        if(s_lyr.count > MUSIC_LYRIC_LINES && start > s_lyr.count - MUSIC_LYRIC_LINES) {
            start = s_lyr.count - MUSIC_LYRIC_LINES;
        }
    }

    if(s_animating) {
        if(s_lyr.synced && index >= 0 && start == s_lyr_start + 1) {
            return;   /* 已经在滚向下一行，等它滚完 */
        }
        lv_anim_del(NULL, scroll_anim_exec);
        s_animating = 0;
    }

    if(s_lyr.synced && s_lyr.count > 0 && index >= 0 && start == s_lyr_start + 1 &&
       !lv_obj_has_flag(s_ui.lyrics_box, LV_OBJ_FLAG_HIDDEN)) {
        lv_anim_t a;

        s_animating = 1;

        lv_anim_init(&a);
        lv_anim_set_var(&a, NULL);
        lv_anim_set_values(&a, 0, 42);
        lv_anim_set_time(&a, 260);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_exec_cb(&a, scroll_anim_exec);
        lv_anim_set_ready_cb(&a, scroll_anim_ready);
        lv_anim_start(&a);
        return;
    }

    render_lyrics_at(index);
}

static void stop_lyrics_anim(void)
{
    if(!s_animating) {
        return;
    }

    lv_anim_del(NULL, scroll_anim_exec);
    s_animating = 0;
}

static void reload_lyrics(int track_index, int position_ms)
{
    int idx;

    stop_lyrics_anim();
    s_lyr_start = 0;
    memset(&s_lyr, 0, sizeof(s_lyr));

    if(track_index >= 0) {
        music_track_t track;
        if(music_service_get_track(track_index, &track)) {
            lyrics_load_for_audio(&s_lyr, track.path);
        }
    }

    idx = lyrics_index_at(&s_lyr, position_ms);
    s_lyr_index = idx;
    render_lyrics(idx);
}

static void sync_lyrics(const music_snapshot_t *snap)
{
    if(snap->current != s_lyr_track) {
        s_lyr_track = snap->current;
        reload_lyrics(snap->current, snap->position_ms);
        return;
    }

    if(s_lyr.synced && s_lyr.count > 0) {
        int idx = lyrics_index_at(&s_lyr, snap->position_ms);
        if(idx != s_lyr_index) {
            s_lyr_index = idx;
            render_lyrics(idx);
        }
    }
}

static void update_tab_ui(void)
{
    int lyr = (s_lyrics_tab == 0);

    lv_label_set_text(s_ui.tab_hint, lyr ? "点击歌词可跳转" : "点击歌曲播放");

    lv_obj_set_style_text_color(s_ui.tab_lyrics,
                                lv_color_hex(lyr ? 0xffffff : COLOR_MUTED), 0);
    lv_obj_set_style_bg_color(s_ui.tab_lyrics, lv_color_hex(s_ui.accent), 0);
    lv_obj_set_style_bg_opa(s_ui.tab_lyrics, lyr ? LV_OPA_20 : LV_OPA_TRANSP, 0);

    lv_obj_set_style_text_color(s_ui.tab_list,
                                lv_color_hex(lyr ? COLOR_MUTED : 0xffffff), 0);
    lv_obj_set_style_bg_color(s_ui.tab_list, lv_color_hex(s_ui.accent), 0);
    lv_obj_set_style_bg_opa(s_ui.tab_list, lyr ? LV_OPA_TRANSP : LV_OPA_20, 0);

    if(lyr) {
        lv_obj_add_flag(s_ui.list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.lyrics_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.lyrics_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ui.list, LV_OBJ_FLAG_HIDDEN);
        if(s_last_snap.track_count == 0 && !s_last_snap.scanning) {
            lv_obj_clear_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_ui.empty_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void tab_lyrics_cb(lv_event_t *e)
{
    (void)e;
    s_lyrics_tab = 0;
    update_tab_ui();
}

static void tab_list_cb(lv_event_t *e)
{
    (void)e;
    s_lyrics_tab = 1;
    update_tab_ui();
}

static void lyric_clicked_cb(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    int line;

    if(slot < 0 || slot >= MUSIC_LYRIC_LINES) {
        return;
    }

    line = s_slot_line[slot];
    if(!s_lyr.synced || line < 0 || line >= s_lyr.count) {
        return;
    }

    music_service_seek(s_lyr.time_ms[line] / 1000);
    s_lyr_index = -2;
}

static void refresh_ui(void)
{
    music_snapshot_t snap;
    if(!music_service_get_snapshot(&snap)) {
        return;
    }

    s_last_snap = snap;

    if(snap.list_version != s_last_list_version) {
        rebuild_list(&snap);
        s_last_list_version = snap.list_version;
        s_last_current = snap.current;
        s_last_duration = -1;
        s_last_duration_version = snap.duration_version;
    }
    else if(snap.current != s_last_current) {
        update_active_rows(&snap);
        s_last_current = snap.current;
        s_last_duration = -1;
    }

    update_ui(&snap);
    sync_lyrics(&snap);
}

/* ------------------------------ 事件回调 ------------------------------ */

static void back_cb(lv_event_t *e)
{
    (void)e;
    music_service_stop();
    home_screen_close_app(s_ui.screen);
}

static void scan_cb(lv_event_t *e)
{
    (void)e;
    music_service_scan();
    refresh_ui();
}

static void play_cb(lv_event_t *e)
{
    (void)e;

    /*
     * 暂停/继续防抖：触摸屏可能在同一位置连续产生 CLICKED，
     * 之前会在一两秒内发出几十条 pause，听感就是顿一下又继续。
     */
    uint32_t now = lv_tick_get();
    if(now - s_last_play_tick < 1000) {
        return;
    }
    s_last_play_tick = now;

    music_service_play_pause();
    refresh_ui();
}

static void prev_cb(lv_event_t *e)
{
    (void)e;
    music_service_prev();
    refresh_ui();
}

static void next_cb(lv_event_t *e)
{
    (void)e;
    music_service_next();
    refresh_ui();
}

static void stop_cb(lv_event_t *e)
{
    (void)e;
    /* 停止键直接结束 mplayer，保证一定能停下来 */
    music_service_stop();
    refresh_ui();
}

static void repeat_cb(lv_event_t *e)
{
    (void)e;
    music_service_cycle_repeat();
    refresh_ui();
}

static void shuffle_cb(lv_event_t *e)
{
    (void)e;
    music_service_toggle_shuffle();
    refresh_ui();
}

static void progress_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if(code == LV_EVENT_PRESSED) {
        s_dragging = true;
        return;
    }

    if(code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if(s_dragging) {
            s_dragging = false;

            music_snapshot_t snap;
            if(music_service_get_snapshot(&snap) && snap.duration_sec > 0) {
                int value = (int)lv_slider_get_value(s_ui.progress);
                if(value < 0) {
                    value = 0;
                }
                if(value > 1000) {
                    value = 1000;
                }
                music_service_seek(value * snap.duration_sec / 1000);
            }
            refresh_ui();
        }
        return;
    }

    if(code == LV_EVENT_VALUE_CHANGED && s_dragging) {
        music_snapshot_t snap;
        if(music_service_get_snapshot(&snap) && snap.duration_sec > 0) {
            int value = (int)lv_slider_get_value(s_ui.progress);
            if(value < 0) {
                value = 0;
            }
            if(value > 1000) {
                value = 1000;
            }

            char buf[16];
            format_time(buf, sizeof(buf), value * snap.duration_sec / 1000);
            lv_label_set_text(s_ui.time_cur, buf);
        }
    }
}

static void volume_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if(code == LV_EVENT_PRESSED) {
        s_vol_dragging = true;
        return;
    }

    if(code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_vol_dragging = false;
        refresh_ui();
        return;
    }

    if(code == LV_EVENT_VALUE_CHANGED) {
        int value = (int)lv_slider_get_value(s_ui.volume_slider);
        music_service_set_volume(value);

        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", value);
        lv_label_set_text(s_ui.volume_label, buf);
    }
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    music_service_poll();
    refresh_ui();
}

static void page_deleted_cb(lv_event_t *e)
{
    (void)e;

    if(s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }

    stop_lyrics_anim();

    /* 离开页面立即停止播放并回收 mplayer 进程 */
    music_service_shutdown();

    memset(&s_ui, 0, sizeof(s_ui));
    memset(s_row_obj, 0, sizeof(s_row_obj));
    memset(s_row_idx, 0, sizeof(s_row_idx));
    memset(s_row_dur, 0, sizeof(s_row_dur));

    s_row_count = 0;
    s_dragging = false;
    s_vol_dragging = false;
    s_last_play_tick = 0;
    s_last_row_tick = 0;
    s_last_list_version = -1;
    s_last_duration_version = -1;
    s_last_current = -2;
    s_last_duration = -1;
    s_lyrics_tab = 1;
    s_lyr_track = -2;
    s_lyr_index = -2;
    memset(&s_lyr, 0, sizeof(s_lyr));
    memset(s_slot_line, 0xff, sizeof(s_slot_line));
    memset(&s_last_snap, 0, sizeof(s_last_snap));
}

/* ------------------------------ 初始化 ------------------------------ */

void music_page_event_init(const music_page_ui_t *ui)
{
    s_ui = *ui;

    s_dragging = false;
    s_vol_dragging = false;
    s_last_play_tick = 0;
    s_last_row_tick = 0;
    s_last_list_version = -1;
    s_last_duration_version = -1;
    s_last_current = -2;
    s_last_duration = -1;
    s_row_count = 0;
    s_lyrics_tab = 1;
    s_lyr_track = -2;
    s_lyr_index = -2;
    memset(&s_lyr, 0, sizeof(s_lyr));
    memset(s_slot_line, 0xff, sizeof(s_slot_line));
    memset(&s_last_snap, 0, sizeof(s_last_snap));

    memset(s_row_obj, 0, sizeof(s_row_obj));
    memset(s_row_idx, 0, sizeof(s_row_idx));
    memset(s_row_dur, 0, sizeof(s_row_dur));

    for(int i = 0; i < MUSIC_LYRIC_LINES; i++) {
        lv_obj_add_event_cb(s_ui.lyric_lines[i], lyric_clicked_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)i);
    }
    lv_obj_add_event_cb(s_ui.tab_lyrics, tab_lyrics_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.tab_list, tab_list_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.back_btn, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.scan_btn, scan_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.play_btn, play_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.prev_btn, prev_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.next_btn, next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.stop_btn, stop_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.repeat_btn, repeat_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_ui.shuffle_btn, shuffle_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_ui.progress, progress_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(s_ui.volume_slider, volume_cb, LV_EVENT_ALL, NULL);

    lv_obj_add_event_cb(s_ui.screen, page_deleted_cb, LV_EVENT_DELETE, NULL);

    music_service_init();
    update_tab_ui();
    refresh_ui();

    s_timer = lv_timer_create(timer_cb, 400, NULL);
}
