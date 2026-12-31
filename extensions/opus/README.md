# Opus

Ported from Rockbox's fixed-point libopus `lib/rbcodec/codecs/libopus`. libopus is by the Xiph.Org Foundation, Skype Limited, CSIRO, Jean-Marc Valin, Timothy B. Terriberry, Gregory Maxwell and contributors (BSD-2-Clause and BSD-3-Clause, see `libopus/COPYING`). The Rockbox port is by Frederik M.J. Vestre and Nils Wallménius, with ARM routines by Michael Giacomelli. Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

Plays Ogg Opus files named `.opus`, `.ogg` or `.oga`, mono and stereo, at 48 kHz. Seeking lands on the exact sample. The gain in the file's header applies. Files with more than two channels, and files with more than one stream, such as video, are skipped.

A sync tool puts the files on the iPod. The [codec library](../codec/README.md) describes what it writes into the music database.

While it is on, the iPod reports Opus up to 48 kHz in the codec list sync tools read.

Restart the iPod after you replace the extension over USB. Its Opus files play again after the restart. If you copied new songs together with the extension, choose Settings > Folder Sync after the restart to add them.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB before the first Opus file plays. About 160 KB while an Opus file plays. 119 KB of that is the decoder, which loads with the first Opus file. The decoder leaves memory once the player no longer holds an Opus song. After playback ends, the last song stays held until another one starts |
| Settings | none |
