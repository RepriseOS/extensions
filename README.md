# RepriseOS extensions

This repository hosts the source for these RepriseOS extensions and accepts proposals for the extension catalog.

## Effects

Every effect except Balance and Channels uses the included [DSP library](extensions/dsp/).

| Extension | What it does |
| --- | --- |
| [Balance](extensions/balance/) | Adjusts the volume of the left and right channels independently of the main volume. |
| [Bass Enhancement](extensions/bass-enhancement/) | Fills out the bass and clears the mids with five fixed filters at a chosen strength. |
| [Channels](extensions/channels/) | Narrows or widens the stereo image, or plays mono, one channel in both ears, karaoke or swapped channels. |
| [Compressor](extensions/compressor/) | Turns loud passages down so quiet ones stay audible. |
| [Crossfeed](extensions/crossfeed/) | Blends a little of each stereo channel into the other for headphone listening. |
| [Equalizer](extensions/equalizer/) | Runs the EQ presets without distortion and adds a Custom preset with five bands. |
| [Fatigue Reduction](extensions/fatigue-reduction/) | Takes the edge off the upper mids and treble in three strengths for long listening. |
| [Surround](extensions/surround/) | Widens the stage for headphones by delaying the right channel outside a band that stays in place. |

## Media

| Extension | What it does |
| --- | --- |
| [Album Artists](extensions/album-artists/) | Lists the library by Album Artist, with the Artist as the fallback. Every album list shows one row per album and Album Artist. |
| [Chapter Marks](extensions/chapter-marks/) | Leaves the chapter marks off the Now Playing bar when there are too many to tell apart. |
| [Chapter Menu](extensions/chapter-menu/) | Lists the chapters of a podcast or iTunes U episode, or of the playing track, in its context menu and jumps to one. |
| [Cover Flow Quick Scroll](extensions/cover-flow-quick-scroll/) | Scrolls Cover Flow faster the faster you turn the wheel. A very fast turn jumps by letter. The year orders of [Library Sorting](extensions/library-sorting/) jump by year. |
| [Cover Grid](extensions/cover-grid/) | Shows albums as a grid of covers, from a row in Music after Cover Flow and on the main menu. |
| [EU Volume Limit](extensions/eu-volume-limit/) | Gives an EU iPod the full volume of other iPods when its limit switch is off. |
| [File Info](extensions/file-info/) | Shows an item's tags and file properties from its context menu. |
| [Folder Sync](extensions/folder-sync/) | Imports songs, TV episodes and M3U playlists from `/Music`, `/TV Shows` and `/Playlists` on FAT32 and HFS+ iPods. It needs firmware that plays files outside `iPod_Control`. |
| [Library Sorting](extensions/library-sorting/) | Adds Settings > Sorting to order Cover Flow, the album lists, Songs, Audiobooks, Movies and Music Videos by name, artist, album, year or last added. |
| [Music Recap](extensions/music-recap/) | Appears on the main menu in December and plays songs from your library as you browse your listening stats. |
| [Playback Log](extensions/playback-log/) | Records listening history for scrobbling and optional detailed reports. |
| [Playback Queue](extensions/playback-queue/) | Adds Play Next, Play Last and an Up Next screen to edit the queue. |
| [Progress Indicator](extensions/progress-indicator/) | Shows a half-filled status circle for partially played podcasts and iTunes U items. |
| [Sleep Timer](extensions/sleep-timer/) | Sets Apple's sleep timer from the Now Playing context menu and shows the minutes left in Now Playing. |
| [Song Covers](extensions/song-covers/) | Shows the album cover beside every song in Songs, playlists and Genius lists. |

## Codecs

Every codec uses the included [Codec library](extensions/codec/).

| Extension | What it does |
| --- | --- |
| [FLAC](extensions/flac/) | Plays FLAC files, mono and stereo, up to 32 bits at 96 kHz, with seeking. |
| [Hi-Res WAV/AIFF](extensions/hires-wav/) | Plays the WAV files Apple's player skips, AIFF files and plain or float AIFF-C files, up to 32 bits and 96 kHz, floats included. |
| [Opus](extensions/opus/) | Plays Ogg Opus files, mono and stereo, with seeking. |
| [Vorbis](extensions/vorbis/) | Plays Ogg Vorbis files, mono and stereo, up to 48 kHz, with seeking. |
| [WavPack](extensions/wavpack/) | Plays WavPack files up to 96 kHz, lossless, hybrid and float, mono and stereo, with seeking. |

