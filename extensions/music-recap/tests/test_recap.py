# SPDX-License-Identifier: GPL-3.0-only
"""Small, in-memory iTunesDB cases for the same scanner that runs on-device."""

import datetime
import struct
import subprocess
import sys


def put(data, pos, *values):
    struct.pack_into("<" + "I" * len(values), data, pos, *values)


def chunk(tag, size, payload=b"", kind=0):
    data = bytearray(size)
    data[:4] = tag
    put(data, 4, size, size + len(payload), kind)
    return data + payload


def tag(kind, text, utf8):
    data = text.encode("utf8" if utf8 else "utf-16le")
    return chunk(
        b"mhod", 24, struct.pack("<4I", 2 if utf8 else 1, len(data), 0, 0) + data, kind
    )


def song(
    name="Sun",
    plays=0,
    artist="Star",
    year=2015,
    skips=0,
    date=None,
    kind=1,
    utf8=False,
):
    payload = tag(1, name, utf8) + tag(4, artist, utf8)
    data = chunk(b"mhit", 624, payload, 2)
    put(data, 0x34, year)
    last = (
        (datetime.date(*date) - datetime.date(1904, 1, 1)).days * 86400 if date else 0
    )
    put(data, 0x50, plays, plays, last)
    put(data, 0x9C, skips)
    put(data, 0xD0, kind)
    return data


def library(*songs):
    for i, data in enumerate(songs):
        put(data, 0x70, i + 1, 0xABCDEF01)
    listing = chunk(b"mhlt", 92, b"".join(songs))
    put(listing, 8, len(songs))
    return chunk(b"mhbd", 244, chunk(b"mhsd", 96, listing, 1))


cases = 0


def check(db, contains=(), absent=(), invalid=False):
    global cases
    r = subprocess.run([sys.argv[1]], input=db, capture_output=True)
    assert r.returncode == int(invalid), (r.returncode, r.stderr)
    text = r.stdout.decode()
    assert invalid or not r.stderr, r.stderr
    if not invalid:
        pages = [line for line in text.splitlines() if not line.startswith("  ")]
        assert 1 <= len(pages) <= 10
        assert all(line.split()[0].isdigit() for line in pages)

    for part in contains:
        assert part in text, (part, text)
    for part in absent:
        assert part not in text, (part, text)
    cases += 1
    return text


podcast = song("podcast", 300, kind=4, skips=600)
check(library(), ["NO MUSIC YET"], ["0 plays"])
check(library(podcast), ["NO MUSIC YET"])
check(library(song(), podcast), ["0 plays", "awkward"], ["podcast", "SKIPPED"])
check(library(song("Rock ’n’ Roll 🎵", 1)), ["YOUR FIRST PLAY", "Rock ’n’ Roll 🎵"])
check(
    library(song("Stars & Stripes ★", 3, utf8=True), song(plays=2)),
    ["5 plays", "Stars & Stripes ★", "3 of your 5 plays."],
)
check(library(song(plays=3), song(plays=3)), ["6 plays"], ["EARLY FAVOURITE"])
check(
    library(song(plays=11, year=0, artist="")),
    ["2026", "100%", "2027"],
    ["DECADE", "ARTIST", "SKIPPED", "TOP FIVE", "FORGOTTEN"],
)
check(
    library(song("", 100, skips=47, date=(2026, 6, 5)), podcast),
    [
        "Untitled song",
        "100 plays.",
        "Make up your mind.",
        "47 skips.",
        "bonus tracks",
        "One song.",
    ],
    ["podcast", "600 skips", "SKIPPED", "FORGOTTEN", "first note"],
)
check(
    library(song(plays=99, date=(2026, 7, 5)), *[song() for _ in range(10)]),
    ["9%", "whole library"],
    ["FORGOTTEN", "backwards"],
)
check(
    library(song(plays=10, date=(2027, 1, 1)), *[song() for _ in range(9)]),
    ["10%"],
    ["whole library", "FORGOTTEN"],
)
check(
    library(
        song("A", 6, "One", 2010),
        song("B", 7, "Two", 2024),
        song("C", 5, "One", 2018, skips=1),
    ),
    [
        "11 plays.",
        "2010s",
        "around 2010",
        "SONG | B",
        "One for each ear.",
        "YOUR TOP SONGS",
    ],
    ["TOP FIVE", "0 plays", "SKIPPED"],
)
check(
    library(*[song("Track " + str(i), i, "Artist " + str(i)) for i in range(1001)]),
    [
        "Track 1000 1000 plays",
        "Track 996 996 plays",
        "1000 | Even the poster",
        "Click Wheel",
        "99%",
    ],
    ["Track 995 995 plays"],
)
check(library(song(plays=7)), ["One song.", "AN EARLY FAVOURITE"], ["7 of your"])
check(
    library(song(plays=1), song(plays=1)),
    ["Still taking requests."],
    ["EARLY FAVOURITE"],
)
check(
    library(*[song(plays=1, artist=str(i)) for i in range(10)]),
    ["A FEW OF YOUR FAVOURITES", "1 play"],
    ["MOST PLAYED", "TOP ARTIST"],
)
check(library(song(plays=5), song(plays=5)), ["JOINT FAVOURITE", "two favourites"])
check(library(song(plays=7), song(plays=6)), ["Won by a single spin."])
check(library(song(plays=500)), ["Does it still surprise you?"])
for plays in (100, 499):
    check(library(song(plays=plays)), ["You'd know it from the first note."])
