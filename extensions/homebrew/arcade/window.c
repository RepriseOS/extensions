/* SPDX-License-Identifier: GPL-3.0-only */

/* The arena at one address. A kept game holds addresses inside its arena, and
 * the host gives a block at another address each time. The block's pages are
 * mapped at WINDOW, where the MMU has nothing mapped.
 *
 * The first-level entry of WINDOW in MMU_TRANSLATION_TABLE points at a table
 * of 4 KB pages. The heap is DRAM mapped at its own address, so the address of
 * a page of the block is its physical address. The data cache works by virtual
 * address: it is cleaned and emptied before the same bytes are used through
 * their other address.
 *
 * The host moves file data by physical address, so a buffer in the window is
 * never passed to it (store.c). */

#include "shell.h"

#include "osos-2.0.5.h"

#define WINDOW 0x18100000u
#define PAGE 4096u
#define PAGES 128u
#define SPARE 2u           /* the block's pages are not aligned: two are cut */
#define TABLE_ENTRIES 256u /* a table covers 1 MiB */
#define TABLE_ALIGN 1024u
#define SMALL_PAGE 0xffeu /* cached and buffered, readable and writable */
#define PAGE_TABLE 0x11u  /* a table of small pages, domain 0 */

static volatile uint32_t *const entry = (uint32_t *)MMU_TRANSLATION_TABLE + (WINDOW >> 20);
static uint32_t mapped; /* what *entry holds while the window is open */
static uint8_t *pages, *spare;
static uint32_t in_block; /* bytes of the window that lie in the block */

/* Writes the data cache back and empties it, then empties the TLB. */
static void clean(void)
{
    __asm__ volatile("1: mrc p15, 0, r15, c7, c14, 3\n"
                     "bne 1b\n"
                     "mcr p15, 0, %0, c7, c10, 4\n"
                     "mcr p15, 0, %0, c8, c7, 0\n"
                     "nop\n"
                     "nop"
                     :
                     : "r"(0)
                     : "cc", "memory");
}

static uint8_t *align(uint8_t *at, uint32_t to)
{
    return (uint8_t *)(((uintptr_t)at + to - 1) & ~(uintptr_t)(to - 1));
}

void *window_open(void *block, uint32_t bytes)
{
    if (!block || *entry)
        return block;
    /* The spare pages with the table behind them. */
    uint8_t *own = eapp_alloc((SPARE + 1) * PAGE + PAGE - 1);
    if (!own)
        return block;
    spare = align(own, PAGE);
    pages = align(block, PAGE);
    in_block = ((uint32_t)((uint8_t *)block + bytes - pages)) & ~(PAGE - 1);
    _Static_assert(PAGE % TABLE_ALIGN == 0, "the table follows whole pages");
    uint32_t *table = (uint32_t *)(void *)(spare + SPARE * PAGE);
    for (uint32_t i = 0; i < TABLE_ENTRIES; i++) {
        uint32_t at = i * PAGE;
        const uint8_t *page = at < in_block ? pages + at : spare + (at - in_block);
        table[i] = i < PAGES ? (uint32_t)(uintptr_t)page | SMALL_PAGE : 0;
    }
    clean();
    mapped = (uint32_t)(uintptr_t)table | PAGE_TABLE;
    *entry = mapped;
    clean();
    return (void *)WINDOW;
}

int window_is_open(void)
{
    return mapped != 0;
}

void window_keep(void)
{
    if (mapped && !*entry) {
        *entry = mapped;
        clean();
    }
}

void window_close(void)
{
    if (!mapped)
        return;
    clean();
    *entry = 0;
    mapped = 0;
    clean();
}

static int transfer(struct eapp_file *file, uint32_t bytes,
                    int (*move)(struct eapp_file *, uint8_t *, uint32_t))
{
    uint32_t first = bytes < in_block ? bytes : in_block, rest = bytes - first;
    clean();
    int done = move(file, pages, first) && (!rest || move(file, spare, rest));
    clean();
    return done;
}

static int put(struct eapp_file *file, uint8_t *from, uint32_t bytes)
{
    return eapp_file_write(file, from, bytes) == (int)bytes;
}

static int get(struct eapp_file *file, uint8_t *to, uint32_t bytes)
{
    return eapp_file_read(file, to, bytes) == (int)bytes;
}

int window_write(struct eapp_file *file, uint32_t bytes)
{
    return transfer(file, bytes, put);
}

int window_read(struct eapp_file *file, uint32_t bytes)
{
    return transfer(file, bytes, get);
}
