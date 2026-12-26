/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_AUDIO_AUDIO_H
#define FOLDER_SYNC_LIBSYNC_AUDIO_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    T_TITLE,
    T_ARTIST,
    T_ALBUM,
    T_ALBUMARTIST,
    T_GENRE,
    T_TRACKNUMBER,
    T_TRACKTOTAL,
    T_DISCNUMBER,
    T_DATE,
    T_COMPOSER,
    NTAGS,
};

/* Per-file UTF-8 metadata. */
struct tags {
    const uint8_t *v[NTAGS]; /* Borrowed strings */
    int n[NTAGS];            /* Lengths in bytes */
};

#define FT_FLAC 0x464c4143u /* 'FLAC' */
#define FT_M4A 0x4d344120u  /* 'M4A ' */
#define FT_M4B 0x4d344220u  /* 'M4B ' */
#define FT_MP3 0x4d503320u  /* 'MP3 ' */
#define FT_WAV 0x57415620u  /* 'WAV ' */
#define FT_AIFF 0x41494646u /* 'AIFF' */

struct audio_info {
    uint32_t sr; /* Sample rate in Hz */
    uint64_t ns; /* Sample frames */
    uint32_t ms; /* Duration in ms */
    uint32_t kbps;
    uint32_t filetype;
    const char *kind;
    uint8_t vbr;
    uint8_t mpeg_type; /* MPEG classification */
    uint8_t is_flac;
    uint8_t is_audiobook;
};

int at_is_audio_ext(const char *n);
int read_audio(const char *path, struct audio_info *ai, struct tags *t, int artwork);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_AUDIO_AUDIO_H */
