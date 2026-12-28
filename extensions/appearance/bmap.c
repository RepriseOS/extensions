/* SPDX-License-Identifier: GPL-3.0-only */

#include "bmap.h"
#include "osos-2.0.5.h"
#include "pixel.h"

/* A BMap: the header's format, stride, depth and bounds, then its data length
 * word right before the data, which a bank bitmap holds at BMap_payload_bytes
 * or one word later; then for paletted formats the colour count and the BGRA
 * palette, then the rows. The bounds start at the origin. */
int bmap_layout(const uint8_t *p, uint32_t size, struct layout *b)
{
    if (size < RVT_BMAP_HEADER_BYTES)
        return 0;
    b->start = le32(p + BMap_payload_bytes) == size - BMap_payload ? BMap_payload
                                                                   : BMap_payload + 4;
    if (size < b->start || le32(p + b->start - 4) != size - b->start)
        return 0;
    uint32_t format = le16(p + BMap_format);
    b->mask = format == BMapFormat_Mask4 || format == BMapFormat_Mask8;
    b->depth = format == BMapFormat_Mask4                                      ? 4
               : format == BMapFormat_Mask8 || format == BMapFormat_Indexed8   ? 8
               : format == BMapFormat_Indexed16 || format == BMapFormat_RGB565 ? 16
               : format == BMapFormat_BGRA8888                                 ? 32
                                                                               : 0;
    b->stride = le16(p + BMap_stride);
    b->height = le32(p + BMap_bounds + 8);
    b->width = le32(p + BMap_bounds + 12);
    b->colors = 0;
    if (le32(p + BMap_bounds) || le32(p + BMap_bounds + 4))
        return 0;
    if (!b->depth || le16(p + BMap_depth) != b->depth || !b->width || !b->height ||
        !b->stride || b->width > 0xffffu || b->height > 0xffffu ||
        b->width * b->depth > b->stride * 8)
        return 0;
    if (format == BMapFormat_Indexed8 || format == BMapFormat_Indexed16) {
        if (size - b->start < 4)
            return 0;
        b->colors = le32(p + b->start);
        b->start += 4;
        if (!b->colors || b->colors > (1u << b->depth) ||
            b->colors > (size - b->start) / 4)
            return 0;
    }
    b->pixels = b->start + b->colors * 4;
    return b->pixels <= size && b->height * b->stride == size - b->pixels;
}
