/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef CODEC_STARTUP_H
#define CODEC_STARTUP_H

#include <stdint.h>

/* USB Debug EVENT_LOG stamps each event with the device clock in microseconds. */
enum {
    STARTUP_SELECT_STREAM = 0x110,
    STARTUP_SELECT_UNDERRUNS,
    STARTUP_FIRST_FETCH,
    STARTUP_FIRST_PCM_PACKET,
    STARTUP_FIRST_NATIVE_PACKET,
    STARTUP_FIRST_OUTPUT,
    STARTUP_OUTPUT_UNDERRUNS,
    STARTUP_RECOVERY,
    STARTUP_QUEUE_100MS,
    STARTUP_SOURCE_FORMAT,
    STARTUP_PREPARE_FRAMES,
    STARTUP_PREPARE_US,
    STARTUP_MAX_PREPARE_US,
    STARTUP_FETCH_US,
    STARTUP_BOOST_FROM,
    STARTUP_AUDIO_LIMIT,
    STARTUP_QUEUE_WINDOW,
    STARTUP_OPEN_BEGIN,
    STARTUP_OPEN_END,
    STARTUP_STREAM_START,
    STARTUP_READ_BEGIN,
    STARTUP_READ_END,
    STARTUP_READ_OFFSET,
    STARTUP_STOPPED_US,
    STARTUP_REFILL_US,
    STARTUP_SLOW_FILL_US,
};

void startup_trace(uint32_t kind, uint32_t value);
void startup_init(void);
void startup_select(uint32_t stream);
void startup_boost(void);
void startup_check_queue(void);
void startup_format(uint32_t rate, uint32_t bits, uint32_t output_rate);
extern int startup_measuring;
void startup_fetch(uint32_t bytes, uint32_t elapsed, int first);
void startup_prepared(uint32_t frames, uint32_t elapsed);
void startup_packet(uint32_t frames, int native);
uint32_t startup_output(uint32_t samples, uint32_t frames, uint32_t context,
                        const void *next);

#endif
