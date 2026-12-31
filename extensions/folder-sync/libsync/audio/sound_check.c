/* SPDX-License-Identifier: GPL-3.0-only */

#include "internal.h"

/* Gains in hundredths of a dB. */
#define MAX_GAIN 3000
#define R128_REFERENCE 500 /* R128 tags aim 5 dB below ReplayGain */

#define UNITY 1000 /* 0 dB */
#define MAX_SOUND_CHECK (UNITY * 1000u)
#define MAX_STORED UINT16_MAX /* the iPod keeps the low 16 bits */

/* A decimal number with up to two places in hundredths, the rest of the text in *text. */
static int parse_number(const uint8_t **text, const uint8_t *end, int32_t *value)
{
    const uint8_t *p = *text;
    int negative = 0, digits = 0, places = -1;
    int32_t number = 0;

    while (p < end && *p == ' ') {
        ++p;
    }
    if (p < end && (*p == '-' || *p == '+')) {
        negative = *p++ == '-';
    }
    for (; p < end; ++p) {
        if ((*p == '.' || *p == ',') && places < 0) {
            places = 0;
            continue;
        }
        if (*p < '0' || *p > '9') {
            break;
        }
        ++digits;
        if (places >= 2) {
            continue;
        }
        if (number > 1000000) {
            return 0;
        }
        number = number * 10 + (*p - '0');
        if (places >= 0) {
            ++places;
        }
    }
    for (int i = places < 0 ? 0 : places; i < 2; ++i) {
        number *= 10;
    }

    *text = p;
    *value = negative ? -number : number;
    return digits > 0;
}

static int at_end(const uint8_t *text, const uint8_t *end)
{
    while (text < end && *text == ' ') {
        ++text;
    }
    return text == end || !*text;
}

static int in_range(int32_t gain)
{
    return gain >= -MAX_GAIN && gain <= MAX_GAIN;
}

/* "-7.03 dB" */
static int replay_gain(const struct tags *t, int32_t *gain)
{
    const uint8_t *text = t->v[T_TRACK_GAIN];
    const uint8_t *end;

    if (text == NULL) {
        return 0;
    }
    end = text + t->n[T_TRACK_GAIN];
    if (!parse_number(&text, end, gain)) {
        return 0;
    }
    while (text < end && *text == ' ') {
        ++text;
    }
    if (end - text >= 2 && (text[0] | 32) == 'd' && (text[1] | 32) == 'b') {
        text += 2;
    }
    return at_end(text, end) && in_range(*gain);
}

/* A whole number of 1/256 dB, on top of the gain in the Opus header. */
static int r128_gain(const struct tags *t, int32_t *gain)
{
    const uint8_t *text = t->v[T_R128_GAIN];
    const uint8_t *end;

    if (text == NULL) {
        return 0;
    }
    end = text + t->n[T_R128_GAIN];
    if (!parse_number(&text, end, gain) || !at_end(text, end)) {
        return 0;
    }
    *gain = *gain / 256 + R128_REFERENCE;
    return in_range(*gain);
}

/* 1000 * 10^(-gain / 10) */
static uint32_t from_gain(int32_t gain)
{
    /* 10^(d / 10), 10^(d / 100) and 10^(d / 1000) with 24 fraction bits */
    static const uint32_t powers[3][10] = {
        {16777216, 21121264, 26590095, 33474947, 42142461, 53054215, 66791300, 84085265, 105857077,
         133266164},
        {16777216, 17168008, 17567902, 17977111, 18395852, 18824346, 19262821, 19711510, 20170650, 20640485},
        {16777216, 16815891, 16854656, 16893510, 16932454, 16971487, 17010610, 17049824, 17089128, 17128522},
    };
    uint32_t exponent = (uint32_t)(MAX_GAIN - gain);
    uint64_t value = powers[0][exponent / 100 % 10];

    value = value * powers[1][exponent / 10 % 10] >> 24;
    value = value * powers[2][exponent % 10] >> 24;
    for (uint32_t i = exponent / 1000; i; --i) {
        value *= 10;
    }
    return (uint32_t)((value + (1u << 23)) >> 24);
}

/* iTunNORM starts with the Sound Check values of the left and the right channel, in hexadecimal. */
static uint32_t itunes_norm(const struct tags *t)
{
    const uint8_t *text = t->v[T_ITUNES_NORM];
    const uint8_t *end;
    uint64_t left, right;

    if (text == NULL) {
        return 0;
    }
    end = text + t->n[T_ITUNES_NORM];
    if (!at_parse_hex(&text, end, &left) || text == end || *text != ' ' ||
        !at_parse_hex(&text, end, &right) || (text < end && *text != ' ' && *text)) {
        return 0;
    }
    if (left < right) {
        left = right;
    }
    return left <= MAX_SOUND_CHECK ? (uint32_t)left : 0;
}

/* The library's Sound Check value for the tags of a file, 0 without a usable one. */
uint32_t sound_check(const struct tags *t, int opus)
{
    int32_t gain;
    uint32_t value;

    if ((opus && r128_gain(t, &gain)) || replay_gain(t, &gain)) {
        value = from_gain(gain);
    } else {
        value = itunes_norm(t);
    }
    return value < MAX_STORED ? value : MAX_STORED;
}
