/* SPDX-License-Identifier: GPL-3.0-only */

/* Opening or closing a menu reads up to three tables that name the actions of
 * its buttons and rows. Apple reads each into a map, copies that into the
 * layout's map, copies that into the controller's map and empties the
 * layout's. Each copy allocates every row again. A row keeps room for 32
 * actions, an action for 32 arguments and a string for 128 characters.
 *
 * This moves the rows from map to map and allocates what they hold. */

#include <stddef.h>

#include "osos-2.0.5.h"
#include "../fix.h"

struct action {
    void *name;
    void **begin, **end, **capacity_end;
};

struct binding {
    void *handler;
    struct action *begin, *end, *capacity_end;
    uint8_t handled;
};

struct row {
    void *key;
    struct binding binding;
};

struct node {
    uint32_t color;
    struct node *parent, *left, *right;
    struct row row;
};

/* Everything up to the count belongs to the rows: the blocks the nodes are
 * in, the free ones, and the head of the tree. */
struct map {
    void *blocks, *free, *next, *last;
    struct node *head;
    uint32_t count;
};

_Static_assert(offsetof(struct binding, begin) == UIEventBinding_actions &&
                   offsetof(struct binding, end) == UIEventBinding_actions_end &&
                   offsetof(struct binding, capacity_end) ==
                       UIEventBinding_actions_allocation_end &&
                   offsetof(struct binding, handled) == UIEventBinding_handled &&
                   sizeof(struct binding) == UIEventBinding_bytes,
               "binding layout");
_Static_assert(offsetof(struct node, parent) == UIEventMapNode_parent &&
                   offsetof(struct node, left) == UIEventMapNode_left &&
                   offsetof(struct node, right) == UIEventMapNode_right &&
                   offsetof(struct node, row.key) == UIEventMapNode_key &&
                   offsetof(struct node, row.binding) == UIEventMapNode_binding &&
                   sizeof(struct node) == UIEventMapNode_bytes,
               "node layout");
_Static_assert(offsetof(struct map, free) == UIEventMap_free &&
                   offsetof(struct map, next) == UIEventMap_next &&
                   offsetof(struct map, last) == UIEventMap_blocks_end &&
                   offsetof(struct map, head) == UIEventMap_head &&
                   offsetof(struct map, count) == UIEventMap_count &&
                   sizeof(struct map) == UIEventMap_allows_duplicates,
               "map layout");

struct reader {
    const uint8_t *at, *end;
};

/* Apple's shared empty string. */
static void *empty;
/* Now Playing's layout keeps its table, so its controller gets a copy. */
static uint8_t keep_source;

static uint32_t read_byte(struct reader *in)
{
    return in->at < in->end ? *in->at++ : 0;
}

static uint32_t read_word(struct reader *in)
{
    uint32_t word = read_byte(in);
    word |= read_byte(in) << 8;
    word |= read_byte(in) << 16;
    return word | read_byte(in) << 24;
}

/* A string ends at its first zero byte. */
static void read_string(struct reader *in, void **string)
{
    uint32_t bytes = read_word(in), left = (uint32_t)(in->end - in->at), allocator;
    if (bytes > left)
        bytes = left;
    uint32_t length = 0;
    while (length < bytes && in->at[length])
        length++;
    CppString_InitBytes(string, in->at, length, &allocator);
    in->at += bytes;
}

/* Room for exactly `count` elements, NULL for none. */
static void *new_array(uint32_t count, uint32_t bytes)
{
    return count ? Runtime_OperatorNewChecked(count * bytes) : NULL;
}

static void read_binding(struct reader *in, struct binding *binding)
{
    binding->handled = read_byte(in) == '1';
    read_string(in, &binding->handler);
    uint32_t count = read_word(in);
    struct action *action = new_array(count, sizeof *action);
    binding->begin = action;
    binding->end = binding->capacity_end = action + count;
    for (; action < binding->end; action++) {
        read_string(in, &action->name);
        uint32_t arguments = read_word(in);
        void **argument = new_array(arguments, sizeof *argument);
        action->begin = argument;
        action->end = action->capacity_end = argument + arguments;
        for (; argument < action->end; argument++)
            read_string(in, argument);
    }
}

/* Puts *binding at key and leaves the binding it replaces, or an empty one, in
 * *binding. */
static void exchange(struct map *map, void *key, struct binding *binding)
{
    const struct row row = {key, {.handler = empty, .handled = 1}};

    struct {
        struct node *node;
        uint32_t inserted;
    } place;

    ((void (*)(void *, void *, const void *))ADDR_UIEventMap_InsertUnique)(&place, map,
                                                                           &row);
    struct binding old = place.node->row.binding;
    place.node->row.binding = *binding;
    *binding = old;
}

/* UIEventMap_ReadStream. */
static void read_stream(uint8_t *stream, struct map *map)
{
    struct reader in = {RV_FIELD(stream, StringInputStream_next, const uint8_t *),
                        RV_FIELD(stream, StringInputStream_end, const uint8_t *)};
    if (!empty)
        CppString_Init(&empty, "");
    for (uint32_t rows = read_word(&in); rows; rows--) {
        struct row row;
        read_string(&in, &row.key);
        read_binding(&in, &row.binding);
        exchange(map, row.key, &row.binding);
        ((void *(*)(void *))ADDR_UIEventBinding_Destruct)(&row.binding);
        CppString_Destroy(&row.key);
    }
    RV_FIELD(stream, StringInputStream_next, const uint8_t *) = in.at;
}

static void swap(struct map *a, struct map *b)
{
    struct map old = *a;
    *a = *b;
    *b = old;
}

static void merge_nodes(struct node *node, struct map *to)
{
    for (; node; node = node->right) {
        merge_nodes(node->left, to);
        exchange(to, node->row.key, &node->row.binding);
    }
}

/* UIEventMap_Merge. Apple destroys `from` next. */
static void merge(struct map *from, struct map *to)
{
    if (!to->count)
        swap(from, to);
    else
        merge_nodes(from->head->parent, to);
}

/* UIEventMap_Assign from its first word on. */
static __attribute__((naked, target("arm"))) struct map *copy(struct map *to,
                                                              struct map *from)
{
    (void)to, (void)from;
    __asm__ volatile("push {r1, r2, r3, r4, r5, lr}\n\t"
                     "ldr pc, 1f\n"
                     "1: .word %c0"
                     :
                     : "i"(ADDR_UIEventMap_Assign + 4));
}

/* UIEventMap_Assign. Apple empties or destroys `from` next. */
static struct map *assign(struct map *to, struct map *from)
{
    if (keep_source)
        return copy(to, from);
    if (to != from)
        swap(to, from);
    return to;
}

static uint32_t on_now_playing(void *controller, void *map, const void *next)
{
    keep_source = 1;
    uint32_t valid =
        rv_hook_next(next, (uint32_t)controller, (uint32_t)map, 0, 0, 0, 0);
    keep_source = 0;
    return valid;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_NowPlaying_AssignEvents_call, on_now_playing),
    RV_HOOK_POINTER(RV_SITE_UIEventMap_ReadStream_entry, read_stream),
    RV_HOOK_POINTER(RV_SITE_UIEventMap_Merge_entry, merge),
    RV_HOOK_POINTER(RV_SITE_UIEventMap_Assign_entry, assign),
};

const struct fix event_tables = FIX(hooks);
