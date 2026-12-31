/* SPDX-License-Identifier: GPL-3.0-only */

/* The catalog tables only a switch reads, in the switch module. */

#include "catalog.h"
#include "switch.h"

struct accent_art {
    uint16_t index;
    uint8_t role;
};

#include "catalog_switch.inc"

uint32_t catalog_crc(uint32_t index)
{
    return catalog_crcs[index];
}

uint32_t catalog_file_offset(uint32_t index)
{
    return CATALOG_FILE_OFFSET + (uint32_t)(themed_module->catalog_data(index) -
                                            themed_module->catalog_data(0));
}

int catalog_accent_art(uint32_t i, uint32_t *index, uint8_t *role)
{
    if (i >= sizeof accent_art / sizeof *accent_art)
        return 0;
    *index = accent_art[i].index;
    *role = accent_art[i].role;
    return 1;
}
