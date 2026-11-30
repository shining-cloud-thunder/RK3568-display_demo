/**
 * @file lyrics.h
 * @brief LRC 歌词解析：加载同名 .lrc、按时间查找当前行
 *
 * 只读取与音频同目录、同名的 .lrc（UTF-8），不依赖任何第三方库。
 */

#ifndef LYRICS_H
#define LYRICS_H

#ifdef __cplusplus
extern "C" {
#endif

#define LYRICS_MAX_LINES 200
#define LYRICS_TEXT_MAX  96

typedef struct {
    int  time_ms[LYRICS_MAX_LINES];
    char text[LYRICS_MAX_LINES][LYRICS_TEXT_MAX];
    int  count;          /* 有效行数 */
    int  offset_ms;      /* [offset:] 全局偏移 */
    int  synced;         /* 1 有时间轴，0 纯文本 */
    int  bad_encoding;   /* 1 表示文件不是合法 UTF-8 */
} lyrics_t;

/**
 * 根据音频路径加载同名 .lrc。
 * 成功（至少一行歌词）返回 1；没有文件或没有可用歌词返回 0。
 */
int lyrics_load_for_audio(lyrics_t *lyr, const char *audio_path);

/**
 * 返回 position_ms 对应的歌词行号；早于第一行或无时间轴返回 -1。
 */
int lyrics_index_at(const lyrics_t *lyr, int position_ms);

#ifdef __cplusplus
}
#endif

#endif /* LYRICS_H */
