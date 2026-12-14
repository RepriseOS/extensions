/* SPDX-License-Identifier: GPL-3.0-only */

#include "bidi.h"
#include "script_table.h"
#include <SheenBidi/SheenBidi.h>

/* The combining marks (Mn, Mc, Me) as ranges: first << 8 | count - 1,
 * from tools/make_marks.py. */
static const uint32_t marks[] = {
#include "marks.inc"
};

static int is_mark(SBCodepoint cp)
{
    unsigned low = 0, high = sizeof marks / sizeof *marks;
    while (low < high) {
        unsigned mid = low + (high - low) / 2;
        uint32_t first = marks[mid] >> 8, last = first + (marks[mid] & 0xff);
        if (cp < first)
            high = mid;
        else if (cp > last)
            low = mid + 1;
        else
            return 1;
    }
    return 0;
}

static int append(char **output, const char *end, const char *start, size_t size)
{
    if (size > (size_t)(end - *output))
        return 0;
    while (size--)
        *(*output)++ = *start++;
    return 1;
}

static int append_mirror(char **output, const char *end, SBCodepoint cp)
{
    if (cp <= 0x7f) {
        char byte = (char)cp;
        return append(output, end, &byte, 1);
    }
    unsigned width = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    char bytes[4];
    for (unsigned i = width - 1; i > 0; --i) {
        bytes[i] = (char)(0x80 | (cp & 0x3f));
        cp >>= 6;
    }
    bytes[0] = (char)((0xf0 << (4 - width)) | cp);
    return append(output, end, bytes, width);
}

static int append_sequence(const SBCodepointSequence *sequence, SBUInteger first,
                           SBUInteger limit, int rtl, char **output, const char *end)
{
    const char *text = sequence->stringBuffer;
    while (first < limit) {
        SBUInteger next = first;
        SBCodepoint cp = SBCodepointSequenceGetCodepointAt(sequence, &next);
        if (next <= first || next > limit)
            return 0;
        /* Having resolved their effect, keep directional controls away from
         * Apple's glyph lookup. Preserve joiners and other format characters. */
        if (cp != 0x061c && cp != 0x200e && cp != 0x200f &&
            !(cp >= 0x202a && cp <= 0x202e) && !(cp >= 0x2066 && cp <= 0x2069)) {
            SBCodepoint mirror = rtl ? SBCodepointGetMirror(cp) : 0;
            if (!mirror) {
                if (!append(output, end, text + first, next - first))
                    return 0;
            } else if (!append_mirror(output, end, mirror)) {
                return 0;
            }
        }
        first = next;
    }
    return 1;
}

static int append_run(const SBCodepointSequence *sequence, const SBRun *run,
                      char **output, const char *end)
{
    SBUInteger limit = run->offset + run->length;
    if (!(run->level & 1))
        return append_sequence(sequence, run->offset, limit, 0, output, end);

    /* Walk RTL runs backwards by base-plus-mark cluster. */
    while (limit > run->offset) {
        SBUInteger first = limit;
        SBCodepoint cp;
        do {
            SBUInteger previous = first;
            cp = SBCodepointSequenceGetCodepointBefore(sequence, &first);
            if (first >= previous || first < run->offset)
                return 0;
        } while (first > run->offset && is_mark(cp));
        if (!append_sequence(sequence, first, limit, 1, output, end))
            return 0;
        limit = first;
    }
    return 1;
}

static int append_line(SBAlgorithmRef algorithm, const SBCodepointSequence *sequence,
                       SBUInteger offset, SBUInteger length, char **output,
                       const char *end)
{
    SBParagraphRef paragraph =
        SBAlgorithmCreateParagraph(algorithm, offset, length, SBLevelDefaultLTR);
    if (!paragraph)
        return 0;

    SBLineRef line = SBParagraphCreateLine(paragraph, offset, length);
    int success = line != NULL;
    if (line) {
        const SBRun *runs = SBLineGetRunsPtr(line);
        SBUInteger count = SBLineGetRunCount(line);
        for (SBUInteger i = 0; i < count && success; ++i)
            success = append_run(sequence, &runs[i], output, end);
        SBLineRelease(line);
    }
    SBParagraphRelease(paragraph);
    return success;
}

size_t bidi_rtl_length(const char *text, size_t capacity)
{
    if (!text || !capacity)
        return 0;

    size_t length = 0;
    int rtl = 0;
    for (; length < capacity && text[length]; ++length) {
        unsigned lead = (unsigned char)text[length];
        if (rtl || lead < 0xc0)
            continue;
        unsigned width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        uint32_t cp = lead & (0x7f >> width);
        unsigned i = 1;
        for (; i < width && length + i < capacity; ++i) {
            unsigned byte = (unsigned char)text[length + i];
            if ((byte & 0xc0) != 0x80)
                break;
            cp = cp << 6 | (byte & 0x3f);
        }
        int script = i == width ? script_of(cp) : -1;
        rtl = script >= 0 && scripts[script].rtl;
    }
    return rtl && length < capacity ? length : 0;
}

const char *bidi_visual(const char *text, char *output, size_t capacity)
{
    size_t length = bidi_rtl_length(text, capacity);
    if (!length)
        return text;

    SBCodepointSequence sequence = {SBStringEncodingUTF8, text, length};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
    if (!algorithm)
        return text;

    char *position = output;
    const char *end = output + capacity - 1;
    int success = 1;
    for (SBUInteger first = 0; first < length && success;) {
        SBUInteger span, separator;
        SBAlgorithmGetParagraphBoundary(algorithm, first, length - first, &span,
                                        &separator);
        SBUInteger count = span - separator;
        if (!span) {
            success = 0;
            break;
        }
        success = (!count ||
                   append_line(algorithm, &sequence, first, count, &position, end)) &&
                  append(&position, end, text + first + count, separator);
        first += span;
    }
    SBAlgorithmRelease(algorithm);
    *position = 0;
    return success ? output : text;
}

int bidi_starts_rtl(const char *text, size_t capacity)
{
    size_t length = 0;
    while (length < capacity && text[length])
        ++length;
    SBCodepointSequence sequence = {SBStringEncodingUTF8, text, length};
    unsigned isolates = 0;
    for (SBUInteger index = 0; index < length;) {
        SBCodepoint cp = SBCodepointSequenceGetCodepointAt(&sequence, &index);
        SBBidiType type = SBCodepointGetBidiType(cp);
        if (type == SBBidiTypeB)
            break;
        if (type == SBBidiTypeLRI || type == SBBidiTypeRLI || type == SBBidiTypeFSI)
            ++isolates;
        else if (type == SBBidiTypePDI && isolates)
            --isolates;
        else if (!isolates &&
                 (type == SBBidiTypeL || type == SBBidiTypeR || type == SBBidiTypeAL))
            return type != SBBidiTypeL;
    }
    return 0;
}

const char *bidi_skip_cluster(const char *text, size_t length)
{
    SBCodepointSequence sequence = {SBStringEncodingUTF8, text, length};
    SBUInteger end = 0;
    SBCodepointSequenceGetCodepointAt(&sequence, &end);
    for (SBUInteger next = end; next < length;) {
        SBCodepoint cp = SBCodepointSequenceGetCodepointAt(&sequence, &next);
        if (!is_mark(cp))
            break;
        end = next;
    }
    return text + end;
}
