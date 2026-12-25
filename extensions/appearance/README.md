# Appearance

Derives from the core's former Dark Mode (payload/dark_mode.c, 01c89f6) by lgreitis and Alex Ball (alexballvideos-netizen). The Classic theme's dark background is the core's former themes/dark/background-dark-image.png by lgreitis.

Adds Settings > Appearance, after Brightness, with six rows:

| Row | Does |
|---|---|
| Theme | replaces colours and artwork |
| Accent | replaces the stock blue in the selection bar, the accent artwork and accent labels |
| Dark Mode | turns the look dark: Auto, On or Off |
| Menu Covers | shows the highlighted row's cover in the Main and Music menus. Its Theme value uses the theme's choice, on for Classic. Off also frees the covers these menus keep in memory |
| Now Playing Cover | shows the Now Playing cover tilted with its reflection, or flat. Its Theme value uses the theme's choice, tilted for Classic |
| Font | draws text in the theme's font or in Helvetica. A change applies after a restart |

Turning Menu Covers back on offers a library reload. Reload shows the covers right away. Later reloads once the main menu has sat a minute with nothing playing.

Other extensions can add rows after any of these. Their ids are `theme`, `accent`, `dark-mode`, `menu-covers`, `now-playing-cover` and `font`. Night Shift's row follows Dark Mode.

## Themes

Themes are `<id>.rvt` files in `/Reprise/Themes/`. Build them with the compiler in the [themes directory](../../themes/README.md), which also holds the Classic theme. The Theme row lists Classic and up to 64 themes by name. A theme with the id `classic` is skipped.

A theme may have a light appearance, a dark one or both. With only one, Dark Mode shows that one and the pane says "Theme only supports dark mode" or "Theme only supports light mode". If the chosen theme's file is missing, Classic shows and Theme says "Theme unavailable". The theme returns once the file is back.

A theme may have its own font. Font on Theme draws the text of the menus and screens in it from the next restart. The theme's bold font draws bold text; without one, bold text stays Helvetica Bold. Characters the font lacks draw in Helvetica. Glyphs of a larger font take more memory. Font on Helvetica keeps Apple's font.

If a theme fails to load, the row you changed shows the error. Turning the extension off restores the stock look.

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
| Memory | the main module; more while a theme is on, while the look changes and while the Theme list is open |
| Settings | theme, Accent, Dark Mode, Menu Covers, Now Playing Cover, Font |