check(library(song(plays=99)), ["Go on. Make it 100."])
check(library(song(plays=24), song(plays=18), song(plays=13)), ["Zero skips."])
check(library(song(plays=25), song(plays=17)), ["The rest can wait"])
check(
    library(song(plays=10), song(plays=4), song(plays=4), song(plays=4)), ["binoculars"]
)
check(library(song(plays=9), song(plays=6)), ["A favourite in the making."])

for skips in range(4):
    check(library(song(plays=10), song(skips=skips)), absent=["SKIPPED", "skips."])
check(library(song(plays=20, skips=4)), ["Make up your mind."], ["SKIPPED"])
check(library(song(plays=10, skips=5), song(skips=5)), absent=["SKIPPED", "Make up"])
for plays, skips, message in [
    (0, 4, "Maybe give it a chance?"),
    (0, 9, "Maybe give it a chance?"),
    (1, 4, "Maybe next time."),
    (4, 4, "coin toss"),
    (8, 4, "in the mood"),
    (0, 10, "delete it"),
    (11, 10, "It's complicated."),
]:
    check(
        library(song(plays=20), song("Side B", plays, skips=skips)),
        ["MOST SKIPPED SONG | Side B", message],
    )

for percent, line in [
    (1, "whole library"),
    (10, "scratching"),
    (25, "quarter down"),
    (28, "72 songs still waiting"),
    (33, "two thirds"),
    (34, "two thirds"),
    (48, "flip the tape"),
    (50, "flip the tape"),
    (52, "flip the tape"),
    (66, "Two thirds"),
    (74, "Three quarters"),
    (80, "hidden gems"),
    (90, "10 songs to go"),
    (95, "Just 5 left"),
    (99, "One song left."),
    (100, "bonus tracks"),
]:
    check(
        library(*[song(plays=10 if i < percent else 0) for i in range(100)]),
        [str(percent) + "%", line],
    )

for n, line in [
    (2, "each ear"),
    (3, "taxi"),
    (5, "encore"),
    (20, "bigger stage"),
    (100, "festival."),
    (500, "Click Wheel."),
]:
    check(library(*[song(plays=i + 5, artist=str(i)) for i in range(n)]), [line])
check(
    library(song(plays=10, artist="A"), song(plays=10, artist="B")),
    ["TIED FOR TOP ARTIST", "Double bill."],
)
check(
    library(song(plays=11, artist="A"), song(plays=10, artist="B")),
    ["One play ahead of B."],
)
check(
    library(*[song(plays=3) for _ in range(10)], song(plays=2, artist="Guest")),
    ["You played all 10 songs.", "Even the deep cuts."],
)
check(
    library(*[song(plays=3) for _ in range(10)], song(), song(plays=2, artist="Guest")),
    ["Other artists are"],
    ["You played all"],
)
check(library(*[song(plays=i + 1) for i in range(5)]), ["ONE ARTIST, FIVE SONGS"])
check(
    library(*[song(plays=i + 2) for i in range(5)], song(plays=1, artist="Guest")),
    ["Your top five. | Their greatest hits.", "YOUR TOP FIVE SONGS"],
    ["ONE ARTIST, FIVE SONGS"],
)
check(
    library(
        *[song(plays=5) for _ in range(5)],
        *[song(plays=4, artist="Guest") for _ in range(7)],
    ),
    ["YOUR TOP ARTIST | Guest", "ONE ARTIST, FIVE SONGS"],
    ["Their greatest hits."],
)
check(
    library(
        *[song(plays=i + 1) for i in range(4)],
        song(plays=5, artist="Guest"),
        song(),
        song(),
    ),
    ["Save a spot for someone new."],
)
check(
    library(*[song(plays=i + 1, artist=str(i)) for i in range(5)]),
    ["FIVE SONGS, FIVE ARTISTS"],
)

