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
    T_TRACK_GAIN,  /* ReplayGain */
    T_R128_GAIN,   /* Opus */
    T_ITUNES_NORM, /* Sound Check values from iTunes */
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
#define FT_OPUS 0x4f505553u /* 'OPUS' */
#define FT_WAV 0x57415620u  /* 'WAV ' */
#define FT_AIFF 0x41494646u /* 'AIFF' */

struct audio_info {
    uint32_t sr;            /* Sample rate in Hz */
    uint64_t ns;            /* Sample frames without the encoder's padding, 0 for an MP3 without a count */
    uint64_t v4_ns;         /* The count marker version 4 stored for this file */
    uint32_t start_padding; /* Samples the encoder put before the song */
    uint32_t end_padding;   /* Samples it put after the song */
    uint32_t gapless_bytes; /* MP3: from the Xing frame to the eighth-last frame */
    uint32_t ms;            /* Duration in ms */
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
uint32_t sound_check(const struct tags *t, int opus);
int same_samples(const struct audio_info *ai, uint64_t stored);
int same_length(const struct audio_info *ai, const uint8_t *header);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_AUDIO_AUDIO_H */
