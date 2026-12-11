/* SPDX-License-Identifier: GPL-3.0-only */
#include "startup.h"
#include "rv_audio.h"
#include "rv_debug.h"
#include "osos-2.0.5.h"

/* Firmware 2.0.5 clock symbols missing from the pinned SDK. */
#ifndef ADDR_Power_RequestTimedPerformance
#if !__STDC_HOSTED__
#define Power_RequestTimedPerformance ((void (*)(uint32_t))0x2200443c)
#define Power_ApplyClockProfile ((void (*)(void))0x220029ac)
#define Power_CurrentState (*(volatile uint32_t *)0x2200add4)
#define Power_ActivityFlags (*(volatile uint32_t *)0x2200af7c)
#define Power_AudioLimit (*(volatile uint32_t *)0x2200af8c)
#else
void Power_RequestTimedPerformance(uint32_t hold);
void Power_ApplyClockProfile(void);
extern volatile uint32_t Power_CurrentState, Power_ActivityFlags, Power_AudioLimit;
#endif
#endif

static rv_trace_probe volatile *probe;
static uint32_t last_underruns, remaining;
static uint32_t trace_frames;
static int tracing, first_output;

int startup_measuring;

static struct prepare_timing {
    uint32_t rate, frames, prepare, peak, fetch, packet_fetch;
} timing;

static uint32_t underruns(void)
{
    return RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, volatile uint32_t);
}

void startup_trace(uint32_t kind, uint32_t value)
{
    if (!probe || !*probe)
        return;
    /* The UI task can stop the event log while the audio task is running. */
    uint32_t irq = rv_irq_save();
    rv_trace_probe emit = *probe;
    if (emit)
        emit(kind, value);
    rv_irq_restore(irq);
}

void startup_init(void)
{
    probe = rv_debug_trace_slot();
    last_underruns = underruns();
}

void startup_select(uint32_t stream)
{
    remaining = 0;
    startup_measuring = 0;
    tracing = probe && *probe;
    if (tracing) {
        first_output = 1;
        trace_frames = 0;
        startup_trace(STARTUP_SELECT_STREAM, stream);
        startup_trace(STARTUP_SELECT_UNDERRUNS, underruns());
    }
}

void startup_format(uint32_t rate, uint32_t bits, uint32_t output_rate)
{
    if (!tracing)
        return;
    startup_trace(STARTUP_SOURCE_FORMAT, (bits << 24) | rate);
    timing = (struct prepare_timing){.rate = output_rate};
    startup_measuring = output_rate != 0;
}

void startup_fetch(uint32_t bytes, uint32_t elapsed, int first)
{
    timing.packet_fetch += elapsed;
    if (first && bytes)
        startup_trace(STARTUP_FIRST_FETCH, bytes);
}

/* Elapsed time in the packet producer includes preemption. Account for
 * source fetches separately so a cache wait doesn't look like decoding. */
void startup_prepared(uint32_t frames, uint32_t elapsed)
{
    uint32_t prepare = elapsed - timing.packet_fetch;
    timing.fetch += timing.packet_fetch;
    timing.packet_fetch = 0;
    timing.prepare += prepare;
    if (prepare > timing.peak)
        timing.peak = prepare;
    timing.frames += frames;
    if (timing.frames >= timing.rate || !frames) {
        startup_measuring = 0;
        startup_trace(STARTUP_PREPARE_FRAMES, timing.frames);
        startup_trace(STARTUP_PREPARE_US, timing.prepare);
        startup_trace(STARTUP_MAX_PREPARE_US, timing.peak);
        startup_trace(STARTUP_FETCH_US, timing.fetch);
    }
}

void startup_packet(uint32_t frames, int native)
{
    if (tracing)
        startup_trace(native ? STARTUP_FIRST_NATIVE_PACKET : STARTUP_FIRST_PCM_PACKET,
                      frames);
}

static uint32_t queued_frames(void)
{
    uint32_t read =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, volatile uint32_t);
    uint32_t written =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_committed_write, volatile uint32_t);
    if (written < read)
        written +=
            RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, volatile uint32_t);
    return (written - read) / 4;
}

/* Stock states 0..3 select /1, /2, /6, /12. The governor consumes 50 hold
 * units per 100 ms tick. Ask for five ticks while the new stream primes. */
enum { SLOWEST = 3, START_HOLD = 250, SAMPLE_US = 50000 };

static struct {
    uint32_t sampled, previous, healthy_since, boosted;
    uint32_t window, min_frames, states;
    unsigned limit;
    int primed;
} power;

