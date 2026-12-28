/* SPDX-License-Identifier: GPL-3.0-only */

/* Hi-Res WAV/AIFF: plays the WAV files Apple's parser rejects (more than 16
 * bits, above 48 kHz, floats or WAVE_FORMAT_EXTENSIBLE), AIFF files and
 * AIFF-C files of the types wav.c reads, through the codec library. A WAV
 * file Apple plays stays with Apple, as does an AIFF-C file of another type.
 * Files with more than two channels are refused. The decoder module (decoder.c)
 * loads with the first file the extension plays. On a hard disk each read of the
 * package seeks, so there the module loads at boot and stays. */

#include "codec_module.h"
#include "drive.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "wav.h"
#include "wav_limits.h"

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

static int is_aiff(const char *path)
{
    return ends_with(path, ".aif") || ends_with(path, ".aiff") || ends_with(path, ".aifc") ||
           ends_with(path, ".afc");
}

/* Whether a WAV file needs decoding shows only in its header, so every WAV
 * file is claimed, those Apple plays too. */
static int claims(const char *path)
{
    return is_aiff(path) || ends_with(path, ".wav");
}

static uint32_t word(const uint8_t *at)
{
    return at[0] | (uint32_t)at[1] << 8;
}

/* 0 for a WAV file of a format Apple plays, as wav_stock says of a parsed one,
 * so that such a file loads no module. */
static int sniff(struct codec_stream *stream)
{
    enum { CHUNKS_MAX = 64 };
    uint8_t head[16];
    uint64_t at = 12;
    if (codec_read(stream, 0, head, 12) != 12 || memcmp(head, "RIFF", 4) ||
        memcmp(head + 8, "WAVE", 4))
        return 1;
    for (int i = 0; i < CHUNKS_MAX && codec_read(stream, at, head, 8) == 8; i++) {
        uint32_t bytes = word(head + 4) | word(head + 6) << 16;
        if (!memcmp(head, "fmt ", 4)) {
            if (bytes < 16 || codec_read(stream, at + 8, head, 16) != 16)
                return 1;
            uint32_t channels = word(head + 2), align = word(head + 12);
            uint32_t rate = word(head + 4) | word(head + 6) << 16;
            return !(word(head) == WAV_INTEGER && word(head + 14) <= 16 && channels &&
                     channels <= 2 && align <= 2 * channels && rate >= 8000 &&
                     rate <= CODEC_RATE_MAX);
        }
        at += 8 + (uint64_t)bytes + (bytes & 1);
    }
    return 1;
}

static const struct codec codec = {
    .claims = claims,
    .framer = CODEC_MODULE_FRAMER,
    .decoder = CODEC_MODULE_DECODER,
};

/* (writer, key, value, indent): the WAV and AIFF codec limits. */
static uint32_t on_rate(uint32_t writer, uint32_t key, uint32_t value, uint32_t indent,
                        const void *hook)
{
    (void)value;
    return rv_hook_next(hook, writer, key, RATE_MAX, indent, 0, 0);
}

static uint32_t on_bits(uint32_t writer, uint32_t key, uint32_t value, uint32_t indent,
                        const void *hook)
{
    (void)value;
    return rv_hook_next(hook, writer, key, BITS_MAX, indent, 0, 0);
}

static void unload(void)
{
    codec_unbind(&codec);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_SysInfo_WAVMaximumSampleRate_call, on_rate),
    RV_HOOK_FILTER(RV_SITE_SysInfo_AIFFMaximumSampleRate_call, on_rate),
    RV_HOOK_FILTER(RV_SITE_SysInfo_WAVMaximumBitDepth_call, on_bits),
    RV_HOOK_FILTER(RV_SITE_SysInfo_AIFFMaximumBitDepth_call, on_bits),
};

/* The core calls this once the extension runs, and again when settings reset. */
static void started(uint16_t key)
{
    static int asked;
    (void)key;
    if (!asked && !drive_is_flash())
        codec_module_stay();
    asked = 1;
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .setting_changed = started,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    codec_module_init(handle, sniff);
    codec_bind_interleaved(&codec, codec_module_pcm16, NULL);
    return &extension;
}
