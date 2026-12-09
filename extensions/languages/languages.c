/* SPDX-License-Identifier: GPL-3.0-only */

#include "languages.h"
#include "osos-2.0.5.h"
#include "rtl.h"
#include <stddef.h>

#define ASSET "apple"
#define MAGIC 0x53415652u /* RVAS */

/* The records and the names after them, as the asset stores them: one block
 * up to the first bank. */
static uint8_t *head;
static const struct language *list;
static uint32_t count;
static uint8_t visible[LANGUAGES_MAX];

uint32_t languages_read(void)
{
    uint32_t top[3], got;
    if (rv_asset_read(self, ASSET, 0, top, sizeof top, &got) != RV_OK || got != sizeof top ||
        top[0] != MAGIC || top[1] > LANGUAGES_MAX ||
        top[2] < sizeof top + top[1] * sizeof(struct language))
        return 0;
    uint8_t *block = rv_alloc(self, top[2]);
    if (!block)
        return 0;
    if (rv_asset_read(self, ASSET, 0, block, top[2], &got) != RV_OK || got != top[2] ||
        block[top[2] - 1]) {
        rv_free(self, block);
        return 0;
    }
    const struct language *records = (const struct language *)(block + sizeof top);
    count = 0;
    for (uint32_t i = 0; i < top[1]; i++)
        if (records[i].name >= top[2] || records[i].locale[7] || records[i].base[7] ||
            records[i].bytes > LANGUAGE_MAX_BYTES) {
            rv_free(self, block);
            return 0;
        }
    head = block;
    list = records;
    for (uint32_t i = 0; i < top[1]; i++) {
        const char *tag = list[i].locale;
        if (tag[0] == 'h' && tag[1] == 'e' && tag[2] == '_') {
            if (!rtl_prepare_hebrew_ui)
                continue;
            (rtl_prepare_hebrew_ui)();
        }
        visible[count++] = (uint8_t)i;
    }
    return count;
}

uint32_t languages_count(void)
{
    return count;
}

const struct language *languages_get(uint32_t index)
{
    return index < count ? &list[visible[index]] : NULL;
}

const char *languages_name(uint32_t index)
{
    return index < count ? (const char *)head + list[visible[index]].name : "";
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int languages_find(const char *locale)
{
    for (uint32_t i = 0; i < count; i++)
        if (same(list[visible[i]].locale, locale))
            return (int)i;
    return -1;
}

int languages_valid(const uint8_t *b, uint32_t bytes)
{
    const uint32_t *w = (const uint32_t *)b;
    if (bytes < 28 || w[0] != 3 || w[2] != 1 || w[1] > bytes || w[3] != Resource_String ||
        w[6] > w[1] || w[4] > (w[1] - w[6]) / 12)
        return 0;
    const uint32_t *e = (const uint32_t *)(b + w[6]);
    for (uint32_t i = 0; i < w[4]; i++, e += 3)
        if (e[1] > bytes - w[1] || e[2] > bytes - w[1] - e[1] || !e[2] ||
            b[w[1] + e[1] + e[2] - 1])
            return 0;
    return 1;
}

uint8_t *languages_select(uint32_t index, uint32_t *bytes, uint32_t before)
{
    if (index >= count)
        return NULL;
    uint32_t n = list[visible[index]].bytes, got;
    uint8_t *block = Runtime_OperatorNew(before + n);
    if (!block)
        return NULL;
    if (rv_asset_read(self, ASSET, list[visible[index]].offset, block + before, n, &got) != RV_OK ||
        got != n || !languages_valid(block + before, n)) {
        Runtime_OperatorDelete(block);
        return NULL;
    }
    *bytes = n;
    return block;
}
