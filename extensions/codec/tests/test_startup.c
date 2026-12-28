/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../startup.c"

_Alignas(4) uint8_t AudioOutputQueue[64];
static uint32_t kinds[20], args[20], n, locked;
uint32_t CpuSpeed_level, CpuSpeed_state[6];
static uint32_t now, hold, changes;

uint32_t Clock_GetMicroseconds(void)
{
    return now;
}

uint32_t CpuSpeed_Boost(uint32_t value)
{
    hold = value;
    return 0;
}

uint32_t CpuSpeed_Apply(void)
{
    assert(!locked);
    CpuSpeed_level = CpuSpeed_state[CpuSpeedState_queue_level / 4];
    ++changes;
    return 0;
}

static void sample(uint32_t frames)
{
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_committed_write, uint32_t) =
        0x1100 + frames * 4;
    now += 50000;
    startup_check_queue();
}

static void record(uint32_t kind, uint32_t arg)
{
    assert(locked && n < 20);
    kinds[n] = kind;
    args[n++] = arg;
}

static rv_trace_probe volatile sink;

rv_trace_probe volatile *rv_debug_trace_slot(void)
{
    return &sink;
}

uint32_t rv_irq_save(void)
{
    return locked++;
}

void rv_irq_restore(uint32_t before)
{
    locked = before;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    (void)next;
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    return 0;
}

int main(void)
{
    int16_t pcm[512];
    for (unsigned i = 0; i < 512; i += 2) {
        pcm[i] = 16384;
        pcm[i + 1] = -16384;
    }
    uint32_t *count = (void *)(AudioOutputQueue + AudioOutputQueue_underruns);
    *count = 41;
    startup_init();
    startup_select(1);
    recover(pcm, 256, 44100);
    assert(pcm[0] == 16384 && !n);

    sink = record;
    startup_select(2);
    startup_fetch(12345, 0, 1);
    startup_packet(4096, 1);
    *count += 7;
    recover(pcm, 17, 44100);
    recover(pcm + 34, 239, 44100);
    for (int i = 0; i < 256; ++i) {
        int value = i < 128 ? i * 128 : 16384;
        assert(pcm[2 * i] == value && pcm[2 * i + 1] == -value);
    }
    assert(n == 7 && kinds[0] == STARTUP_SELECT_STREAM && args[0] == 2 &&
           args[1] == 41);
    assert(kinds[2] == STARTUP_FIRST_FETCH && args[2] == 12345);
    assert(kinds[3] == STARTUP_FIRST_NATIVE_PACKET && args[3] == 4096);
    assert(kinds[4] == STARTUP_RECOVERY && args[4] == 48);
    assert(kinds[5] == STARTUP_FIRST_OUTPUT && args[5] == 0 && args[6] == 48);
    for (int i = 0; i < 20; ++i)
        recover(pcm, 256, 44100);
    assert(n == 8 && kinds[7] == STARTUP_QUEUE_100MS && !locked);

    /* A queued transition across the ring boundary stays sample-exact. */
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, uint32_t) = 0x1f00;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_committed_write, uint32_t) = 0x1100;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, uint32_t) = 4096;
    startup_select(3);
    ++*count;
    recover(pcm + 256, 128, 48000);
    assert(pcm[256] == 16384 && kinds[10] == STARTUP_FIRST_OUTPUT && args[10] == 128);

    sink = 0;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, uint32_t) = 0x1100;
    recover(pcm + 256, 128, 48000);
    assert(pcm[256] == 16384 && !remaining);
    ++*count;
    recover(pcm + 256, 1, 48000);
    assert(!pcm[256] && remaining == 127);
    startup_select(4);
    recover(pcm + 258, 1, 48000);
    assert(pcm[258] == 16384 && !remaining && n == 12);
    sink = record;
    n = 0;
    startup_select(5);
    startup_format(96000, 24, 48000);
    assert(startup_measuring);
    startup_fetch(12345, 40, 1);
    startup_fetch(512, 10, 0);
    startup_prepared(24000, 70);
    startup_prepared(24100, 30);
    assert(!startup_measuring && n == 8);
    assert(kinds[2] == STARTUP_SOURCE_FORMAT && args[2] == ((24u << 24) | 96000));
    assert(kinds[4] == STARTUP_PREPARE_FRAMES && args[4] == 48100);
    assert(args[5] == 50 && args[6] == 30 && args[7] == 50);
    sink = 0;
    now = UINT32_MAX - 100000;
    CpuSpeed_state[CpuSpeedState_requests / 4] = 1;
    CpuSpeed_level = CpuSpeed_state[CpuSpeedState_queue_level / 4] = 3;
    startup_boost();
    assert(hold == 250);
    sample(300);
    sample(200);
    assert(!changes);
    sample(800);
    sample(480);
    assert(CpuSpeed_level == 2);
    sample(500);
    assert(CpuSpeed_level == 2);
    sample(400);
    assert(CpuSpeed_level == 1);
    now += 100000;
    hold = 0;
    sample(300);
    assert(power.limit == 0 && hold == 250 && changes == 2);
    CpuSpeed_level = 0;
    for (int i = 0; i < 61; i++)
        sample(900);
    assert(power.limit == 1);
    CpuSpeed_level = CpuSpeed_state[CpuSpeedState_queue_level / 4] = 3;
    CpuSpeed_state[CpuSpeedState_requests / 4] = 0;
    sample(480);
    assert(CpuSpeed_state[CpuSpeedState_queue_level / 4] == 3 && changes == 2);
    CpuSpeed_state[CpuSpeedState_requests / 4] = 1;
    CpuSpeed_state[CpuSpeedState_queue_level / 4] = 0;
    sample(460);
    assert(!CpuSpeed_state[CpuSpeedState_queue_level / 4] && changes == 2);
    startup_boost();
    assert(!power.primed && power.limit == 3);
    return 0;
}
