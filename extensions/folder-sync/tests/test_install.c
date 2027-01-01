// SPDX-License-Identifier: GPL-3.0-only
/* Every state of the library folder, with every step failing or the power
 * going at it. Then the signature against a known one. */
#include "install.h"
#include "osos-2.0.5.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NONE, OLD, NEW, OLDER, PLAYS, JUNK };

struct model {
    int files[LIBRARY_FILES], steps, fail, cut;
};

static int step(struct model *m)
{
    m->steps++;
    return m->steps == m->fail || (m->cut && m->steps >= m->cut);
}

static int list(void *h, uint32_t *present)
{
    struct model *m = h;
    *present = 0;
    for (int i = 0; i < LIBRARY_FILES; i++) {
        *present |= (uint32_t)(m->files[i] != NONE) << i;
    }
    return step(m);
}

static int move(void *h, enum library_file from, enum library_file to)
{
    struct model *m = h;
    if (step(m)) {
        return 1;
    }
    assert(m->files[from] && !m->files[to]);
    m->files[to] = m->files[from];
    m->files[from] = NONE;
    return 0;
}

static int delete(void *h, enum library_file file)
{
    struct model *m = h;
    if (step(m)) {
        return 1;
    }
    assert(m->files[file]);
    m->files[file] = NONE;
    return 0;
}

static void settle(struct model *m)
{
    m->fail = m->cut = 0;
}

/* The old library with its plays, or the new one that took them. */
static void check(const struct model *m, int library, int plays)
{
    if (m->files[FILE_LIBRARY] == NEW) {
        assert(!m->files[FILE_PLAYS] && !m->files[FILE_PENDING]);
    } else {
        assert(m->files[FILE_LIBRARY] == library && m->files[FILE_PLAYS] == plays);
    }
    assert(!m->files[FILE_PENDING] && !m->files[FILE_NEW] && !m->files[FILE_ROWS]);
}

static int installs(void)
{
    int runs = 0;
    for (int state = 0; state < 6; state++) {
        int library = state % 3 ? OLD : NONE, plays = library && state > 2 ? PLAYS : NONE;
        for (int kind = 0; kind < 2; kind++) {
            for (int at = 1, done = 0; !done; at++, runs++) {
                struct model m = {.files = {library, NEW, state % 3 == 2 ? OLDER : NONE, plays}};
                struct library_folder f = {&m, list, move, delete};
                *(kind ? &m.cut : &m.fail) = at;
                int failed = library_install(&f);
                done = m.steps < at;
                assert(failed || m.files[FILE_LIBRARY] == NEW);
                if (!kind && failed && library) {
                    assert(m.files[FILE_LIBRARY] == OLD && m.files[FILE_PLAYS] == plays);
                }
                settle(&m);
                /* The power goes during the recovery as well. */
                for (int again = 1; again < 8; again++) {
                    struct model n = m;
                    n.steps = 0;
                    n.cut = again;
                    f.handle = &n;
                    library_recover(&f);
                    settle(&n);
                    enum recovery r = library_recover(&f);
                    assert(r == (n.files[FILE_LIBRARY] ? RECOVERED : RECOVERED_NEW));
                    check(&n, library, plays);
                }
            }
        }
    }
    return runs;
}

static void states(void)
{
    for (int bits = 0; bits < 1 << LIBRARY_FILES; bits++) {
        struct model m = {0}, before;
        for (int i = 0; i < LIBRARY_FILES; i++) {
            m.files[i] = bits >> i & 1 ? 10 + i : NONE;
        }
        before = m;
        struct library_folder f = {&m, list, move, delete};
        enum recovery r = library_recover(&f);
        assert(r != RECOVER_FAILED);
        if (r == RECOVER_CONFLICT) {
            assert(!memcmp(m.files, before.files, sizeof m.files));
        } else if (before.files[FILE_LIBRARY]) {
            assert(m.files[FILE_LIBRARY] == 10 + FILE_LIBRARY &&
                   m.files[FILE_PLAYS] == before.files[FILE_PLAYS]);
        } else {
            assert(m.files[FILE_LIBRARY] == before.files[FILE_OLD]);
        }
    }
}

