# Folder Sync catalog reader

The reader walks an uncompressed little-endian iTunesDB. It exposes each track's
record span, ID, modification word, file size and location. It decodes type 2
UTF-16LE locations to relative UTF-8 paths. A missing location yields an empty
path. An unsupported encoding or unsafe path rejects the read. The reader skips
other datasets and does not authenticate the database.

## Cache contract

The Folder Sync Index (`.fsi`) is a private, disposable file.
The device adapter uses `rv_cache_open` for `catalog.fsi` in
`/Reprise/Cache/Extensions/<id>/`. Cores without the cache API read the
database directly. The caller supplies a unique generation for an immutable
snapshot on one volume. Pass NULL if that cannot be established. Size or
coarse modification time alone cannot identify a snapshot.

A cache contains a version, database size and generation, followed by track
records in database order and a footer with the record count and Adler-32.
The checksum detects accidental damage. It cannot establish trust. Records
are hints for locating source data. Verify the source before applying edits.
A cache hit says nothing about changes to media files.

The caller supplies aligned scratch space and a visitor. Copy anything needed
after the callback returns. Keep all effects provisional until COMPLETE. The
adapter calls restart to discard provisional results before retrying from the
database. On cancellation or database failure the caller discards the results.
The cache may be deleted at any time. It holds no user settings or history.

## Host checks

Run `python3 check.py` for AddressSanitizer and UndefinedBehaviorSanitizer.
Pass the pinned RVX SDK directory as `python3 check.py "$SDK"` to include
the device adapter tests with simulated cache and database failures.
Run `BENCH=1 python3 check.py` for median elapsed times including process
startup. The comparison covers database traversal and cache traversal only.

Build the inspection utility with
`cc -std=c11 -O2 catalog.c inspect.c -o /tmp/folder-inspect`.
Run `/tmp/folder-inspect iTunesDB "$(mktemp -d)" /path/to/volume`.
Reuse the same private directory to exercise the cache. The utility replaces
`catalog.fsi` in that directory. It identifies host files by device, inode,
size and change time. The optional volume argument checks existing locations
for missing files and size differences without following symbolic links.

## References

The implementation is original GPL-3.0-only code. No upstream source is
vendored in this directory.

- [iOpenPod chunk definitions](https://github.com/TheRealSavi/iOpenPod/tree/a03fa8d44f1d90c7281723aa54321c08608937fe/src/iPodDB/iTunesDB/shared/chunk_defs)
  document the on-disk fields for mhbd, mhsd, mhit and mhod (GPL v3).
- [PodBox tagcache](https://github.com/anthonyfletcher/podbox/blob/781a0dc75fce73542e9c727a2e1886151037d132/apps-ipod/database/tagcache.c)
  describes optional in-memory path indexing and disk lookup (GPL v2 or later).
- [RepriseOS file services](https://github.com/RepriseOS/repriseos/blob/85dc7311492ccb8ce59f60b967b0458f5be93b64/rvx-sdk/docs/files.md)
  define cache ownership and file operations.
