/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* A FLAC PICTURE block stores MIME and description lengths in big endian. */
static uint32_t picture_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void flac_picture(int fd, long offset, long bytes)
{
    uint8_t header[8];
    uint32_t mime;
    long pos;
    uint32_t desc;
    uint32_t length;

    if (bytes < 32 || ls_read(fd, header, 8) != 8) {
        return;
    }
    if (ls_state.picture_size && picture_word(header) != 3) {
        return;
    }

    mime = picture_word(header + 4);
    if (mime > (uint32_t)bytes - 32) {
        return;
    }

    pos = offset + 8 + mime;
    if (ls_seek(fd, pos) != pos || ls_read(fd, header, 4) != 4) {
        return;
    }

    desc = picture_word(header);
    if (desc > (uint32_t)bytes - 32 - mime) {
        return;
    }

    pos += 20 + desc;
    if (ls_seek(fd, pos) != pos || ls_read(fd, header, 4) != 4) {
        return;
    }

    length = picture_word(header);
    if (length && length <= (uint32_t)bytes - 32 - mime - desc) {
        ls_state.picture_offset = pos + 4;
        ls_state.picture_size = length;
    }
}

static int read_streaminfo(int fd, uint32_t *sr, uint64_t *ns)
{
    uint8_t si[18];
    uint64_t x = 0;

    if (ls_read(fd, si, sizeof(si)) != sizeof(si)) {
        return 0;
    }

    for (size_t i = 10; i < sizeof(si); ++i) {
        x = x << 8 | si[i];
    }

    *sr = (uint32_t)(x >> 44);
    *ns = x & ((1ULL << 36) - 1);
    return 1;
}

/* Borrow the first value for a recognized key from the tag buffer. */
static void select_flac_tag(struct tags *t, const uint8_t *data, int length)
{
    int key = 0;
    int field;

    while (key < length && data[key] != '=') {
        ++key;
    }

    field = tag_index(data, key);
    if (field < 0 || t->v[field] != NULL) {
        return;
    }
    if (key < length) {
        ++key;
    }

    t->v[field] = data + key;
    t->n[field] = length - key;
}

static void read_flac_comments(struct tags *t, const uint8_t *data, uint32_t size)
{
    uint32_t vendor, count;

    if (size < 8) {
        return;
    }

    vendor = read_le32(data);
    if (vendor > size - 8) {
        return;
    }

    count = read_le32(data + 4 + vendor);
    data += 8 + vendor;
    size -= 8 + vendor;

    while (count-- && size >= 4) {
        uint32_t length = read_le32(data);
        data += 4;
        size -= 4;
        if (length > size) {
            length = size;
        }
        select_flac_tag(t, data, (int)length);
        data += length;
        size -= length;
    }
}

int read_flac(const char *path, uint32_t *sr, uint64_t *ns, struct tags *t)
{
    uint8_t h[4];
    long lim, p = 4;
    int got = 0, vc = 0, fd = open_media(path);

    memset(t, 0, sizeof(*t));
    if (fd < 0) {
        return -1;
    }

    lim = ls_fsize(fd);
    if (ls_read(fd, h, 4) != 4) {
        ls_close(fd);
        return -1;
    }
    if (!memcmp(h, "ID3", 3)) {
        uint8_t id3[6];
        uint32_t length;

        if (ls_read(fd, id3, 6) != 6) {
            ls_close(fd);
            return -1;
        }

        length = 0;
        for (int i = 2; i < 6; ++i) {
            length = (length << 7) | (id3[i] & 127);
        }
        p = 10 + length + ((id3[1] & 16) ? 10 : 0);
        if (ls_seek(fd, p) != p || ls_read(fd, h, 4) != 4) {
            ls_close(fd);
            return -1;
        }

        p += 4;
    }
    if (memcmp(h, "fLaC", 4)) {
        ls_close(fd);
        return -1;
    }

    for (unsigned block = 0; block < 4096 && p <= lim - 4; ++block) {
        long l;

        if (ls_seek(fd, p) != p || ls_read(fd, h, 4) != 4) {
            break;
        }

        l = (long)h[1] << 16 | h[2] << 8 | h[3];
        if (l > lim - p - 4) {
            break;
        }
        if ((h[0] & 0x7f) == 0) {
            if (l >= 18 && read_streaminfo(fd, sr, ns)) {
                got = 1;
            }
        } else if ((h[0] & 0x7f) == 6) {
            flac_picture(fd, p + 4, l);
        } else if ((h[0] & 0x7f) == 4 && !vc && l >= 8 && l <= (long)ls_state.tagbuf_cap) {
            /* Only the first comment block is read. */
            vc = 1;
            if (ls_read(fd, ls_state.tagbuf, l) == l) {
                read_flac_comments(t, ls_state.tagbuf, (uint32_t)l);
            }
        }
        p += 4 + l;
        if (h[0] & 0x80) {
            break;
        }
    }

    finish_tags(fd);
    return got && *sr ? 0 : -1;
}
