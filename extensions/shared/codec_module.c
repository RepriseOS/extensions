/* SPDX-License-Identifier: GPL-3.0-only */

/* The module's code stays in memory while the library holds a framer or a
 * decoder of it, and KEEP_MS longer: an import probes one file after the
 * other. A file opens on the player's task, where Apple reads its header, so
 * the module's read finds the disk awake. It unloads on the UI task. */

#include "codec_module.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_system.h"

enum { KEEP_MS = 5000, WAIT_STEP_MS = 5, OGG_HEADER = 27, OGG_MAGIC_MAX = 8 };

static rv_extension_handle self;
static int (*sniff)(struct codec_stream *stream);
static struct rv_timer *timer; /* UI task */
/* Under the interrupt lock: the framers and decoders the library holds, a load
 * or unload that runs, and the loaded module. */
static uint32_t held;
static volatile uint8_t busy;
static const struct codec_module *volatile module;

struct codec_sm1_decoder codec_module_sm1;

void codec_module_init(rv_extension_handle handle,
                       int (*check)(struct codec_stream *stream))
{
    self = handle;
    sniff = check;
}

static void unload(void *arg)
{
    (void)arg;
    timer = NULL;
    uint32_t state = rv_irq_save();
    int drop = !held && !busy && module;
    if (drop) {
        busy = 1;
        module = NULL;
    }
    rv_irq_restore(state);
    if (!drop)
        return;
    rv_module_unload(self, CODEC_MODULE);
    busy = 0;
}

static void wait_unload(void *arg)
{
    (void)arg;
    rv_timer_cancel(self, &timer);
    timer = rv_timer_start(self, KEEP_MS, 0, unload, NULL);
}

static void release(void)
{
    uint32_t state = rv_irq_save();
    int last = !--held;
    rv_irq_restore(state);
    /* With the queue full the module stays until the next file closes. */
    if (last)
        rv_ui_post(self, wait_unload, NULL);
}

/* The module for one more framer or decoder, which release gives back. */
static const struct codec_module *hold(void)
{
    uint32_t state;
    for (;;) {
        state = rv_irq_save();
        if (!busy)
            break;
        rv_irq_restore(state);
        rv_task_sleep(WAIT_STEP_MS);
    }
    held++;
    const struct codec_module *loaded = module;
    busy = !loaded;
    rv_irq_restore(state);
    if (loaded)
        return loaded;
    if (rv_module_load(self, CODEC_MODULE) == RV_OK)
        loaded = rv_module_service(self, CODEC_MODULE);
    if (loaded && loaded->sm1)
        codec_module_sm1.image = loaded->sm1->image;
    state = rv_irq_save();
    module = loaded;
    if (!loaded)
        held--;
    busy = 0;
    rv_irq_restore(state);
    return loaded;
}

#ifdef CODEC_MODULE_STAY
void codec_module_stay(void)
{
    hold();
}
#endif

int codec_module_ogg_begins(struct codec_stream *stream, const char *magic,
                            uint32_t bytes)
{
    uint8_t head[OGG_HEADER], first[OGG_MAGIC_MAX];
    return codec_read(stream, 0, head, sizeof head) == sizeof head &&
           codec_read(stream, OGG_HEADER + head[OGG_HEADER - 1], first, bytes) ==
               bytes &&
           !memcmp(first, magic, bytes);
}

enum codec_open_result codec_module_open(struct codec_stream *stream,
                                         struct codec_format *format, void **state)
{
    if (sniff && !sniff(stream))
        return CODEC_OPEN_APPLE;
    const struct codec_module *loaded = hold();
    /* No free block for the module, or a computer replaced the package. The
     * file fails to start, which the codec library counts, and its record
     * stays playable. */
    if (!loaded)
        return CODEC_OPEN_APPLE;
    enum codec_open_result result = loaded->framer.open(stream, format, state);
    if (result != CODEC_OPEN_STARTED)
        release();
    return result;
}

int codec_module_next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                      struct codec_chunk *out)
{
    return module->framer.next(state, data, bytes, offset, out);
}

int codec_module_seek(void *state, uint64_t frame, uint64_t *offset,
                      uint64_t *start_frame)
{
    return module->framer.seek(state, frame, offset, start_frame);
}

void codec_module_close(void *state)
{
    module->framer.close(state);
    release();
}

int codec_module_start(void **state, const struct codec_format *format,
                       const void *framer)
{
    const struct codec_module *loaded = hold();
    if (!loaded)
        return -1;
    int result = loaded->decoder.start(state, format, framer);
    if (result)
        release();
    return result;
}

int codec_module_decode(void *state, const uint8_t *chunk, uint32_t bytes,
                        int32_t **planes, int *more)
{
    return module->decoder.decode(state, chunk, bytes, planes, more);
}

void codec_module_reset(void *state, uint64_t start)
{
    module->decoder.reset(state, start);
}

void codec_module_stop(void *state)
{
    module->decoder.stop(state);
    release();
}

int codec_module_pcm16(void *state, const uint8_t *chunk, uint32_t bytes,
                       const int16_t **pcm, int *more)
{
    return module->pcm16(state, chunk, bytes, pcm, more);
}

int codec_module_interleaved(void *state, const uint8_t *chunk, uint32_t bytes,
                             const int32_t **pcm, int *more)
{
    return module->interleaved(state, chunk, bytes, pcm, more);
}

static int sm1_packet(void *state, const struct codec_packet_source *source,
                      uint8_t **data, uint32_t *bytes, uint64_t *first,
                      uint32_t *frames)
{
    return module->sm1->packet(state, source, data, bytes, first, frames);
}

/* While the library holds the stream's framer. */
static int sm1_supports(const struct codec_format *format)
{
    return !module->sm1->supports || module->sm1->supports(format);
}

struct codec_sm1_decoder codec_module_sm1 = {.packet = sm1_packet,
                                             .supports = sm1_supports};
