/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_RECORDS_H
#define FOLDER_SYNC_LIBSYNC_RECORDS_H

#include "../libsync.h"
#include "../covers.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M4V_TYPE 0x4d345620u /* 'M4V ', the TV episodes under /TV Shows */
#define MT_TVSHOW 0x40       /* mhit media type */
#define MAXFILES 32768
#define MAX_DB_SIZE (128u << 20)
#define MAXDE 16384 /* entries on the scan stack: one folder and its ancestors */
#define FCHUNK 512
#define MAXDEPTH 32
#define PATHMAX 1024
#define TAGLIM (1 << 20) /* maximum scratch for individual tag blocks */
#define MHIT_DEFLEN 0x270

/* Only this marker paired with an import root authorizes changes to a track.
 * It holds "RFS1", the version, the flags, the Sound Check value read from the file
 * and the stamp of the cover. Versions before 6 and videos have a time for that value. */
#define LS_MARK 0x258
#define LS_VER 6
#define LS_F_FNTITLE 1 /* title taken from the file name */
#define LS_F_NOALBUM 2
#define LS_F_NOARTIST 4
#define LS_F_NO_COVER 8
#define LS_F_ART_CHECKED 16 /* retry misses cached by the old tag reader once */
#define LS_F_TRACK_ART 32   /* cover selected per track, not inherited from a sibling */
#define LS_F_EMBEDDED 64

struct sha1 {
    uint32_t context[0x60 / 4]; /* Sha1_Init sets it up */
};

struct h58_ctx {
    uint8_t k[64];
    struct sha1 s;
};

struct section {
    uint32_t type;
    uint32_t offset;
    uint32_t hl; /* Header bytes */
    uint32_t body;
    uint32_t bl;   /* Body bytes */
    uint32_t list; /* List header bytes */
    uint32_t count;
};

struct imported {
    uint64_t samples;
    uint32_t type;
    uint32_t bytes;
    uint32_t mtime;
    uint32_t art;
    uint32_t art_size;
    uint32_t stamp;
    uint16_t flags;
    uint8_t rebuild;
    uint8_t art_changed;
    const char *path;
};

struct track {
    uint8_t *h;
    const uint8_t *m;      /* String records */
    const uint8_t *counts; /* Pending play history */
    struct imported *info;
    uint32_t hl;     /* Header bytes */
    uint32_t ml;     /* Metadata bytes */
    uint32_t offset; /* Tagged record offset */
    uint32_t id;     /* Track ID */
    uint32_t album;
    uint8_t dbid[8]; /* Persistent ID */
    uint8_t used;    /* Matched or protected */
    uint8_t ours;
    uint8_t in_playlists;
    uint8_t deferred : 1;        /* Retain until retry */
    uint8_t own_sound_check : 1; /* Its Sound Check value is the one we wrote */
};

_Static_assert(sizeof(struct track) <= 64, "ls_qsort element size");

/* What the sort indexes read of a track. rank_keys() turns each text field into its
 * place among the texts of all tracks and the letter of its jump table entry. */
struct key {
    union {
        const uint8_t *s[6]; /* Field values */
        uintptr_t letter[6];
    };

    union {
        struct {
            uint32_t n[6]; /* Field lengths */
            uint32_t cd;   /* Disc number */
            uint32_t tn;   /* Track number */
        };

        uint32_t rank[8]; /* Six places, cd and tn */
    };
};

struct album {
    int next;
    const uint8_t *p;
    uint32_t offset; /* Source offset */
    uint32_t len;
    uint32_t id;         /* Album ID */
    const uint8_t *k[2]; /* Album and artist keys */
    uint32_t kn[2];      /* Key lengths */
};

struct media_file {
    const char *path; /* Volume path */
    uint32_t size;
    uint32_t mtime;
    int old; /* Previous row index, -1 for new files, -2 for unmarked matches */
    int renamed;
    int video;
    int ord; /* One-based folder position */
    struct cover *cover;
    struct track *row; /* Output record */
};

typedef struct ls_dirent de_t;

struct file_chunk {
    struct file_chunk *next;
    int n;
    struct media_file e[FCHUNK];
};

/* Offsets below 128 MiB belong to iTunesDB. The high bit selects staged rows. */
#define STAGED_ROW 0x80000000u

struct unreadable {
    struct unreadable *next;
    int units;      /* Key length */
    uint16_t key[]; /* Normalized path */
};

struct path_index {
    int *table;
    uint32_t mask;
    uint16_t *key;
    uint16_t *other;
    const struct track *tracks;
};

enum {
    O_MEASURE = 0,
    O_HASH = 1,
    O_WRITE = 2,
};

struct fixup {
    uint32_t off;
    uint32_t val;
};

struct playlist_item {
    uint32_t id; /* Track ID */
    uint32_t pos;
    uint32_t len;
    uint32_t iid; /* Item ID */
};

struct playlist {
    uint32_t pos;
    uint32_t len;
    uint32_t hl; /* Header bytes */
    uint32_t metadata;
    uint32_t items;
    uint8_t header[40];
};

/* Separate tags let us protect playlists if one of the two roots is unreadable.
 * The timestamp field holds a change stamp. "#" lines are skipped ("#PLAYLIST:name" sets the
 * name). Paths may start with /<HDD0> and may use backslashes. Tracks are matched by location. */
#define PL_TAG 0x52465331u
#define PL_MUSIC 0x52465332u
#define MAXPL 4096
#define PLBUF 8192
#define PL_ITEMS 32768

struct playlist_source {
    const char *path;
    const char *name;
    int nameln;
    uint32_t mtime; /* Change stamp */
    uint32_t size;  /* File bytes or member count */
    uint64_t id;
    uint8_t existing;
    uint8_t seen;
    uint8_t deferred; /* Keep prior record */
    uint8_t fallback;
    uint32_t member_count;
    uint32_t previous; /* Prior offset */
    int ntix;          /* Resolved track count */
    uint32_t *tix;     /* Track indexes */
    const char **members;
};

struct playlist_reader {
    struct path_index *idx;
    uint32_t *items;
    int count;
    int legacy;
    size_t dirlen;
    char line[PATHMAX];
    char converted[PATHMAX];
    char path[PATHMAX];
    char title[256];
    uint8_t bytes[PLBUF];
};

struct aid_map {
    uint32_t id; /* Album ID */
    int idx;
};

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_RECORDS_H */
