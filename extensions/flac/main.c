/* SPDX-License-Identifier: GPL-3.0-only */

/* FLAC: files named .flac play through the codec library. The decoder module
 * (decoder.c) loads with the first one. */

#include "codec_module.h"
#include "flac_dma.h"
#include "flac_limits.h"
#include "rv_libc.h"

static rv_extension_handle self;
static struct flac_dma dma;

static int claims(const char *path)
{
    uint32_t length = strlen(path);
    static const char suffix[] = ".flac";
    if (length < sizeof suffix - 1)
        return 0;
    path += length - (sizeof suffix - 1);
    for (uint32_t i = 0; i < sizeof suffix - 1; i++) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return 0;
    }
    return 1;
}

static const struct codec codec = {
    .name = "FLAC",
    .rate_max = RATE_MAX,
    .bits_max = BITS_MAX,
    .claims = claims,
    .framer = CODEC_MODULE_FRAMER,
    .decoder = CODEC_MODULE_DECODER,
};

static void unload(void)
{
    codec_unbind(&codec);
    rv_free(self, dma.allocation);
    dma = (struct flac_dma){0};
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .service = &dma,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    codec_module_init(handle, NULL);
    codec_bind_sm1(&codec, &codec_module_sm1);
    return &extension;
}
