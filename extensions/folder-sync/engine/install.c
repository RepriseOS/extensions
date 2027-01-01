// SPDX-License-Identifier: GPL-3.0-only
#include "install.h"
#include "osos-2.0.5.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

static int has(uint32_t present, enum library_file file)
{
    return present >> file & 1;
}

static int drop(const struct library_folder *f, uint32_t present, enum library_file file)
{
    return has(present, file) ? f->remove(f->handle, file) : 0;
}

/* The order of library_install makes every stop clear. While iTunesDB is
 * missing, the old library is in FILE_OLD. Once it is there again, it holds
 * the plays of FILE_PENDING. */
enum recovery library_recover(const struct library_folder *f)
{
    uint32_t present;
    if (f->list(f->handle, &present)) {
        return RECOVER_FAILED;
    }
    int plays = has(present, FILE_PLAYS), pending = has(present, FILE_PENDING), back = 0;
    if (!has(present, FILE_LIBRARY)) {
        if ((plays && pending) || (!has(present, FILE_OLD) && (plays || pending))) {
            return RECOVER_CONFLICT;
        }
        /* The plays first: with the library in place they would be done. */
        if (pending && f->rename(f->handle, FILE_PENDING, FILE_PLAYS)) {
            return RECOVER_FAILED;
        }
        back = has(present, FILE_OLD);
        if (back && f->rename(f->handle, FILE_OLD, FILE_LIBRARY)) {
            return RECOVER_FAILED;
        }
    } else if (pending && f->remove(f->handle, FILE_PENDING)) {
        return RECOVER_FAILED;
    }
    if (drop(f, present, FILE_NEW) | drop(f, present, FILE_ROWS)) {
        return RECOVER_FAILED;
    }
    return back || has(present, FILE_LIBRARY) ? RECOVERED : RECOVERED_NEW;
}

int library_install(const struct library_folder *f)
{
    uint32_t present;
    if (f->list(f->handle, &present) || !has(present, FILE_NEW) || has(present, FILE_PENDING)) {
        return 1;
    }
    int library = has(present, FILE_LIBRARY), plays = has(present, FILE_PLAYS);
    if (library && (drop(f, present, FILE_OLD) || f->rename(f->handle, FILE_LIBRARY, FILE_OLD))) {
        return 1;
    }
    if (!plays || !f->rename(f->handle, FILE_PLAYS, FILE_PENDING)) {
        if (!f->rename(f->handle, FILE_NEW, FILE_LIBRARY)) {
            /* A later import removes it when this fails. */
            if (plays) {
                f->remove(f->handle, FILE_PENDING);
            }
            return 0;
        }
        if (plays && f->rename(f->handle, FILE_PENDING, FILE_PLAYS)) {
            return 1; /* library_recover needs FILE_OLD to put both back */
        }
    }
    if (library) {
        f->rename(f->handle, FILE_OLD, FILE_LIBRARY);
    }
    return 1;
}

/* ---- Signing ---- */

enum { SIGNATURE = 0x58, SIGNED_HEAD = 0x6c, DIGEST = 20, BLOCK = 64 };

/* These fields count as zero. */
static const struct {
    uint8_t at, bytes;
} unsigned_fields[] = {{0x18, 8}, {0x32, 20}, {SIGNATURE, DIGEST}};

/* The signature is an HMAC-SHA-1. pad: 0x36 for the inner hash, 0x5c for the
 * outer one. NULL without memory. */
static void *hash_begin(const unsigned char key[DIGEST], unsigned char pad)
{
    void *hash = NULL;
    unsigned char block[BLOCK];
    for (int i = 0; i < BLOCK; i++) {
        block[i] = (i < DIGEST ? key[i] : 0) ^ pad;
    }
    if (Sha1HwStream_Create(&hash)) {
        return NULL;
    }
    if (Sha1HwStream_Update(hash, block, BLOCK)) {
        Sha1HwStream_Finish(hash, block);
        return NULL;
    }
    return hash;
}