## Display

| Extension | What it does |
| --- | --- |
| [Album Glow](extensions/album-glow/) | Lights the background behind the covers in Now Playing and Cover Flow in the album's color. |
| [Appearance](extensions/appearance/) | Adds Dark Mode with Auto, accent colours and themes from `/Reprise/Themes` that recolour the screens and replace the artwork. |
| [Battery Percentage](extensions/battery-percentage/) | Shows the battery charge percentage beside the status bar battery icon. |
| [Cover Flow Antialiasing](extensions/cover-flow-antialiasing/) | Smooths the edges and the pictures of the covers while Cover Flow moves. |
| [Dynamic Frame Rate](extensions/dynamic-frame-rate/) | Moves menus, lists and Cover Flow more smoothly while you use them. Slows the processor down while you do nothing. |
| [Night Shift](extensions/night-shift/) | Warms the display, by hand or from sunset to sunrise. Its row sits in the Appearance menu when that extension runs. |

## System

| Extension | What it does |
| --- | --- |
| [Better Reboot](extensions/better-reboot/) | Restarts the iPod without a pop, from the menu or with Menu and Center, and brings the song and its queue back, paused. Also after an empty battery. |
| [Clicker Modes](extensions/clicker-modes/) | Lets Settings > Clicker choose the speaker, the headphones, both or off. |
| [Developer Tools](extensions/developer-tools/) | Adds Settings > Developer. Overlay shows the frame rate, processor load and free memory on the screen. USB Debug lets a computer inspect and control the iPod with `reprise debug`. |
| [Extensions](extensions/extension-management/) | Lists the installed extensions in Settings > Extensions with their state and memory. Turns them on or off for the next boot. It also shows how the iPod's memory is used. |
| [Firmware Fixes](extensions/firmware-fixes/) | Fixes bugs and slowdowns in Apple's firmware. Long AAC and Apple Lossless files play to the end. Seeks in them are fast. Waking from the idle clock lights the screen once Now Playing is back. |
| [Homebrew](extensions/homebrew/) | Lists apps and games from `/Reprise/Apps` and `/Reprise/Games` under Extras and starts them without an Apple signature. Also plays PodBox Arcade games (`.pbg`). |
| [iAP2 Accessories](extensions/iap2/) | Connects to car stereos, receivers and docks that speak iAP2 over USB, with digital audio, Now Playing, cover art, remote buttons and library browsing. Accessories that speak iAP1 get Apple's iAP1. |
| [iAP Auth Bypass](extensions/iap-auth-bypass/) | Lets accessories use authentication-gated iAP commands without an Apple authentication chip. |
| [Languages](extensions/languages/) | Adds languages Apple lacks to Settings > Language, and regional variants of Apple's languages. Apple's menus, the core and the extensions switch to the chosen language. |
| [Scripts](extensions/scripts/) | Shows Hebrew and emoji in menus and song titles. Choose 3D, 2D or monochrome emoji. [Languages](extensions/languages/) adds Hebrew to Settings > Language. |
| [Sound Menu](extensions/sound-menu/) | Adds Settings > Sound with Apple's Volume Limit, EQ and Sound Check rows and the audio extensions' rows after them. |
| [USB Audio In](extensions/usb-audio-in/) | Plays a computer's audio through the headphone jack over USB. Settings > Computer picks Ask, Disk or USB Audio for a plugged-in computer. |

## Libraries

| Library | What it does |
| --- | --- |
| [Codec](extensions/codec/) | Plays the codec extensions' files through Apple's player. Seeking, the volume, the EQ and the audio extensions work as for any other track. |
| [DSP](extensions/dsp/) | Holds the filters and signal processing the audio effects share. |

To add your extension to the catalog, open a PR following the [submission guide](catalog/README.md). Later releases are picked up automatically.

Each extension's `NOTICE` and `LICENSE` come from its `credits.toml` through `make credits`. A workflow adds contributors to `credits.toml` after each merge.

## Licence

GPL-3.0-only, see [COPYING](COPYING). Outside work is credited in the `NOTICE` of each extension and in [themes/NOTICE](themes/NOTICE).
