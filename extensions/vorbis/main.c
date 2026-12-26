/* SPDX-License-Identifier: GPL-3.0-only */

/* Vorbis: Ogg Vorbis files named .ogg or .oga play through the codec
 * library. Other Ogg files go on to the next codec. The decoder module
 * (decoder.c) loads with the first Vorbis file. */

#include "codec_module.h"
#include "vorbis_limits.h"
#include "rv_libc.h"

static int ends_with(const char *path, const char *suffix)
{
    uint32_t length = strlen(path), tail = strlen(suffix);
    if (length < tail)
        return 0;
    path += length - tail;
    for (uint32_t i = 0; i < tail; i++) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return 0;
    }
    return 1;
}

static int claims(const char *path)
{
    return ends_with(path, ".ogg") || ends_with(path, ".oga");
}

static int is_vorbis(struct codec_stream *stream)
{
    return codec_module_ogg_begins(stream, "\1vorbis", 7);
}

static const struct codec codec = {
    .name = "Vorbis",
    .rate_max = RATE_MAX,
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
    codec_module_init(handle, is_vorbis);
    codec_bind(&codec);
    return &extension;
}
