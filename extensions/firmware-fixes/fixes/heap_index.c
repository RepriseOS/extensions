/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's heap keeps its free blocks in one list, sorted by size, and walks
 * it from the smallest block for every allocation and every free. This
 * remembers the first block of each size range, so a walk starts next to its
 * end. The list and the blocks handed out stay the same.
 *
 * Heap_TakeFreeBlock and Heap_InsertFreeBlock are replaced as a whole. The
 * first word of each jumps through a pointer in the place of its own call of
 * Runtime_Abort. Heap_AllocateBlock unlinks the next block when an
 * allocation grows in place; that part jumps to take_next. All of it runs
 * under Heap_Lock. Only MainHeap has an index; other heaps keep the walk from
 * the head. Built as ARM (main_ARM_SOURCES). */

#include <stddef.h>

#include "osos-2.0.5.h"
#include "../fix.h"

struct block {
    uint32_t header;
    struct block *next, *previous;
};
_Static_assert(offsetof(struct block, header) == HeapBlock_header, "block");
_Static_assert(offsetof(struct block, next) == HeapBlock_next, "block");
_Static_assert(offsetof(struct block, previous) == HeapBlock_previous, "block");

/* Block sizes are multiples of 8. Below 1024 each size has a range of its
 * own, above there are four ranges per doubling. The largest request rounds
 * up to 2^30 + 8. */
enum { EXACT = 1024 / 8, RANGES = EXACT + 4 * 21, WORDS = (RANGES + 31) / 32 };

/* The first block of each range, NULL for an empty one, and a bit for each
 * range that has one. */
static struct block *first[RANGES];
static uint32_t filled[WORDS];
static const uint8_t *indexed_heap;

static inline __attribute__((always_inline)) uint32_t size_of(const struct block *block)
{
    return block->header & HeapBlock_SizeMask;
}

static inline __attribute__((always_inline)) struct block *at(struct block *block, uint32_t bytes)
{
    return (struct block *)((uint8_t *)block + bytes);
}

static inline __attribute__((always_inline)) uint32_t range_of(uint32_t size)
{
    if (size < 1024)
        return size / 8;
    uint32_t log = 31 - (uint32_t)__builtin_clz(size);
    return EXACT + 4 * (log - 10) + ((size >> (log - 2)) & 3);
}

static inline __attribute__((always_inline)) void set_first(uint32_t range, struct block *block)
{
    first[range] = block;
    if (block)
        filled[range / 32] |= 1u << range % 32;
    else
        filled[range / 32] &= ~(1u << range % 32);
}

/* The first block of at least `size`, or NULL. */
static struct block *find(const uint8_t *heap, uint32_t size)
{
    struct block *block;
    if (heap == indexed_heap) {
        uint32_t range = range_of(size);
        block = first[range];
        if (!block) {
            uint32_t word = range / 32;
            uint32_t bits = filled[word] & (~0u << range % 32);
            while (!bits) {
                if (++word == WORDS)
                    return NULL;
                bits = filled[word];
            }
            return first[word * 32 + (uint32_t)__builtin_ctz(bits)];
        }
    } else {
        block = RV_FIELD(heap, MainHeap_free_list + HeapBlock_next, struct block *);
    }
    while (block && size_of(block) < size)
        block = block->next;
    return block;
}

/* The last block of the list, or its head when the list is empty. */
static struct block *last(uint8_t *heap)
{
    struct block *block = (struct block *)(heap + MainHeap_free_list);
    if (heap == indexed_heap)
        for (uint32_t word = WORDS; word--;)
            if (filled[word]) {
                block = first[word * 32 + 31 - (uint32_t)__builtin_clz(filled[word])];
                break;
            }
    while (block->next)
        block = block->next;
    return block;
}

static void unlink(const uint8_t *heap, struct block *block)
{
    struct block *next = block->next;
    if (next)
        next->previous = block->previous;
    if (block->previous)
        block->previous->next = next;
    if (heap != indexed_heap)
        return;
    uint32_t range = range_of(size_of(block));
    if (first[range] == block)
        set_first(range, next && range_of(size_of(next)) == range ? next : NULL);
}

static inline __attribute__((always_inline)) void check(int valid)
{
    if (!valid)
        Runtime_Abort();
}