/* digest: of the file, when the result is COMPLETE. */
static enum result read_back(const struct source *in, uint32_t want, void *hash, unsigned char digest[DIGEST],
                             unsigned char *buffer, uint32_t bytes)
{
    enum result result = COMPLETE;
    uint32_t sum = 1;
    for (uint32_t at = 0, n; at < in->size && result == COMPLETE; at += n) {
        n = in->size - at < bytes ? in->size - at : bytes;
        if (in->read(in->handle, at, buffer, n)) {
            result = IO_ERROR;
            break;
        }
        sum = record_sum(sum, buffer, n);
        for (unsigned i = 0; !at && i < sizeof unsigned_fields / sizeof *unsigned_fields; i++) {
            memset(buffer + unsigned_fields[i].at, 0, unsigned_fields[i].bytes);
        }
        if (Sha1HwStream_Update(hash, buffer, n)) {
            result = IO_ERROR;
        }
    }
    /* This also frees it. */
    if (Sha1HwStream_Finish(hash, digest)) {
        return IO_ERROR;
    }
    return result == COMPLETE && sum != want ? INVALID : result;
}

enum result library_sign(const struct file_out *out, const struct source *in, uint32_t sum,
                         const unsigned char device_id[8], unsigned char *buffer, uint32_t bytes)
{
    unsigned char id[8], key[DIGEST], digest[DIGEST];
    enum result result = INVALID;
    if (in->size < 244 || bytes < 512) {
        return INVALID;
    }
    /* The key comes from the ID with its most significant byte first. */
    for (int i = 0; i < 8; i++) {
        id[i] = device_id[7 - i];
    }
    if (ITunesDB_DeriveHashKey(id, key)) {
        return IO_ERROR;
    }
    /* The second try tells a bad read from a bad file. */
    for (int tries = 0; tries < 2 && result != COMPLETE; tries++) {
        void *hash = hash_begin(key, 0x36);
        if (!hash) {
            return IO_ERROR;
        }
        result = read_back(in, sum, hash, digest, buffer, bytes);
    }
    if (result != COMPLETE) {
        return result;
    }
    void *outer = hash_begin(key, 0x5c);
    if (!outer) {
        return IO_ERROR;
    }
    int failed = Sha1HwStream_Update(outer, digest, DIGEST);
    if (Sha1HwStream_Finish(outer, digest) || failed || out->write(out->handle, SIGNATURE, digest, DIGEST) ||
        in->read(in->handle, 0, buffer, SIGNED_HEAD)) {
        return IO_ERROR;
    }
    return memcmp(buffer + SIGNATURE, digest, DIGEST) ? INVALID : COMPLETE;
}

/* ---- Play Counts ---- */

enum result plays_open(struct play_file *p, uint32_t songs)
{
    p->file.error = INVALID;
    const unsigned char *head = record_view(&p->file, 0, 16, p->file.file.size);
    if (!head || memcmp(head, "mhdp", 4)) {
        return p->file.error;
    }
    p->at = word(head + 4);
    p->each = word(head + 8);
    p->count = word(head + 12);
    uint32_t size = p->file.file.size;
    if (p->at < 16 || p->at > size || p->each < 16 || p->each > 256 || p->count > songs ||
        p->count > (size - p->at) / p->each) {
        return INVALID;
    }
    return COMPLETE;
}

int plays_read(struct play_file *p, uint32_t song, struct plays *out)
{
    if (song >= p->count) {
        return 0;
    }
    const unsigned char *b = record_view(&p->file, p->at + song * p->each, p->each, p->file.file.size);
    if (!b) {
        return -1;
    }
    *out = (struct plays){
        .count = word(b), .last = word(b + 4), .bookmark = word(b + 8), .rating = word(b + 12)};
    if (p->each >= 28) {
        out->skips = word(b + 20);
        out->last_skip = word(b + 24);
    }
    return 1;
}
