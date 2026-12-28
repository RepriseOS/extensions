# SPDX-License-Identifier: GPL-3.0-only
"""The lz codec of the RepriseOS core: the bit layout in
core/runtime/loader/compression.c, which the appearance extension decodes on the
iPod. A copy of lz_encode and lz_decode in rvx-sdk/rvx.py; tests/test_bitmaps.py
pins the stream of a known input so the two copies cannot drift apart unnoticed.

Groups of a flag byte and up to 8 items, bit 0 first. A clear bit is a literal
byte. A set bit is a match of two bytes, LLLLDDDD DDDDDDDD: it copies L + 3
bytes from D + 1 bytes back in the output; L = 15 adds the following bytes to
the length while they are 255, and the first that is not. The stream carries
no length: a decoder stops when the output is full and the stream must end
there.
"""

from rvt import rvtfile

WINDOW = rvtfile.LZ_WINDOW
MIN_MATCH = rvtfile.LZ_MIN_MATCH
CHAIN = 512  # earlier positions tried per match search
LONG_MATCH = 273  # a match this long ends the search for a longer one


def lz_matches(data):
    """(length, distance) of the longest match at each position, or (0, 0)."""
    heads = {}
    matches = []
    length = distance = 0
    for i in range(len(data)):
        limit = len(data) - i
        # The match before goes on here, one byte shorter.
        length = max(length - 1, 0)
        if length < MIN_MATCH:
            length = distance = 0
        chain = heads.setdefault(data[i : i + MIN_MATCH], [])
        if limit >= MIN_MATCH:
            if length < LONG_MATCH:
                for j in reversed(chain[-CHAIN:]):
                    if i - j > WINDOW or length == limit:
                        break
                    if data[j + length] != data[i + length]:
                        continue
                    found = MIN_MATCH
                    while found < limit and data[j + found] == data[i + found]:
                        found += 1
                    if found > length:
                        length, distance = found, i - j
            chain.append(i)
        matches.append((length, distance))
    return matches


def lz_encode(data):
    """The shortest lz stream of these matches for `data`."""
    matches = lz_matches(data)
    # Bits from each position to the end: a literal takes 9, a match 17 and 8
    # for each further length byte.
    bits = [0] * (len(data) + 1)
    lengths = [1] * len(data)
    for i in range(len(data) - 1, -1, -1):
        bits[i] = bits[i + 1] + 9
        longest = matches[i][0]
        for length in (*range(MIN_MATCH, min(longest, LONG_MATCH) + 1), longest):
            if length < MIN_MATCH:
                continue
            cost = 17 + bits[i + length]
            if length >= MIN_MATCH + 15:
                cost += 8 * ((length - MIN_MATCH - 15) // 255 + 1)
            if cost < bits[i]:
                bits[i], lengths[i] = cost, length
    items = []
    i = 0
    while i < len(data):
        length, distance = lengths[i], matches[i][1]
        if length == 1:
            items.append(bytes((data[i],)))
        else:
            extra = length - MIN_MATCH
            nibble = min(extra, 15)
            match = bytes((nibble << 4 | (distance - 1) >> 8, (distance - 1) & 0xFF))
            if nibble == 15:
                extra -= 15
                match += b"\xff" * (extra // 255) + bytes((extra % 255,))
            items.append(match)
        i += length
    out = bytearray()
    for group in range(0, len(items), 8):
        chunk = items[group : group + 8]
        out.append(sum(1 << bit for bit, item in enumerate(chunk) if len(item) > 1))
        for item in chunk:
            out += item
    return bytes(out)


def lz_decode(stream, size):
    """`size` bytes decoded from an lz stream, which must end exactly there."""
    out = bytearray()
    at = 0
    try:
        while len(out) < size:
            flags = stream[at]
            at += 1
            for bit in range(8):
                if len(out) == size:
                    break
                if not flags >> bit & 1:
                    out.append(stream[at])
                    at += 1
                    continue
                high, low = stream[at], stream[at + 1]
                at += 2
                length = (high >> 4) + MIN_MATCH
                distance = ((high & 15) << 8 | low) + 1
                if high >> 4 == 15:
                    while True:
                        more = stream[at]
                        at += 1
                        length += more
                        if more != 255:
                            break
                if distance > len(out) or len(out) + length > size:
                    raise ValueError("lz match outside the output")
                for _ in range(length):
                    out.append(out[-distance])
    except IndexError:
        raise ValueError("lz stream ends early") from None
    if at != len(stream):
        raise ValueError("lz stream continues past its output")
    return bytes(out)