void startup_boost(void)
{
    uint32_t now = Clock_GetMicroseconds();
    power.sampled = power.window = now;
    power.boosted = now;
    power.limit = SLOWEST;
    power.primed = 0;
    power.healthy_since = power.states = 0;
    power.min_frames = UINT32_MAX;
    startup_trace(STARTUP_BOOST_FROM, Power_CurrentState);
    Power_RequestTimedPerformance(START_HOLD);
}

/* AudioOutputQueue_Read asks for speed below 1/4 and relaxes its limit
 * above 1/2. Anticipate a shortage in between, while there's still time
 * to try the next speed. Only Apple changes the clock and voltage. */
static void request_limit(unsigned limit, uint32_t now)
{
    /* With ordinary playback flags Apple's audio vote stops at /2.
     * Use an expiring hold for /1, without touching shared activity bits. */
    if (!limit) {
        if ((Power_ActivityFlags & 1) && Power_CurrentState &&
            now - power.boosted >= 400000) {
            power.boosted = now;
            Power_RequestTimedPerformance(START_HOLD);
        }
        return;
    }
    uint32_t irq = rv_irq_save();
    int tighten = (Power_ActivityFlags & 1) && Power_AudioLimit > limit;
    if (tighten)
        Power_AudioLimit = limit;
    rv_irq_restore(irq);
    if (tighten && Power_CurrentState > limit)
        Power_ApplyClockProfile();
}

void startup_check_queue(void)
{
    uint32_t now = Clock_GetMicroseconds();
    unsigned state = Power_CurrentState;
    if (state > SLOWEST)
        return;
    power.states |= 1u << state;
    if (now - power.sampled < SAMPLE_US)
        return;
    power.sampled = now;
    uint32_t capacity =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, volatile uint32_t) / 4;
    uint32_t frames = queued_frames();
    if (!capacity || frames > capacity)
        return;
    if (frames < power.min_frames)
        power.min_frames = frames;
    if (now - power.window >= 1000000) {
        startup_trace(STARTUP_QUEUE_WINDOW,
                      (power.states << 24) | (power.limit << 20) | power.min_frames);
        power.states = 0;
        power.window = now;
        power.min_frames = UINT32_MAX;
    }

    unsigned old = power.limit;
    if (frames >= capacity / 2)
        power.primed = 1;
    if (frames >= capacity * 3 / 4) {
        if (!power.healthy_since)
            power.healthy_since = now;
        if (power.limit < SLOWEST && now - power.healthy_since >= 3000000) {
            ++power.limit;
            power.healthy_since = now;
        }
    } else {
        power.healthy_since = 0;
    }
    if (power.primed && frames < capacity / 2 && frames < power.previous && state &&
        state <= power.limit)
        power.limit = state - 1;
    if (power.limit < SLOWEST)
        request_limit(power.limit, now);
    if (old != power.limit)
        startup_trace(STARTUP_AUDIO_LIMIT, (power.limit << 20) | frames);
    power.previous = frames;
}

static void recover(int16_t *pcm, uint32_t frames, uint32_t rate)
{
    uint32_t count = underruns();
    if (count != last_underruns) {
        last_underruns = count;
        /* Apple's empty read emits silence. Leave queued transitions untouched. */
        if (!queued_frames()) {
            remaining = RV_FADE_FRAMES;
            startup_trace(STARTUP_RECOVERY, count);
        }
    }

    if (tracing) {
        if (first_output) {
            first_output = 0;
            startup_trace(STARTUP_FIRST_OUTPUT, queued_frames());
            startup_trace(STARTUP_OUTPUT_UNDERRUNS, count);
        }
        trace_frames += frames;
        if (trace_frames >= rate / 10) {
            startup_trace(STARTUP_QUEUE_100MS, queued_frames());
            tracing = 0;
        }
    }

    while (remaining && frames--) {
        int32_t gain = RV_FADE_FRAMES - remaining;
        pcm[0] = (int16_t)((pcm[0] * gain) >> RV_FADE_SHIFT);
        pcm[1] = (int16_t)((pcm[1] * gain) >> RV_FADE_SHIFT);
        pcm += 2;
        --remaining;
    }
}

uint32_t startup_output(uint32_t samples, uint32_t frames, uint32_t context,
                        const void *next)
{
    uint32_t rate;
    if ((remaining || tracing || underruns() != last_underruns) &&
        rv_audio_stereo16((const void *)context, frames, 8000, 48000, &rate))
        recover((int16_t *)samples, frames, rate);
    return rv_hook_next(next, samples, frames, context, 0, 0, 0);
}
