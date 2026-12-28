# Firmware Fixes

Fixes bugs and slowdowns that Apple's firmware has on its own. Each fix is a file in [fixes/](fixes/). [Fixes to Apple's firmware](https://github.com/RepriseOS/repriseos/blob/main/docs/fixes.md) describes which fixes go here and which stay in the core.

| Fix | What changes |
|---|---|
| Long audio | AAC and Apple Lossless files (M4A, M4B) longer than 13.5 hours play to the end. The stock player ends them at 13:31:35 at 44.1 kHz, or 12:25:39 at 48 kHz. A seek past that point ends the track too. The fix covers files with an edit list. iTunes, ffmpeg and most audiobook tools write one. |
| Fast seek | Seeks in AAC and Apple Lossless files jump close to the target. The stock player steps through every sample on the way. A jump of several hours takes it seconds and many disk reads. Files with more than one edit list entry, or with changing frame lengths before the target, seek the stock way. |
| Now Playing events | Volume, rating and shuffle changes on Now Playing take less work. The stock player reloads the screen's button actions for each change. |
| Idle clock backlight | Waking from the Now Playing idle clock, the screen lights up once Now Playing is back. The stock player lights the clock's white page first. |
| Artwork reflection | Cover Flow and Now Playing reflections draw faster. They look the same. |
| Menu slide | Opening Notes or a calendar, the menu stays visible while it slides away. The stock slide shows the grey background in its place. The same goes for lists such as Artists and Songs while Appearance's Menu Covers is off. |
| Frame copy | After most screen updates, only the changed part of the picture is copied to the second screen buffer. The stock firmware copies the whole picture each time. |
| Cache clean | Before a picture larger than 16 KB is shown, the CPU cache is written out in one pass. The stock firmware goes through every line of the picture, 300 KB for a full screen. |
| Memory search | Apple's code finds free memory in fewer steps. The stock firmware goes through its list of free blocks from the smallest one for each request and each release. |
| Bitmap drawing | Text and pictures with transparency or a colour palette draw with fewer CPU instructions. They look the same. |
| Text pages | Long texts such as Legal, licences and notices open and scroll faster. They look the same. The stock firmware measures the whole text again for every picture it draws. |
| Cover drawing | Cover Flow and the Now Playing cover draw with fewer CPU instructions. They look the same. |
| Cover edges | The edges of covers are smooth while Cover Flow moves. The stock player smooths only the slanted ones, once the covers stand still. |
| Cover arrival | Covers in Cover Flow come to rest without a late jump. In the stock player their picture and sides move by a pixel after they seem to stand still. |
| Cover pictures | The pictures on turned covers in Cover Flow have smooth lines and letters. The stock player draws them in steps. |
| 3D drawing | Apps and games that draw 3D pictures with Apple's GL need fewer CPU instructions for some kinds of surfaces. They look the same. |
| Now Playing cover | A scrolling title on Now Playing takes much less work. The stock player draws the cover and its reflection again for every step of the title. |
| Menu lists | Scrolling and opening menus takes fewer CPU instructions. |
| Opening menus | Menus open and close with fewer CPU instructions. The lists of what their buttons and rows do take less memory. They are read once for each press. The stock firmware reads them up to three times. |
| Menu slides | Sliding menus copy their pictures with fewer CPU instructions. They look the same. |
| Menu rows | A menu that slides in or out draws its rows once per slide. The slide looks the same. |
| Menu cover | The moving cover behind a menu is prepared with fewer CPU instructions. The pictures of a sliding menu are too. They look the same. |
| Screen updates | When several places on the screen change at once, only those places are drawn. |
| Music playback | Music plays with fewer CPU instructions. It sounds the same. |
| Cover files | Lists with covers open faster in large libraries. The stock firmware looks up the picture file on the disk again for every cover. |
| Font search | Text finds its font with fewer CPU instructions. The stock firmware compares the names of all loaded fonts each time. |
| Filled areas | Wide areas in one colour fill with fewer CPU instructions. |
| Opening files | Large files open with less work. The stock firmware looks up every part of a file one by one. The fix covers iPods with a FAT32 disk. |
| Sorting | Large libraries sort with fewer CPU instructions. The order is the same. |
| Game sounds | Sound effects in games mix with fewer CPU instructions. They sound the same. |
| Frame rate | Lists, menus and Cover Flow show up to 60 pictures a second while you use them. The stock player shows 30 at most. While nothing moves, the screen checks for changes once a second. The processor slows down a second after the last input, also with the backlight on. Input ends both at once. Games keep their speed. |
| Scrubbing knob | The knob in Now Playing stops at the ends of the bar and stays whole. The stock player cuts off up to half of it at the start and the end of a song. |

RepriseOS releases before API 2.42 run only Long audio, Fast seek and Cover arrival. Those releases speed up reflections themselves.
Frame copy, Cache clean and Bitmap drawing need API 2.43.
Text pages needs API 2.44.
Menu slide needs API 2.45.
Memory search needs API 2.46.
Cover drawing, 3D drawing, Now Playing cover, Menu lists, Font search, Filled areas, Opening files, Sorting and Game sounds need API 2.49.
Cover edges and Cover pictures need API 2.52.
Scrubbing knob needs API 2.53.
Cover drawing and 3D drawing do more with API 2.54.
Opening menus, Menu slides and Cover files need API 2.54.
Menu rows and Screen updates need API 2.59.
Menu cover needs API 2.60.
Frame rate needs API 2.61.

| | |
|---|---|
| Default | on |
| Memory | image only, 5 KB of it for text sizes |
| Settings | none; Settings > Extensions turns all fixes off from the next restart |
