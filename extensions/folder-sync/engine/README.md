# Folder Sync import

`sync.c` compares the library with the folders and writes a new library when
they differ. It reads the old library once, lists the folders that changed and
reads only new and changed files.

## Matching files and songs

`match.c` pairs files with the songs of the old library. A path matches without
regard to case or to how accents are spelled. A song whose file is gone can have
moved. It takes the file with the same name, size, time and parent folder, or
one with fewer of these in common, as long as only one song and one file fit. A
renamed file is found by its size and tags. Songs that look alike are never
paired, since their play counts would be mixed up.

A song stays when its file could be in a folder or a file that cannot be read.
Then the folders are not committed, so the next import looks again. An import
ends with an error when the Music folder is missing or has no songs left.

Songs without the mark of Folder Sync belong to another program and stay. When
that program dropped the marks, the last backup can prove which songs were ours.

## Covers

`covers.c` keeps ArtworkDB and the files with the pixels. A song shows the
picture inside it, or else `cover`, `folder`, `front` or `albumart` as JPEG or
PNG in its folder. A picture gets its ID when it is decoded, so the row of its
song is written once. Equal pictures share one ID. ArtworkDB is replaced after
the pixels and before the library, so a stop at any point leaves a pair that
fits.

`jpeg.c` decodes each block to the size that is needed. A cover of 1400 x 1400
pixels takes 76 KB of memory and one that was saved in several passes 820 KB.
`png.c` uses the zlib of the firmware. `scale.c` makes all sizes in one pass.

`art.c` decides which song needs which cover. A song without a cover yet is
read again when that failed before. An unchanged song is also checked again
when its image ID is absent from a readable ArtworkDB. If the index is missing
entirely, Folder Sync restores its covers from the media and folder pictures
it can still read.

## Playlists

`lists.c` reads M3U files and makes a playlist from each folder below
`Playlists`. An entry can be relative, absolute, a Windows path or a file URL. A
playlist keeps its songs when its file cannot be read or none of its entries has
a song. Its ID holds a hash of its path. A stamp tells whether its file changed.

## Folder reader

`fat.c` lists the folders of a FAT32 volume from its sectors. It gives each
entry's name, size, time and first cluster in one read. It never writes.

A listing also reports the sectors that own the folder. A change to an entry
changes one of them. A folder with an end mark in its last cluster owns its
clusters. A folder without one also owns the table sector of its last cluster,
since the next entry needs a new cluster.

`tree.c` keeps the folders that a sync depends on in one block of words. The
block is also its saved form. It holds each folder's place in the tree, the
sectors it owns and a hash of its entries. An update copies every folder
without a written block and lists the others. A folder that cannot be read
stays marked until a later listing works.

`writes.c` records the blocks a computer wrote. A full record joins ranges, so
it can name blocks nobody wrote. It never leaves out a written block.

## Song tags

`tags_read` reads the tags of a song, the place of its cover and its Sound Check
value. It reads the start and the end of the file through one 16 KB window. For
MP3 it also sets the length and the padding for gapless playback.

`song.c` opens a file once for its tags and its length. MP3, M4A, WAV and AIFF
are known by name. Every other file that a format extension claims is a song
too, so a new extension needs no change here. `codec_inspect` gives its length
and says whether it plays. It tells a song that cannot play from a failed read,
and a failed read is tried again at the next sync.

The content of such a file says what kind of tags it has: ID3v2 at the start,
APE or ID3v1 at the end, FLAC, Ogg, WAV or AIFF. A format with other tags
registers a reader with `codec_bind_tags`. Codec before 0.2.10 has neither call.
Its `codec_probe` still gives the length.

## Writing the library

`writer.c` makes the new iTunesDB in one pass. Songs that stay go straight from
the old file to the new one. A new song is read, built by `row.c` and written at
once. Memory holds the ID, the numbers and the sort keys of each song, about
200 bytes with all lists. Songs, playlists and sections of other programs are
copied as they are. A deleted song leaves their playlists too.

`order.c` makes the ten sorted lists. It keeps each text once, sorts all texts
once and builds every list from that in linear time. Sort type 36 keeps each
album together and uses its representative's album artist and album name,
with disc and track numbers ordering the songs. If a separate program's
album representative no longer belongs to the album, Folder Sync uses the
lowest surviving persistent song ID.

## Putting the library in place

`install.c` reads the new file back and compares it with what was written. It
signs the file with the firmware's own key function and SHA-1. Then it renames
the old library to `iTunesDB.rfs-old` and the new one to `iTunesDB`. The play
counts wait in `Play Counts.rfs-pending` until the new library is in place,
since it already holds them.

`library_recover` runs before each import. It ends or takes back an import that
was interrupted at any of these steps. The file names are those of Folder Sync
0.1. It changes nothing when play counts have lost their library.

`files.c` does this with the firmware's file calls. It never takes a failed
open for a missing file. It has the firmware write what it holds back before a
file is read again.

## After an eject

`folders.c` answers whether an import has work. The main module passes it every
disk command of a computer. After the eject it loads the saved tree and lists
the folders with a written block. It lists every folder when it is not certain:
after a restart, an unknown command, a changed disk layout or a damaged tree.
It finds changes that a computer made. A manual sync asks for every folder, so
that it also finds files that the iPod itself wrote.

`hfs.c` lists the folders of an iPod that a Mac formatted. It asks the HFS+
driver of the firmware. All names are in one catalog there, so a write to the
catalog has every folder listed, and none otherwise.

An import commits the tree once the library is saved. A failed import does not,
so the next one finds the same changes.

Tests are described in [`../tests/README.md`](../tests/README.md).

## References

The code is GPL-3.0-only and contains no source of other projects. These
describe the file format:

- [iOpenPod chunk definitions](https://github.com/TheRealSavi/iOpenPod/tree/a03fa8d44f1d90c7281723aa54321c08608937fe/src/iPodDB/iTunesDB/shared/chunk_defs)
  document the on-disk fields for mhbd, mhsd, mhit and mhod (GPL v3).
- [libgpod's iTunesDB writer](https://github.com/fadingred/libgpod/blob/4a8a33ef4bc58eee1baca6793618365f75a5c3fa/src/itdb_itunesdb.c)
  shows the record layouts and the sorted lists (LGPL v2.1 or later).
- [PodBox tagcache](https://github.com/anthonyfletcher/podbox/blob/781a0dc75fce73542e9c727a2e1886151037d132/apps-ipod/database/tagcache.c)
  describes optional in-memory path indexing and disk lookup (GPL v2 or later).
- [iOpenPod sort type 36 research](https://github.com/TheRealSavi/iOpenPod/blob/a03fa8d44f1d90c7281723aa54321c08608937fe/docs/research/itunesdb-sort-36.md)
  describes the album traversal index. [iOpenPod's album writer](https://github.com/TheRealSavi/iOpenPod/blob/a03fa8d44f1d90c7281723aa54321c08608937fe/src/iPodDB/library/_hidden_writing.py)
  documents the representative fallback carried into this writer.
