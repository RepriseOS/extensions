/* SPDX-License-Identifier: GPL-3.0-only */

/* Opus: Ogg Opus files named .opus, .ogg or .oga play through the codec
 * library. Other Ogg files go on to the next codec. The decoder module
 * (decoder.c) loads with the first Opus file. */

#include "codec_module.h"
#include "oggopus.h"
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
    return ends_with(path, ".opus") || ends_with(path, ".ogg") ||
           ends_with(path, ".oga");
}

static int is_opus(struct codec_stream *stream)
{
    return codec_module_ogg_begins(stream, "OpusHead", 8);
}

static const struct codec codec = {
    .name = "Opus",
    .rate_max = OGGOPUS_RATE,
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
    codec_module_init(handle, is_opus);
#ifdef OPUS_SM1_DEEMPHASIS
    codec_bind_sm1(&codec, &codec_module_sm1);
#else
    const struct codec_service *service = rv_extension_service("codec");
    if (service)
        service->bind_pcm16(&codec, codec_module_pcm16);
    else
        codec_bind(&codec);
#endif
    return &extension;
}