for date, line in [
    ((2026, 6, 15), "Fancy another spin?"),
    ((2025, 12, 16), "11 months ago"),
    ((2025, 12, 15), "Happy anniversary."),
    ((2025, 11, 15), "13 months of silence"),
    ((2024, 12, 15), "Last played in 2024."),
    ((2024, 2, 29), "Last played in 2024."),
]:
    check(
        library(song(plays=30), song("Old", 10, date=date)),
        ["FORGOTTEN FAVOURITE | Old", line],
    )
for date in [(2026, 6, 16), (2027, 1, 1), None]:
    check(library(song(plays=30), song(plays=5, date=date)), absent=["FORGOTTEN"])
for month, gap in [(11, "1 month"), (8, "4 months")]:
    check(
        library(song(plays=127, date=(2026, month, 15))),
        [f"MOST PLAYED SONG | Sun | 127 plays. | Last played {gap} ago."],
    )
check(
    library(song(plays=70, date=(2026, 6, 1)), song("Old", 50, date=(2026, 5, 1))),
    [
        "70 plays. | Last played 6 months ago.",
        "FORGOTTEN FAVOURITE | Old",
        "Remember this one?",
    ],
)
check(library(song(plays=10, year=1980), song(plays=10, year=2004)), ["1980s & 2000s"])
check(library(song(plays=20, year=1991), song(plays=10, year=2004)), ["heart in 1991"])
for count, word in [
    (4, "Four"),
    (5, "Five"),
    (10, "Ten"),
    (11, "Eleven"),
    (23, "Twenty-three"),
]:
    check(
        library(*[song(plays=count + 4 - i, year=2020 - i * 10) for i in range(count)]),
        [f"YOUR FAVOURITE DECADE | 2020s | {word} decades of music. | This one won."],
    )
full = check(
    library(
        song("A", 30, "One"),
        song("B", 20, "Two", skips=11, date=(2025, 12, 1)),
        song("C", 15, "Three", date=(2026, 3, 1)),
        song("D", 10, "Four"),
        song("E", 8, "Five"),
    ),
    ["MOST SKIPPED SONG | B", "FORGOTTEN FAVOURITE | C"],
)
assert sum(not line.startswith("  ") for line in full.splitlines()) == 10

# An unusable title still leaves the statistics readable.
db = library(song("Broken title", 12))
put(db, 432 + 624 + 28, 0xFFFFFFFF)
check(db, ["Untitled song", "12 plays"], ["Broken title"])
for offset in (
    4,
    8,
    244 + 8,
    244 + 96 + 4,
    244 + 96 + 8,
    432 + 4,
    432 + 8,
    432 + 624 + 8,
):
    db = library(song(plays=12))
    put(db, offset, 0xFFFFFFFF)
    check(db, invalid=True)
for cut in (0, 4, 245, 431, 433, 700):
    check(library(song())[:cut], invalid=True)
print(f"{cases} library checks passed")

# Compare the entire deck after each recovery, including per-page playback IDs.
large = library(
    *[song("Song " + str(i), i + 1, "Artist " + str(i)) for i in range(600)]
)
baseline = subprocess.check_output([sys.argv[1]], input=large)


def simulate(fault, opens, message=None):
    result = subprocess.run([sys.argv[1], fault], input=large, capture_output=True)
    assert result.returncode == int(bool(message)), (fault, result.stderr)
    assert f"opens={opens} ".encode() in result.stderr, result.stderr
    if message:
        assert message.encode() in result.stderr, result.stderr
    elif fault != "cancel":
        assert result.stdout == baseline, fault


simulate("partial", 1)
simulate("cancel", 1)
for fault in (
    "open-once",
    "seek-once",
    "read-once",
    "zero-once",
    "bad-header-once",
    "bad-track-once",
):
    simulate(fault, 2)
for fault, message in [
    ("open-error", "Open failed"),
    ("size-error", "Size failed"),
    ("seek-error", "Seek "),
    ("read-error", "Read "),
    ("zero", "Read "),
    ("eof", "Read "),
]:
    simulate(fault, 2, message)
simulate("oom", 0, "Not enough memory.")
simulate("pool-oom", 1, "Not enough memory.")
print("16 reader fault and cleanup checks passed")
