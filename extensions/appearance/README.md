# Appearance

Derives from the core's former Dark Mode (payload/dark_mode.c, 01c89f6) by lgreitis and Alex Ball (alexballvideos-netizen). The Classic theme's dark background is the core's former themes/dark/background-dark-image.png by lgreitis.

Adds Settings > Appearance, after Brightness, with ten rows:

| Row | Does |
|---|---|
| Theme | replaces colours and artwork |
| Font | draws text in the theme's font, in Helvetica, in one of fourteen other fonts or in one of your own |
| Accent | replaces the stock blue in the selection bar, the accent artwork and accent labels |
| Bar Corners | sets the corners of the bar behind the highlighted row and of the bar in Now Playing and in the video player. Square is Apple's shape. With Rounded and Pill the bar behind the highlighted row also leaves a gap to the edges of the screen. Its Theme value uses the theme's choice, Square for Classic |
| Glass | puts glass panes behind the controls of Now Playing, the title in Cover Flow, the letter shown while scrolling fast and the Search box. On uses the default look in every theme. Off shows no panes. Its Theme value uses the theme's choice, no glass for Classic |
| Dark Mode | turns the look dark: Auto, On or Off |
| Menu Layout | sets how wide the menus are. Split shows the list with a preview beside it. Full shows the list alone, across the screen. Its Theme value uses the theme's choice, Split for Classic |
| Menu Covers | shows the highlighted row's cover in the Main and Music menus. Its Theme value uses the theme's choice, on for Classic. Off also frees the covers these menus keep in memory |
| Now Playing Cover | shows the Now Playing cover tilted with its reflection, or flat. Its Theme value uses the theme's choice, tilted for Classic |
| Cover Corners | sets the corners of the covers in Now Playing and Cover Flow: square or rounded. The covers in rental details and on a TV follow it. Its Theme value uses the theme's choice, square for Classic |

Each theme keeps its own choices for every row except Theme and Dark Mode. Classic keeps its own too. The rows show the choices of the current theme. A theme you choose for the first time starts with all of them on Theme. Dark Mode applies to every theme.

Full applies to the main menu, Music, Videos, Photos, Extras and the list of calendars. These menus stay split, because their preview shows content or describes the row:

- Clocks, Voice Memos, Alarms and Stopwatch
- Settings
- the lists extensions add

With Rounded and Pill, the pictures in lists are 44 pixels wide instead of 55 and have round corners. The scroll bar is 2 pixels wide on every page. In lists it sits in the gap beside the bar. The list of clocks keeps the square bar. Sound editors and the details page of Extension Management follow the setting.

The Menu Covers row is hidden while the menus are full width. Its choice comes back with split menus.

Turning Menu Covers back on offers a library reload. Changing Menu Layout back to Split offers one too if the library loaded while the menus were full width. Reload shows the covers right away. Later reloads once the main menu has sat a minute with nothing playing.

Other extensions can add rows after any of these. Their ids are `theme`, `accent`, `dark-mode`, `menu-layout`, `menu-covers`, `now-playing-cover`, `cover-corners`, `font`, `glass` and `selection-bar`. Night Shift's row follows Dark Mode.

## Themes

