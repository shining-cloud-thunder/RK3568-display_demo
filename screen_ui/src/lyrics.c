/**
 * @file lyrics.c
 * @brief LRC 歌词解析实现
 *
 * 解析规则：
 *   - 支持 [mm:ss.xx] / [mm:ss.xxx] / [mm:ss:xx]，一行可带多个时间戳；
 *   - 支持 [offset:+300] / [offset:-200]（毫秒）；
 *   - [ti:]/[ar:]/[al:]/[by:] 等元数据直接忽略；
 *   - 没有时间戳的行只有在整首都没有时间轴时才保留（静态歌词）。
 */

#include "../include/lyrics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LRC_FILE_MAX (64 * 1024)
#define LRC_MAX_TAGS 8

/* 把 UTF-8 文本安全截断到 cap-1 字节，避免切在半个汉字上 */
static void copy_utf8_trunc(char *dst, size_t cap, const char *src)
{
    size_t n;

    if(dst == NULL || cap == 0) {
        return;
    }
    if(src == NULL) {
        dst[0] = '\0';
        return;
    }

    n = strlen(src);
    if(n >= cap) {
        n = cap - 1;
        while(n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }

    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* 粗校验 UTF-8：只接受合法序列，非法字节直接判定编码不对 */
static int utf8_ok(const unsigned char *s, size_t n)
{
    size_t i = 0;

    while(i < n) {
        unsigned char c = s[i];
        int len;
        int k;

        if(c < 0x80) {
            len = 1;
        } else if((c & 0xE0) == 0xC0) {
            len = 2;
        } else if((c & 0xF0) == 0xE0) {
            len = 3;
        } else if((c & 0xF8) == 0xF0) {
            len = 4;
        } else {
            return 0;
        }

        if(i + (size_t)len > n) {
            return 0;
        }
        for(k = 1; k < len; k++) {
            if((s[i + (size_t)k] & 0xC0) != 0x80) {
                return 0;
            }
        }
        i += (size_t)len;
    }

    return 1;
}

/* 解析一个时间标签，如 00:12.34 / 1:02.5 / 00:12:34（后两位为百分秒） */
static int parse_time_tag(const char *tag, int *ms)
{
    int m = 0;
    int s = 0;
    int frac = 0;

    if(sscanf(tag, "%d:%d.%d", &m, &s, &frac) == 3) {
        const char *dot = strchr(tag, '.');
        int digits = 0;
        int scale = 1;

        if(dot != NULL) {
            const char *p = dot + 1;
            while(*p >= '0' && *p <= '9') {
                digits++;
                p++;
            }
        }
        if(digits <= 0 || digits > 3) {
            digits = 3;
        }
        if(digits == 1) {
            scale = 100;
        } else if(digits == 2) {
            scale = 10;
        }

        *ms = (m * 60 + s) * 1000 + frac * scale;
        return 1;
    }

    if(sscanf(tag, "%d:%d:%d", &m, &s, &frac) == 3) {
        *ms = (m * 60 + s) * 1000 + frac * 10;
        return 1;
    }

    return 0;
}

static int append_line(lyrics_t *lyr, int time_ms, const char *text)
{
    if(lyr->count >= LYRICS_MAX_LINES) {
        return 0;
    }

    lyr->time_ms[lyr->count] = time_ms;
    copy_utf8_trunc(lyr->text[lyr->count], LYRICS_TEXT_MAX, text);
    lyr->count++;
    return 1;
}

static void parse_line(lyrics_t *lyr, const char *line)
{
    int  times[LRC_MAX_TAGS];
    int  ntimes = 0;
    const char *p = line;
    char text[LYRICS_TEXT_MAX];

    while(*p == '[') {
        const char *end = strchr(p, ']');
        char        tag[48];

        if(end == NULL) {
            break;
        }
        if((size_t)(end - p - 1) < sizeof(tag)) {
            size_t len = (size_t)(end - p - 1);
            memcpy(tag, p + 1, len);
            tag[len] = '\0';
        } else {
            tag[0] = '\0';
        }

        if(strncmp(tag, "offset:", 7) == 0) {
            lyr->offset_ms = atoi(tag + 7);
        } else {
            int ms = 0;
            if(parse_time_tag(tag, &ms) && ntimes < LRC_MAX_TAGS) {
                times[ntimes++] = ms;
            }
        }
        p = end + 1;
    }

    while(*p == ' ' || *p == '\t') {
        p++;
    }

    copy_utf8_trunc(text, sizeof(text), p);

    {
        size_t n = strlen(text);
        while(n > 0 && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r')) {
            text[--n] = '\0';
        }
        if(n == 0) {
            return;
        }
    }

    if(ntimes == 0) {
        /* 先按静态歌词存，最后如果发现时间轴会统一丢弃 */
        append_line(lyr, -1, text);
        return;
    }

    for(int i = 0; i < ntimes; i++) {
        if(!append_line(lyr, times[i], text)) {
            break;
        }
    }
}

static void sort_by_time(lyrics_t *lyr)
{
    for(int i = 1; i < lyr->count; i++) {
        int  key_time = lyr->time_ms[i];
        char key_text[LYRICS_TEXT_MAX];
        int  j = i - 1;

        memcpy(key_text, lyr->text[i], LYRICS_TEXT_MAX);

        while(j >= 0 && lyr->time_ms[j] > key_time) {
            lyr->time_ms[j + 1] = lyr->time_ms[j];
            memcpy(lyr->text[j + 1], lyr->text[j], LYRICS_TEXT_MAX);
            j--;
        }

        lyr->time_ms[j + 1] = key_time;
        memcpy(lyr->text[j + 1], key_text, LYRICS_TEXT_MAX);
    }
}

/* 有时间轴时丢掉所有静态行；没时间轴时全部保留 */
static void compact_lines(lyrics_t *lyr)
{
    int timed = 0;

    for(int i = 0; i < lyr->count; i++) {
        if(lyr->time_ms[i] >= 0) {
            timed++;
        }
    }

    if(timed == 0) {
        lyr->synced = 0;
        return;
    }

    lyr->synced = 1;

    {
        int out = 0;
        for(int i = 0; i < lyr->count; i++) {
            if(lyr->time_ms[i] < 0) {
                continue;
            }
            if(out != i) {
                lyr->time_ms[out] = lyr->time_ms[i];
                memcpy(lyr->text[out], lyr->text[i], LYRICS_TEXT_MAX);
            }
            out++;
        }
        lyr->count = out;
    }

    sort_by_time(lyr);

    for(int i = 0; i < lyr->count; i++) {
        int t = lyr->time_ms[i] + lyr->offset_ms;
        if(t < 0) {
            t = 0;
        }
        lyr->time_ms[i] = t;
    }
}

static void build_lrc_path(char *dst, size_t cap, const char *audio_path)
{
    size_t len;
    size_t i;
    size_t dot = (size_t)-1;

    if(dst == NULL || cap == 0) {
        return;
    }
    dst[0] = '\0';
    if(audio_path == NULL) {
        return;
    }

    len = strlen(audio_path);
    if(len >= cap) {
        len = cap - 1;
    }

    for(i = 0; i < len; i++) {
        if(audio_path[i] == '/') {
            dot = (size_t)-1;
        } else if(audio_path[i] == '.') {
            dot = i;
        }
    }

    if(dot == (size_t)-1 || dot == 0) {
        dot = len;
    }

    if(dot + 5 > cap) {
        return;
    }

    memcpy(dst, audio_path, dot);
    memcpy(dst + dot, ".lrc", 5);
}

int lyrics_load_for_audio(lyrics_t *lyr, const char *audio_path)
{
    char  path[512];
    FILE *fp;
    char *buf;
    long  size;
    char *p;
    char *line;

    if(lyr == NULL) {
        return 0;
    }
    memset(lyr, 0, sizeof(*lyr));

    build_lrc_path(path, sizeof(path), audio_path);
    if(path[0] == '\0') {
        return 0;
    }

    fp = fopen(path, "rb");
    if(fp == NULL) {
        return 0;
    }

    if(fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    size = ftell(fp);
    if(size <= 0 || size > LRC_FILE_MAX) {
        fclose(fp);
        return 0;
    }
    rewind(fp);

    buf = (char *)malloc((size_t)size + 1);
    if(buf == NULL) {
        fclose(fp);
        return 0;
    }

    size = (long)fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    if(size <= 0) {
        free(buf);
        return 0;
    }
    buf[size] = '\0';

    p = buf;
    if((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
       (unsigned char)p[2] == 0xBF) {
        p += 3;
    }

    if(!utf8_ok((const unsigned char *)p, strlen(p))) {
        lyr->bad_encoding = 1;
        free(buf);
        return 0;
    }

    line = p;
    while(*line != '\0') {
        char *nl = strchr(line, '\n');

        if(nl != NULL) {
            *nl = '\0';
        }

        parse_line(lyr, line);

        if(nl == NULL) {
            break;
        }
        line = nl + 1;
    }

    free(buf);

    compact_lines(lyr);

    return lyr->count > 0;
}

int lyrics_index_at(const lyrics_t *lyr, int position_ms)
{
    int lo;
    int hi;
    int ans;

    if(lyr == NULL || lyr->count <= 0 || !lyr->synced) {
        return -1;
    }
    if(position_ms < lyr->time_ms[0]) {
        return -1;
    }

    lo = 0;
    hi = lyr->count - 1;
    ans = 0;

    while(lo <= hi) {
        int mid = (lo + hi) / 2;
        if(lyr->time_ms[mid] <= position_ms) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }

    return ans;
}
