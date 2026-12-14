# RepriseOS extensions

This repository hosts the source for these RepriseOS extensions and accepts proposals for the extension catalog.

- [Appearance](extensions/appearance/) adds Dark Mode with Auto, accent colours and themes from `/Reprise/Themes` that recolour the screens and replace the artwork.
- [Battery Percentage](extensions/battery-percentage/) shows the battery charge percentage beside the status bar battery icon, shifting the playback and hold icons and following Light Mode, Dark Mode and custom themes.
- [Balance](extensions/balance/) adjusts the volume of the left and right channels independently of the main volume.
- [Night Shift](extensions/night-shift/) warms the display, by hand or from sunset to sunrise. Its row sits in the Appearance menu when that extension runs.
- [Playback Log](extensions/playback-log/) records listening history for scrobbling and optional detailed reports.
- [Album Artists](extensions/album-artists/) lists the library by Album Artist, with the Artist as the fallback, and makes one row of an album and its Album Artist in every album list.
- [File Info](extensions/file-info/) shows an item's tags and file properties from its context menu.
- [Playback Queue](extensions/playback-queue/) adds Play Next, Play Last and an Up Next screen to edit the queue.
- [Crossfeed](extensions/crossfeed/) blends a little of each stereo channel into the other for headphone listening. It uses the included [DSP library](extensions/dsp/).
- [Equalizer](extensions/equalizer/) runs the EQ presets without distortion and adds a Custom preset with five bands. It uses the included [DSP library](extensions/dsp/).
- [Channels](extensions/channels/) narrows or widens the stereo image, or plays mono, one channel in both ears, karaoke or swapped channels.
- [Compressor](extensions/compressor/) turns loud passages down so quiet ones stay audible. It uses the included [DSP library](extensions/dsp/).
- [Surround](extensions/surround/) widens the stage for headphones by delaying the right channel outside a band that stays in place. It uses the included [DSP library](extensions/dsp/).
- [Bass Enhancement](extensions/bass-enhancement/) fills out the bass and clears the mids with five fixed filters at a chosen strength. It uses the included [DSP library](extensions/dsp/).
- [Fatigue Reduction](extensions/fatigue-reduction/) takes the edge off the upper mids and treble in three strengths for long listening. It uses the included [DSP library](extensions/dsp/).
- [Sound Menu](extensions/sound-menu/) adds Settings > Sound with Apple's Volume Limit, EQ and Sound Check rows and the audio extensions' rows after them.
- [Clicker Modes](extensions/clicker-modes/) lets Settings > Clicker choose the speaker, the headphones, both or off.
- [iAP Auth Bypass](extensions/iap-auth-bypass/) lets accessories use authentication-gated iAP commands without an Apple authentication chip.
- [EU Volume Limit](extensions/eu-volume-limit/) gives an EU iPod the full volume of other iPods when its limit switch is off.
- [Homebrew](extensions/homebrew/) lists apps and games from `/Reprise/Apps` and `/Reprise/Games` under Extras and starts them without an Apple signature.
- [Sleep Timer](extensions/sleep-timer/) sets Apple's sleep timer from the Now Playing context menu and shows the minutes left in Now Playing.
- [Fast Seek](extensions/fast-seek/) makes seeks in long AAC and Apple Lossless files jump close to the target.
- [Long Audio Fix](extensions/long-audio-fix/) plays AAC and Apple Lossless files longer than 13.5 hours to the end.
- [Chapter Menu](extensions/chapter-menu/) lists the chapters of a podcast or iTunes U episode, or of the playing track, in its context menu and jumps to one.
- [Chapter Marks](extensions/chapter-marks/) leaves the chapter marks off the Now Playing bar when there are too many to tell apart.
- [Progress Indicator](extensions/progress-indicator/) shows a half-filled status circle for partially played podcasts and iTunes U items.
- [Cover Grid](extensions/cover-grid/) shows albums as a grid of covers, from a row in Music after Cover Flow and on the main menu.
- [Library Sorting](extensions/library-sorting/) adds Settings > Sorting to order Cover Flow, the album lists, Songs, Audiobooks, Movies and Music Videos by name, artist, album, year or last added.
- [Extension Info](extensions/extension-info/) lists the installed extensions in Settings > Extensions with their state and memory. It also shows how the iPod's memory is used.
- [USB Debug](extensions/usb-debug/) lets a computer inspect and control the iPod over USB with `reprise debug`, for developers. Its Debugging row in Settings turns it on. Its Disk Mode row lets the iPod sync while Debugging is on.
- [Languages](extensions/languages/) adds languages Apple lacks to Settings > Language, and regional variants of Apple's languages. Apple's menus, the core and the extensions switch to the chosen language.
- [Scripts](extensions/scripts/) draws the scripts Apple's fonts lack, in Apple's menus, song lists, Cover Flow, Now Playing and File Info. It draws Hebrew, right to left. With Languages installed, Settings > Language offers Hebrew. New scripts are added to Scripts, as its [Adding a script](extensions/scripts/README.md#adding-a-script) section describes.
- [Codec](extensions/codec/) is the library the format extensions share. It plays their files through Apple's player, with seeking, the volume, the EQ and the audio extensions as for any other track.
- [FLAC](extensions/flac/) plays FLAC files, mono and stereo, up to 32 bits at 96 kHz, with seeking. It uses the included [Codec library](extensions/codec/).
- [Hi-Res WAV/AIFF](extensions/hires-wav/) plays the WAV files Apple's player skips, AIFF files and plain or float AIFF-C files, up to 32 bits and 96 kHz, floats included. It uses the included [Codec library](extensions/codec/).
- [Opus](extensions/opus/) plays Ogg Opus files, mono and stereo, with seeking. It uses the included [Codec library](extensions/codec/).
- [Vorbis](extensions/vorbis/) plays Ogg Vorbis files, mono and stereo, up to 48 kHz, with seeking. It uses the included [Codec library](extensions/codec/).
- [WavPack](extensions/wavpack/) plays WavPack files up to 96 kHz, lossless, hybrid and float, mono and stereo, with seeking. It uses the included [Codec library](extensions/codec/).

To add your extension to the catalog, open a PR following the [submission guide](catalog/README.md). Later releases are picked up automatically.