/* Heap_InsertFreeBlock. */
static struct block *insert_block(uint8_t *heap, struct block *block)
{
    uint32_t *free_bytes = &RV_FIELD(heap, MainHeap_free_bytes, uint32_t);
    struct block *after = at(block, size_of(block));
    check(!((uintptr_t)block & 7) && !(block->header & 4) &&
          !(after->header & HeapBlockFlag_PreviousFree));
    if (after->header & HeapBlockFlag_Free) {
        *free_bytes -= size_of(after);
        unlink(heap, after);
        block->header += size_of(after);
    }
    if (block->header & HeapBlockFlag_PreviousFree) {
        uint32_t bytes = ((uint32_t *)block)[-1];
        struct block *before = at(block, -bytes);
        check(bytes && !(bytes & 3) && size_of(before) == bytes &&
              (before->header & HeapBlockFlag_Free));
        *free_bytes -= bytes;
        unlink(heap, before);
        before->header += size_of(block);
        block = before;
    }
    uint32_t size = size_of(block);
    block->header |= HeapBlockFlag_Free;
    after = at(block, size);
    after->header |= HeapBlockFlag_PreviousFree;
    ((uint32_t *)after)[-1] = size;

    struct block *next = find(heap, size);
    block->next = next;
    block->previous = next ? next->previous : last(heap);
    block->previous->next = block;
    if (next)
        next->previous = block;
    if (heap == indexed_heap) {
        uint32_t range = range_of(size);
        if (!first[range] || first[range] == next)
            set_first(range, block);
    }
    *free_bytes += size;
    return block;
}

/* Heap_TakeFreeBlock. */
static void *take_block(uint8_t *heap, uint32_t bytes, uint32_t tag)
{
    check(!(bytes & 3));
    struct block *block = find(heap, bytes);
    if (!block)
        return NULL;
    uint32_t size = size_of(block);
    struct block *after = at(block, size);
    check(!((uintptr_t)block & 7) &&
          (after->header & (HeapBlockFlag_PreviousFree | HeapBlockFlag_Free)) ==
              HeapBlockFlag_PreviousFree);
    after->header &= ~(uint32_t)HeapBlockFlag_PreviousFree;
    unlink(heap, block);
    block->header &= ~(uint32_t)HeapBlockFlag_Free;
    RV_FIELD(heap, MainHeap_free_bytes, uint32_t) -= size;
    /* A rest too small for a block of its own stays with this one. */
    if (size > ((bytes + 19) & HeapBlock_SizeMask)) {
        struct block *rest = block;
        rest->header -= bytes;
        block = at(rest, size - bytes);
        check(!(rest->header & 7) && !((uintptr_t)block & 7));
        block->header = bytes;
        insert_block(heap, rest);
    }
    Heap_CountBlock(heap, block, tag);
    RV_FIELD(heap, MainHeap_used_bytes, uint32_t) += size_of(block);
    return (uint8_t *)block + HeapBlock_data;
}

/* Entered from the middle of Heap_AllocateBlock with the heap in r6 and the
 * block in r0. Apple's code loads r0-r3, r12 and lr again. */
static __attribute__((naked, used)) void take_next(void)
{
    __asm__ volatile("mov r1, r0\n\t"
                     "mov r0, r6\n\t"
                     "bl %c0\n\t"
                     "ldr pc, 1f\n"
                     "1: .word %c1"
                     :
                     : "i"(unlink), "i"(SITE_Heap_AllocateBlock_NextUnlinked_label));
}

static void begin(void)
{
    Heap_Lock(MainHeap);
}

static void end(int bound)
{
    if (bound) {
        indexed_heap = MainHeap;
        for (struct block *block = RV_FIELD(
                 MainHeap, MainHeap_free_list + HeapBlock_next, struct block *);
             block; block = block->next) {
            uint32_t range = range_of(size_of(block));
            if (!first[range])
                set_first(range, block);
        }
    }
    Heap_Unlock(MainHeap);
}

/* Binding allocates, so each pointer is in place before its jump. main.c
 * unbinds in reverse. */
static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_Heap_TakeFreeBlock_Abort_word, take_block),
    RV_HOOK_WORD(RV_SITE_Heap_TakeFreeBlock_First_word, 0xe59ff134), /* ldr pc, abort word */
    RV_HOOK_POINTER(RV_SITE_Heap_InsertFreeBlock_Abort_word, insert_block),
    RV_HOOK_WORD(RV_SITE_Heap_InsertFreeBlock_First_word, 0xe59ff0a0), /* ldr pc, abort word */
    RV_HOOK_POINTER(RV_SITE_Heap_AllocateBlock_UnlinkNextSecond_word, take_next),
    RV_HOOK_WORD(RV_SITE_Heap_AllocateBlock_UnlinkNext_word, 0xe51ff004), /* ldr pc, next word */
};

const struct fix heap_index = {
    .hooks = hooks,
    .count = sizeof hooks / sizeof hooks[0],
    .begin = begin,
    .end = end,
};
