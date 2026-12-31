/* SPDX-License-Identifier: GPL-3.0-only */

/* Going on with a game after Quit. The arena between two ticks is the whole
 * game: Quit writes it to resume.bin, and the next start reads it back to the
 * same address.
 *
 * The arena holds addresses of the engine too, so the file begins with what
 * makes them right: the program's build id, the arena's address and size and
 * the cart's hash. A cart that used the library holds numbers of songs, so the
 * list of songs is compared too. A file that differs in one of them is dropped.
 *
 * Based on apps-ipod/games/arcade/shell_suspend.c of PodBox by Anthony
 * Fletcher, GNU General Public License, version 2 or later. */

#include "shell.h"

#include <string.h>

#define RESUME_FILE "resume.bin"
#define MAGIC 0x31534750u /* "PGS1" */

/* The linker's note: three words, the name "GNU" and the id, an MD5. */
struct build_note {
    uint32_t words[3];
    char name[4];
    uint8_t id[16];
};
extern const struct build_note __eapp_build_id;

struct head {
    uint32_t magic, size, hash, arena, library;
    uint8_t program[sizeof __eapp_build_id.id];
};

static int looked;

static uint32_t head_of(struct head *head)
{
    uint32_t size;
    const void *arena = arcade_snapshot(vm, &size);
    head->magic = MAGIC;
    head->size = size;
    head->hash = arcade_cart_hash(vm);
    head->arena = (uint32_t)(uintptr_t)arena;
    memcpy(head->program, __eapp_build_id.id, sizeof head->program);
    return size;
}

void resume_write(void)
{
    struct head head;
    if (!window_is_open() || !arcade_suspends(vm) || !arcade_between_calls(vm) ||
        arcade_owns_music(vm) || arcade_quit_asked(vm))
        return;
    uint32_t size = head_of(&head);
    head.library = music_library(0);
    struct eapp_file *file = eapp_data_open(RESUME_FILE, EAPP_FILE_WRITE);
    if (!file)
        return;
    /* The SDK drops a file with a write that failed. */
    if (eapp_file_write(file, &head, sizeof head) == (int)sizeof head)
        window_write(file, size);
    eapp_file_close(file);
}

enum resumed resume_read(const struct arcade_host *host)
{
    struct head head, want;
    enum resumed result = RESUME_NONE;
    /* Once in a start: a file that cannot be deleted is not read again. */
    if (looked++ || !window_is_open())
        return RESUME_NONE;
    struct eapp_file *file = eapp_data_open(RESUME_FILE, EAPP_FILE_READ);
    if (!file)
        return RESUME_NONE;
    uint32_t size = head_of(&want);
    int whole = eapp_file_read(file, &head, sizeof head) == (int)sizeof head;
    want.library = whole && head.library ? music_library(1) : 0;
    if (whole && !memcmp(&head, &want, sizeof head) && eapp_file_size(file) == sizeof head + size) {
        void *arena = vm;
        result = RESUME_SPOILT;
        if (window_read(file, size) && arcade_resume(arena, size, host))
            result = RESUME_READY;
    }
    eapp_file_close(file);
    /* Gone before the game runs: one that crashes is tried once. */
    if (eapp_data_delete(RESUME_FILE) != 0 && result == RESUME_READY)
        result = RESUME_SPOILT;
    return result;
}
