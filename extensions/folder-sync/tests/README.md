Run `extensions/folder-sync/tests/check.sh` from the extensions repository. The default runs the host sanitizer suite, 256 edit/rescan pairs, the production-count fixtures and file/playlist limits. Use `quick` for the smaller CI suite.

- `vm` replays playlist moves, interrupted writes, marker loss, simulated eject and playback.
- `timing` measures import and two repeats with 15,000 generated FLACs and 300 covers.
- `all` rebuilds the extension and runs all three suites. Evidence goes in the workspace’s `output/folder-sync/`.

VM tests use the sibling RepriseVM and firmware builds, Python 3.11, APFS clones and mtools. Timing also needs FFmpeg. Set `FOLDER_SYNC_IMAGE` to a test image with empty Music and Playlists folders, no iTunes directory and matching extensions. For comparisons, set `FOLDER_SYNC_BASELINE` to the 0.1.12 RVX. The default image is `output/folder-sync/fixtures/empty.img`. Set `FOLDER_SYNC_FIRMWARE` to a matching `build/reprise.bin` to use another firmware checkout and its SDK. An explicit `SDK` takes precedence. Keep images and firmware outside Git.
