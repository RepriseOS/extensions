/* SPDX-License-Identifier: GPL-3.0-only */
#include "reader.h"
#include "recap.h"

int reader_open(struct reader *r, rv_extension_handle self, int buffered, char *detail)
{
    int rc = rv_file_open(self, "/iPod_Control/iTunes/iTunesDB", RV_FILE_READ, &r->file);
    if (rc != RV_OK) {
        r->file = NULL;
        rv_format(detail, DETAIL_BYTES, "Open failed (%d)", rc);
        return 0;
    }
    r->self = self;
    r->detail = detail;
    r->buffered = buffered;
    uint32_t length = 0;
    rc = rv_file_size(self, r->file, &length);
    if (rc != RV_OK) {
        rv_format(detail, DETAIL_BYTES, "Size failed (%d)", rc);
        return 0;
    }
    r->length = length;
    return 1;
}

void reader_close(struct reader *r)
{
    if (r->file)
        rv_file_close(r->self, r->file);
    r->file = NULL;
}

/* As in Folder Sync, consume successful partial reads and retry a failed
 * scan on a fresh handle with sub-sector reads to bypass read-ahead. */
static int fill(struct reader *r, unsigned base, uint8_t *dest, unsigned bytes)
{
    unsigned next = r->base + r->valid;
    r->valid = 0;
    if (base != next) {
        int rc = rv_file_seek(r->self, r->file, base);
        if (rc != RV_OK) {
            rv_format(r->detail, DETAIL_BYTES, "Seek %u (%d)", base, rc);
            return 0;
        }
    }

    unsigned done = 0;
    while (done < bytes) {
        unsigned want = bytes - done;
        if (r->buffered && want > RETRY_BYTES)
            want = RETRY_BYTES;
        /* A partial transfer can leave the next destination misaligned. */
        unsigned tail = done % ALIGNMENT;
        if (tail && want > ALIGNMENT - tail)
            want = ALIGNMENT - tail;
        uint32_t got = 0;
        int rc = rv_file_read(r->self, r->file, dest + done, want, &got);
        if (rc != RV_OK || !got || got > want) {
            rv_format(r->detail, DETAIL_BYTES, "Read %u (%d, %u/%u)", base + done, rc,
                      (unsigned)got, want);
            return 0;
        }
        done += got;
    }
    r->base = base;
    r->valid = bytes;
    return 1;
}

/* A pointer expires on the next access. */
const uint8_t *window_at(struct reader *r, unsigned pos, unsigned n, unsigned end)
{
    if (*r->detail || end > r->length || pos > end || n > end - pos || n > WINDOW)
        return NULL;
    uintptr_t mask = ALIGNMENT - 1;
    uint8_t *data = (uint8_t *)(((uintptr_t)r->storage + mask) & ~mask);
    if (pos < r->base || pos + n > r->base + r->valid) {
        unsigned base = pos - pos % READ_BLOCK;
        if (pos - base + n > WINDOW)
            base = pos;
        unsigned len = r->length - base;
        if (!fill(r, base, data, len > WINDOW ? WINDOW : len))
            return NULL;
    }
    return data + (pos - r->base);
}
