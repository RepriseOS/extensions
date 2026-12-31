/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_AUDIO_INTERNAL_H
#define FOLDER_SYNC_LIBSYNC_AUDIO_INTERNAL_H

#include "../internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UTF-8 strings occupy the tail of the tag buffer. */
#define AT_POOL_CAP 16384u
#define AT_RAW_CAP (ls_state.tagbuf_cap - AT_POOL_CAP)
#define AT_POOL_BASE AT_RAW_CAP

int tag_index(const uint8_t *key, int length);
int gain_index(const uint8_t *key, int length);

/* audio/tags.c */
void at_pool_reset(void);
uint16_t at_be16(const uint8_t *p);
uint32_t at_be32(const uint8_t *p);
uint64_t at_be64(const uint8_t *p);
uint32_t at_syncsafe(const uint8_t *p);
void at_set_utf8(struct tags *t, int idx, const uint8_t *s, uint32_t n);
void at_set_latin1(struct tags *t, int idx, const uint8_t *s, uint32_t n);
void at_set_utf16(struct tags *t, int idx, const uint8_t *s, uint32_t n, int be);
void at_set_num_pair(struct tags *t, int idx, uint32_t a, uint32_t b);
int at_parse_hex(const uint8_t **text, const uint8_t *end, uint64_t *value);
void finish_tags(int fd);

/* audio/id3.c */
const char *at_id3v1_genre(uint32_t g);
void at_parse_id3v2_buf(const uint8_t *buf, uint32_t len, uint8_t ver, uint8_t flags, struct tags *t);
void read_mp3_tags(int fd, uint32_t length, uint8_t ver, uint8_t flags, struct tags *tags);

/* audio/mp4.c */
int read_mp4_audio(const char *path, struct audio_info *ai, struct tags *t);

/* audio/mp3.c */
int read_mp3_audio(const char *path, struct audio_info *ai, struct tags *t);

/* audio/pcm.c */
int read_wav_audio(const char *path, struct audio_info *ai, struct tags *t);
int read_aiff_audio(const char *path, struct audio_info *ai, struct tags *t);

/* audio/flac.c */
int read_flac(const char *path, uint32_t *sr, uint64_t *ns, struct tags *t);

int probe_audio(const char *path, uint32_t *sr, uint64_t *frames);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_AUDIO_INTERNAL_H */
