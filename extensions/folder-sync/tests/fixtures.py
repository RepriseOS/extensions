# SPDX-License-Identifier: GPL-3.0-only
"""Libraries of other programs and a TV episode."""

import struct


def record(tag, size, *fields):
    data = bytearray(size)
    struct.pack_into("<4sI" + "I" * len(fields), data, 0, tag, size, *fields)
    return data


def section(kind, body):
    return record(b"mhsd", 96, 96 + len(body), kind) + body


def library(podcast_group=False):
    tracks = section(1, record(b"mhlt", 92, 0))
    albums = section(4, record(b"mhla", 92, 0))
    lists = record(b"mhlp", 92, 1) + record(b"mhyp", 108, 108, 0, 0, 1)
    grouped = bytearray(lists)
    if podcast_group:
        struct.pack_into("<I", grouped, 8, 2)
        playlist = record(b"mhyp", 108, 108 + 76, 0, 1)
        struct.pack_into("<H", playlist, 0x2A, 1)
        grouped += playlist + record(b"mhip", 76, 76, 0, 0x100, 1, 0)
    data = tracks + albums + section(2, lists) + section(3, grouped)
    return record(b"mhbd", 244, len(data) + 244, 0, 0x19, 4) + data


def desktop_library(count, padding):
    tracks = record(b"mhlt", 92, count)
    for i in range(1, count + 1):
        strings = bytearray()
        for kind, value in (
            (1, f"Song {i:05}"),
            (8, "a" * padding),
            (2, f":iPod_Control:Music:F00:{i:05}.mp3"),
        ):
            text = value.encode("utf-16le")
            strings += record(b"mhod", 24, 40 + len(text), kind)
            strings += struct.pack("<4I", 1, len(text), 1, 0) + text
        row = record(b"mhit", 624, 624 + len(strings), 3, i)
        struct.pack_into("<Q", row, 0x70, i + 100)
        tracks += row + strings
    base = library()
    result = base[:244] + section(1, tracks) + base[244 + 96 + 92 :]
    struct.pack_into("<I", result, 8, len(result))
    return result


def listed_library(count, items, size):
    """A desktop library whose master playlist lists its first tracks without item IDs."""
    data = desktop_library(count, 1)
    rows = b"".join(
        bytes(record(b"mhip", 76, size, 1, 0, 0, i + 1)) + bytes(size - 76) for i in range(items)
    )
    out = data[:244]
    pos = 244
    while pos < len(data):
        length, kind = struct.unpack_from("<II", data, pos + 8)
        part = bytearray(data[pos : pos + length])
        if kind in (2, 3):
            struct.pack_into("<I", part, 8, length + len(rows))
            struct.pack_into("<I", part, 96 + 92 + 8, 108 + len(rows))
            struct.pack_into("<I", part, 96 + 92 + 16, items)
            part += rows
        out += part
        pos += length
    out = bytearray(out)
    struct.pack_into("<I", out, 8, len(out))
    return out


def box(tag, body):
    return struct.pack(">I4s", 8 + len(body), tag) + body

def episode(profile):
    header = box(b"mvhd", bytes(12) + struct.pack(">II", 1000, 360000) + bytes(12))
    sample = bytearray(98)
    struct.pack_into(">I4s", sample, 0, 98, b"avc1")
    struct.pack_into(">HH", sample, 32, 640, 480)
    struct.pack_into(">I4s4B", sample, 86, 12, b"avcC", 1, profile, 0, 30)
    return box(b"moov", header + box(b"stsd", bytes(8) + sample))