/* The firmware's part, with a made-up key. */
static int streams, stream_fail;

int ITunesDB_DeriveHashKey(const uint8_t *id, uint8_t *key)
{
    for (int i = 0; i < 20; i++) {
        key[i] = (uint8_t)(id[i % 8] * 11 + i);
    }
    return stream_fail && !--stream_fail;
}

int Sha1HwStream_Create(void **out)
{
    if (stream_fail && !--stream_fail) {
        return -1;
    }
    streams++;
    *out = malloc(0x60);
    assert(*out);
    Sha1_Init(*out);
    return 0;
}

int Sha1HwStream_Update(void *stream, const void *data, uint32_t bytes)
{
    Sha1_Update(stream, data, bytes);
    return stream_fail && !--stream_fail;
}

int Sha1HwStream_Finish(void *stream, uint8_t *digest)
{
    Sha1_Final(digest, stream);
    free(stream);
    streams--;
    return stream_fail && !--stream_fail;
}

struct disk {
    unsigned char data[5000];
    int reads, bad, writes;
};

static int read_disk(void *h, uint32_t at, void *out, uint32_t n)
{
    struct disk *d = h;
    memcpy(out, d->data + at, n);
    if (++d->reads <= d->bad) {
        ((unsigned char *)out)[n - 1] ^= 1;
    }
    return 0;
}

static int write_disk(void *h, uint32_t at, const void *data, uint32_t n)
{
    struct disk *d = h;
    d->writes++;
    memcpy(d->data + at, data, n);
    return 0;
}

static void signatures(void)
{
    static const unsigned char id[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char first[20] = {0}, buffer[600];
    for (int room = 512; room <= 600; room += 44) {
        for (int bad = 0; bad < 14; bad += 13) {
            struct disk d = {.bad = bad};
            for (unsigned i = 0; i < sizeof d.data; i++) {
                d.data[i] = (unsigned char)(i * 7 + i / 256);
            }
            struct file_out out = {&d, write_disk};
            struct source in = {&d, sizeof d.data, read_disk};
            uint32_t sum = record_sum(1, d.data, sizeof d.data);
            enum result r = library_sign(&out, &in, sum, id, buffer, (uint32_t)room);
            /* 13 bad reads reach into the second pass. */
            assert(r == (bad ? INVALID : COMPLETE));
            struct disk once = {.bad = 5};
            memcpy(once.data, d.data, sizeof d.data);
            memset(once.data + 0x58, 0, 20);
            out.handle = in.handle = &once;
            assert(library_sign(&out, &in, record_sum(1, once.data, sizeof once.data), id, buffer,
                                (uint32_t)room) == COMPLETE);
            if (r == COMPLETE) {
                assert(bad || !first[0] || !memcmp(first, d.data + 0x58, 20));
                memcpy(first, d.data + 0x58, 20);
            } else {
                assert(!d.writes);
            }
        }
    }
    for (int fail = 1, failed = 1; failed; fail++) {
        struct disk d = {0};
        struct file_out out = {&d, write_disk};
        struct source in = {&d, sizeof d.data, read_disk};
        stream_fail = fail;
        failed = library_sign(&out, &in, record_sum(1, d.data, sizeof d.data), id, buffer, sizeof buffer);
        /* A step that fails once is made up for by the second try. */
        failed |= !stream_fail;
        stream_fail = 0;
        assert(!streams);
    }
    for (int i = 0; i < 20; i++) {
        printf("%02x", first[i]);
    }
    printf("\n");
}

int main(void)
{
    signatures();
    states();
    printf("%d interrupted installs\n", installs());
}
