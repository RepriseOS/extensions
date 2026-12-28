/* SPDX-License-Identifier: GPL-3.0-only */

/* WavPack: files named .wv play through the codec library. The decoder module
 * (decoder.c) loads with the first one. */

#include "codec_module.h"
#include "wavpack_limits.h"
#include "rv_libc.h"

static int claims(const char *path)
{
    uint32_t length = strlen(path);
    if (length < 3)
        return 0;
    path += length - 3;
    return path[0] == '.' && (path[1] | 0x20) == 'w' && (path[2] | 0x20) == 'v';
}

static const struct codec codec = {
    .name = "WavPack",
    .rate_max = RATE_MAX,
    .bits_max = BITS_MAX,
    .claims = claims,
    .framer = CODEC_MODULE_FRAMER,
    .decoder = CODEC_MODULE_DECODER,
};

static void unload(void)
{
    codec_unbind(&codec);
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    codec_module_init(handle, NULL);
    codec_bind_interleaved(&codec, codec_module_pcm16, codec_module_interleaved);
    return &extension;
}
