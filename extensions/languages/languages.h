/* SPDX-License-Identifier: GPL-3.0-only */

/* The languages of apple/<tag>.toml, packed into the `apple` asset by the
 * SDK's apple_strings.py (its docstring gives the layout): a short list read
 * at load, and the bank image of a language read on choosing it. */

#ifndef LANGUAGES_H
#define LANGUAGES_H
#include "rv_api.h"
#include <stdint.h>

#define LANGUAGES_MAX 32
#define LANGUAGE_MAX_BYTES (256u << 10) /* MAX_POOL of apple_strings.py */
/* What LanguageBanks_Build allocates per bank before ResourceBank_ConstructRom. */
#define RESOURCE_BANK_BYTES 0x1c

struct language {
    char locale[8];
    char base[8];
    uint32_t name;   /* offset of the endonym in the asset */
    uint32_t offset; /* of the pool */
    uint32_t bytes;
    char script[4]; /* ISO 15924, all zero for a script Apple's fonts draw */
};

extern rv_extension_handle self;

/* Reads the list of languages and shows those without a script; their count,
 * 0 without the asset. */
uint32_t languages_read(void);
/* Shows the languages without a script and those whose script `draws`
 * accepts (NULL: none); their count. The indices below count shown rows. */
uint32_t languages_show(int (*draws)(const char *script));
/* The record behind shown row `index`, UINT32_MAX past the last. A record
 * keeps its number when the shown rows change. */
uint32_t languages_record(uint32_t index);
const struct language *languages_record_get(uint32_t record);
/* The script of `language` as a string, "" for none. */
void languages_script(const struct language *language, char code[5]);
/* Whether `bytes` at `b` hold a bank image of Str resources alone. */
int languages_valid(const uint8_t *b, uint32_t bytes);
uint32_t languages_count(void);
const struct language *languages_get(uint32_t index);
/* The endonym of language `index`, read once and kept. */
const char *languages_name(uint32_t index);
/* The index of `locale`, or -1. */
int languages_find(const char *locale);
/* A block from Apple's heap: `before` bytes for the caller, then the bank
 * image of language `index`, `bytes` long. NULL when it cannot be read. */
uint8_t *languages_select(uint32_t index, uint32_t *bytes, uint32_t before);

#endif