A theme can put glass behind the controls of Now Playing, the title in Cover Flow, the letter shown while scrolling fast and the Search box. It can also put glass on the bar behind the highlighted row. The [authoring guide](../../themes/docs/authoring.md#glass) lists the options. Classic has none. The Glass row does not change the bar behind the highlighted row.

Themes are `<id>.rvt` files in `/Reprise/Themes/`. Build them with the compiler in the [themes directory](../../themes/README.md), which also holds the Classic theme. The Theme row lists Classic and up to 64 themes by name. A theme with the id `classic` is skipped.

A theme may have a light appearance, a dark one or both. With only one, Dark Mode shows that one and the pane says "Theme only supports dark mode" or "Theme only supports light mode". If the chosen theme's file is missing, Classic shows and Theme says "Theme unavailable". The theme returns once the file is back.

If a theme fails to load, the row you changed shows the error. Turning the extension off restores the stock look.

## Fonts

Font changes the text of the menus and screens. It works with every theme, Classic included.

A font change takes about five seconds. A page with a bar shows how far it is. Theme, Dark Mode and Accent show the page only when the disk takes a while to answer, or when the theme brings another font. For these three, a second line says that the page waits for the disk.

| Value | Draws |
|---|---|
| Theme | the theme's own font, or Helvetica for a theme without one |
| Helvetica | Apple's font |
| Inter | a clean sans serif |
| Roboto | the sans serif of Android |
| Open Sans | a neutral sans serif |
| Figtree | a geometric sans serif |
| Lexend | a wide sans serif, made for easy reading |
| Atkinson | Atkinson Hyperlegible Next, made for easy reading |
| Nunito | a rounded sans serif |
| Varela Round | a light rounded sans serif, for bold text too |
| Comfortaa | a wide rounded font |
| Baloo 2 | a heavy rounded sans serif |
| Orbitron | a wide science fiction font |
| Literata | a serif made for e-books |
| Gelasio | a serif with the proportions of Georgia |
| Comic Neue | a handwritten font |

Characters a font lacks draw in Helvetica. Inter, Roboto, Open Sans, Comfortaa and Literata have Greek and Cyrillic. Nunito has Cyrillic. Greek and Cyrillic text in the other fonts draws in Helvetica. All but Figtree, Atkinson, Orbitron and Comic Neue have the Vietnamese letters. Varela Round has Hebrew letters. Orbitron lacks `ø`, most accented letters of central and eastern European languages and signs such as `« » ^ „ ™ ©`. Comic Neue lacks some Turkish, Romanian and Baltic letters, such as `ğ`, `ș` and `ē`. Chinese, Japanese and Korean draw in Apple's fonts for them. A theme with a regular font alone keeps Helvetica Bold for bold text. Glyphs of a larger font take more memory. The fonts come from Google Fonts. [`tools/bundled_fonts.py`](tools/bundled_fonts.py) downloads them. It keeps common punctuation and the letters of Apple's languages, Romanian and Vietnamese. Varela Round, Comfortaa and Orbitron are the original files, because their licences reserve the name for unchanged files. [NOTICE](NOTICE) credits them and [LICENSE](LICENSE) has their licences.

### Your own fonts

1. Copy the regular and the bold file of a font to `/Reprise/Fonts/`. Both `.ttf` and `.otf` files work.
2. Open Settings > Appearance > Font. Your fonts are at the end of the list and appear after a moment.

The files can have any name. The iPod reads the font's name and weight from the file.

Most menu text is bold. If there is no bold file, bold text uses the regular one.

If a font has more than two weights, the iPod uses the ones closest to 400 and 700. It uses italic files only if there are no others. The list shows up to 64 fonts and reads up to 128 files.

If a file doesn't work, the list shows its file name and "Can't Use This Font". The reason is in the extension's log. A font file must:

- contain a single font. Collections, WOFF and WOFF2 don't work
- be 4 MiB or smaller, with at most 16,384 glyphs
- have outlines and no embedded bitmaps
- have a Unicode character map and a family name
- have a file name of at most 95 bytes

If you delete the files of the font you use, the iPod shows Helvetica and "Font unavailable". Copy them back to get the font back.

## Auto

Auto turns dark at sunset and light at sunrise in the city set under Settings > Date & Time > Time Zone. Without a time zone, Auto stays light and says "Set a Time Zone". With a theme that has one appearance, Auto shows that appearance.

## Colour roles

| Role | Classic light | Classic dark | Draws |
|---|---|---|---|
| background | `#ffffff` | `#181818` | surfaces, the light greys of the stock screens |
| text | `#000000` | `#e8e8e8` | labels and the dark greys |
| accent_fill | `#236cc5` | `#00a1ff` | accent fills and the artwork that follows the accent |
| accent_text | `#3185d0` | `#00a1ff` | accent-coloured labels |
| on_accent | `#ffffff` | `#ffffff` | labels on the selection bar and on accent fills |
| selection | `#236cc5` | `#00a1ff` | selection and focus artwork; the colour the selection bar roles derive from |
| cover_border | `#7e8183` | `#383838` | the Cover Flow border |
| icon_tint | `#3185d0` | `#00a1ff` | under a theme, extension icons and the artwork the theme tints with it |
| selection_start | stock bar | stock bar | the top row of the selection bar's gradient |
| selection_end | stock bar | stock bar | the bottom row of the gradient |
| selection_top_line | stock bar | stock bar | the line above the gradient |
| dim | `#6d6d6d` | `#8f8f8f` | secondary text on canvases, inactive values and curves |
| paragraph | `#474747` | `#aeaeae` | text pages, canvas titles and scale labels |
| fill | `#e3e3e3` | `#2f2f2f` | canvas grids, grooves, empty Cover Grid tiles |
| separator | `#d1d1d1` | `#3e3e3e` | lines between canvas cells |
| accent_wash | `#dce8f6` | `#123a52` | the selected canvas cell or band |

The theme compiler derives the selection bar roles from `selection`. It mixes the last five roles from the others, for Theme Default and each accent. Classic with Theme Default or Blue keeps the stock bar.

The accents are Blue, Teal, Green, Yellow, Orange, Red, Pink, Purple, Graphite and Mono. Mono uses the text colour, with selected labels in the background colour. Theme Default uses the theme's own accent. A theme may give each accent but Mono its own palette. A theme can replace extension bitmaps in Settings panes and canvases. With `flat_icons`, Settings icons are drawn without their reflection.

| | |
|---|---|
| Default | off |
| Memory | the main module. A look other than Classic, Dark Mode on Auto, round covers, round bars, glass, full-width menus and a font each add a part once they are on, until the iPod restarts. A hard disk iPod keeps the parts for looks, covers, bars, glass and menus in memory. More while the look or the font changes and while the Appearance menu is open. While a font changes, its files are in memory, about 40 to 260 KB for the included fonts. A file over 512 KB stays on the disk. So does every file with less than 1 MB of memory to spare. The change takes longer then |
| Settings | Theme, Font, Accent, Bar Corners, Glass, Dark Mode, Menu Layout, Menu Covers, Now Playing Cover, Cover Corners |
