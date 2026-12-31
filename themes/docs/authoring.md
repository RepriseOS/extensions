# Authoring a theme

A theme is a folder compiled into one `.rvt` file. It sets colours, a palette per accent, the font and a few rendering options, and replaces Apple's bitmaps with same-size art or with rules that derive them. Keys in `theme.toml` and the rule files use American spelling (`colors`, `recolor`).

## Quickstart

1. `python3 -m rvt new mytheme` writes `mytheme/theme.toml` with every role and option commented out, `mytheme/credits.toml`, and empty `light/` and `dark/` folders, each with `apple/`, `reprise/` and `extensions/`. Run `python3 -m rvt` from the `themes/` directory.
2. Edit `theme.toml` and `credits.toml`. Put art in `light/apple/` and `dark/apple/`, named after the [bitmaps](bitmaps.md) it replaces, and [extension bitmaps](#extension-bitmaps) in `light/extensions/<id>/` and `dark/extensions/<id>/`.
3. `python3 -m rvt check mytheme` prints what each rule matched, the warnings and a size table. It writes nothing.
4. `python3 -m rvt compile mytheme` writes `dist/mytheme/mytheme.rvt` and `report.json`. `--strict` turns warnings into errors.
5. Copy `mytheme.rvt` to `/Reprise/Themes/` on the iPod. It appears under Settings > Appearance > Theme.

The iPod derives the theme's art from `/Reprise/Firmware/reprise.bin`, so that file must be the build that is running; a mismatch leaves the look unchanged and the Theme row reports it.

```
mytheme/
  theme.toml
  credits.toml      the copyright lines, the licence and the outside work the theme contains
  fonts/            optional: the theme's font files, see Fonts
  light/
    apple/          art for the light appearance: a PNG per replaced Apple bitmap, a TOML per derived one
    extensions/     one folder per extension id, with a PNG per bitmap asset it replaces
    reprise/        a PNG per bitmap of the core it replaces; `reprise` is the reserved owner id of the core's own bitmaps
  dark/             the same for dark
```

A file directly under `light/` or `dark/` is an error.

## theme.toml

```toml
schema = 1
id = "mytheme"          # the file's stem; "classic" is the built-in theme
name = "My Theme"       # shown in Settings
version = "1.0"         # up to 31 printable ASCII characters
author = "Your Name"      # up to 63 UTF-8 bytes
repository = "https://github.com/you/themes"  # an https:// URL of up to 167 characters

[fonts]                 # optional, for light and dark; see Fonts
regular = "fonts/Inter-Regular.ttf"
bold = "fonts/Inter-Bold.ttf"

[light]
menu_covers_default = true  # the Menu Covers setting until the listener chooses one

[light.colors]          # any subset of the roles below, "#rrggbb"
accent_fill = "#0071e3"
icon_tint = "#0071e3"   # left out, it follows accent_text

[light.accents]         # one colour per accent, or a table; see Accents
blue = "#007aff"
yellow = { accent = "#ffcc00", on_accent = "#000000" }

[light.rendering]
flat_selection = false
flat_now_playing = false
selection_bar_radius = 6
playback_bar_radius = 5

[light.glass]           # glass panes; see Glass

[light.tint]            # role = [catalog names, globs or id/asset]; see Tint
icon_tint = ["Settings_EQ_*_Image", "Media_*Proxy_Image"]
text = ["StatusBar*_Battery_Image_[3-9]", "StatusBar*_Battery_Image_[12][0-9]"]
darkness_coverage = ["NowPlaying_Blue_Dot_Image"]
solid_coverage = ["Settings_AppleLogo_Image"]

[light.derive]          # rules for derived art; see Derived art
"Settings_Brightness_Image" = { kind = "invert" }

[dark]                  # the same tables; an empty table is Classic dark colours and no art
```

`version`, `author` and `repository` are required. The compiler writes them into the file's header. One repository can hold several themes.

Declare `[light]`, `[dark]` or both. For a missing appearance the iPod keeps Classic, and turning Dark Mode on with a light-only theme says the theme has no dark appearance. Unknown keys are rejected. `layouts`, `metrics`, `animations`, `sounds`, `strings` and `wallpapers` are rejected as unsupported.

### Colour roles

Roles left out keep their Classic value, except `icon_tint`, which follows `accent_text`. The derived roles left out are computed from the others; see [Selection bar](#selection-bar) and [Derived colours](#derived-colours). Classic's own colours and built-in accents are in `rvt/data/classic.toml`.

| Role | Light | Dark | What it colours |
|---|---|---|---|
| `background` | `#ffffff` | `#181818` | Native surfaces; labels on light art |
| `text` | `#000000` | `#e8e8e8` | Native text; labels on dark art |
| `accent_fill` | `#236cc5` | `#00a1ff` | Native accent fills; stock progress, dot, star and playback art the theme leaves stock |
| `accent_text` | `#3185d0` | `#00a1ff` | Native accent text, the Search caret |
| `on_accent` | `#ffffff` | `#ffffff` | Selected-row text and tinted icons on the selection bar, the Settings icons of extensions under `icons_on_accent`, the highlighted Search key, the selected calendar day |
| `selection` | `#236cc5` | `#00a1ff` | The list selection bar; stock selection and focus art the theme leaves stock |
| `cover_border` | `#7e8183` | `#383838` | Cover Flow border |
| `icon_tint` | `#3185d0` | `#00a1ff` | Tinted icons: the Settings icons of extensions, unless `icons_on_accent` is on, and the bitmaps `[tint]` lists under it |
| `selection_start` | derived | derived | The top row of the selection bar's gradient |
| `selection_end` | derived | derived | The bottom row of the selection bar's gradient |
| `selection_top_line` | derived | derived | The line above the selection bar's gradient |
| `dim` | derived | derived | Secondary text on screens RepriseOS draws: a row's detail, an inactive value or curve |
| `paragraph` | derived | derived | The text of a text page; titles and scale labels on editor canvases |
| `fill` | derived | derived | Faint fills and lines on canvases: the plot grid, a bar's groove, an empty Cover Grid tile |
| `separator` | derived | derived | Lines between cells on canvases |
| `accent_wash` | derived | derived | The background tinted toward the accent: a selected cell or band |

Keep `on_accent` readable on both `accent_fill` and `selection`. `report.json` lists the contrast of each text and background pair for Theme Default and every accent, and `rvt check` warns about pairs the theme colours that fall below 4.5:1.

Labels Apple draws in a fixed colour over art take `text` or `background`, whichever differs more in brightness from the centre pixel of the art behind them:

| Label | Art |
|---|---|
| Stopwatch and Charging header title | `NowPlaying_StatusBar_Image` |
| Screen Lock and Volume Limit combination digits | `LockScreen_TumblerBgnd_Image` |
| Date and time picker values | `DateTimePicker_Well` |
| Cover Flow album title and artist (track list) | `CoverFlow_Backside_Top_Image` |
| Calendar days of the shown month | `Calendar_Active_Cell` |

Keep `LockScreen_TumblerFocus_Image` and `DateTimePicker_Selection` about as light or dark as the art above. The focused digit and selected value use the same colour as the rest.

Calendar days of neighbouring months follow the rule against `Calendar_Inactive_Cell`, mixed halfway toward the cell. Weekday names follow it against `background`, as does a cell with a transparent centre. The selected day and its tinted markers use `on_accent` on `Calendar_Hilite_Cell`.

The Search letter strip and option bars (such as the Clock's Add/Edit bar) follow the rule against the well art (`OptionBar_*_Well_Center_Image`). The highlighted letter uses `on_accent` on the thumb, so keep it readable there. The shuffle selector on Now Playing follows the same rule against its own well under a theme and in Classic's dark appearance, whose art repaints that well. Its thumb does not follow the accent. In Classic the highlighted label takes `accent_text` under accents other than Blue. Classic's dark appearance draws it in `accent_fill` darkened, or in `background` under Mono. Text typed into the Search box follows the rule against `System_Input_Field_Middle_Image`, and its caret uses `accent_text`.

Classic's dark appearance applies the rule to calendar days too. Under accents other than Blue, Classic draws the selected day and the focused combination digit in `on_accent`. Apart from that, Classic keeps the stock colours of all these labels.

### Accents

The accents are `blue`, `purple`, `pink`, `red`, `orange`, `green`, `teal`, `yellow`, `graphite` and `mono`. Each but `mono` has a built-in fill (`accent_fill`, `selection`) and text colour (`accent_text`, `icon_tint`) per appearance, and uses the appearance's `on_accent`. Blue is Classic's. In `[light.accents]` an accent takes one of these forms:

| Form | Sets |
|---|---|
| `blue = "#007aff"` | `accent_fill`, `accent_text`, `selection` and `icon_tint` to that colour |
| `yellow = { accent = "#ffcc00", on_accent = "#000000" }` | the same four, and `on_accent` |
| `teal = { accent_fill = "...", selection = "...", selection_end = "..." }` | any subset of the nine palette slots, each named after the role it replaces: `accent_fill`, `accent_text`, `selection`, `on_accent`, `icon_tint`, the three selection bar roles and `accent_wash` |

Accents left out keep the built-in colours. `report.json` lists them under `accents_builtin`. Each accent but Mono derives the selection bar roles it leaves out from its `selection`, and its `accent_wash` from its `accent_fill`.

`mono` follows the theme. Its fill, text colour, selection and icon tint are `text`, and its `on_accent` is `background`. Its selection bar is a title bar of the other appearance: Classic dark's in light, Classic light's in dark. Under `flat_selection` the bar is `text`. A theme cannot set `mono`.

### Selection bar

The compiler derives `selection_start`, `selection_end` and `selection_top_line` from `selection`, for Theme Default and for every accent. The gradient keeps the hue of `selection`. It is as light as the stock bar's: its top matches the stock top in brightness, its bottom the stock bottom. The bottom is at most as bright as `selection`. The built-in Yellow keeps a lighter bar of its own while the theme leaves its `selection` unchanged and `flat_selection` is off. Mono keeps its title bar while `flat_selection` is off. The iPod draws the bar in 16-bit colour, one colour per row. The compiler moves each end by at most one 16-bit level so the rows grow darker in even steps. The top line is `selection_start` lightened about 40 % toward white.

A role the theme sets keeps that colour, for example to run the gradient the other way. The compiler derives the other two.

### Derived colours

The compiler mixes these roles from two others, each channel moved from the first toward the second by the share given:

| Role | Mixed from |
|---|---|
| `dim` | `text` toward `background`, 109 of 255 |
| `paragraph` | `text` toward `background`, 71 of 255 |
| `fill` | `background` toward `text`, 28 of 255 |
| `separator` | `background` toward `text`, 46 of 255 |
| `accent_wash` | `background` toward `accent_fill`, 40 of 255, or 64 on a dark background |

From Classic light's black text, `dim` and `paragraph` are the greys of Apple's row details and text pages.

A role the theme sets keeps that colour. The zero line of an editor's plot is halfway between `separator` and `dim`.

### The listener's choices

The iPod keeps the choices in Settings > Appearance for each theme. A listener who chooses your theme for the first time sees it as you made it. A choice made in another theme does not change yours. Dark Mode applies to every theme.

### Menu Covers

`menu_covers_default`, directly in `[light]` or `[dark]`, sets whether the Main and Music menus show the highlighted row's cover until the listener changes Menu Covers. The default is `true`. Full-width menus show no covers.

### Rendering

| Key | Default | `true` / `false` |
|---|---|---|
| `flat_selection` | `false` | `true`: the derived selection bar roles are `selection`, so the bar is one colour. `false`: they are the gradient [Selection bar](#selection-bar) describes. Roles the theme sets keep their colour either way |
| `flat_now_playing` | `false` | `true`: the cover face-on, no reflection; Cover Flow is unchanged. `false`: the tilted cover with its reflection. The flag holds until the listener changes Now Playing Cover |
| `flat_icons` | `false` | `true`: the Settings icons the theme does not replace are drawn without their reflection. This covers Apple's icons, those of [extensions](#extension-bitmaps) and the tiles behind them. Your own PNGs are drawn as they are. `false`: the icons keep their reflection |
| `icons_on_accent` | `false` | `true`: the Settings icons of extensions take `on_accent`. Use it when the tile behind them has the accent colour. In Mono they take `background`. Small icons in rows keep `icon_tint`. `false`: the Settings icons of extensions take `icon_tint` |
| `full_width_menus` | `false` | `true`: the menus are full width and show no preview. The [Appearance README](../../extensions/appearance/README.md) lists the menus that stay split. `false`: the menus are split. The flag holds until the listener changes Menu Layout |
| `selection_bar_radius` | `0` | the corner radius of the selection bar in pixels, 0 to 11. `0`: Apple's square bar. Rounded in the Bar Corners row is `6`, Pill is `11`. With a radius the bar leaves a gap to the edges of the screen, and the text moves in for the larger ones. Applies until the listener changes Bar Corners |
| `playback_bar_radius` | `0` | the corner radius in pixels, 0 to 14, of the bar in Now Playing and in the video player. It shows playback, scrubbing, volume and, for videos, brightness. The bar uses at most half its height, `7` with Apple's art. `0`: square. Rounded in the Bar Corners row is `5`, Pill is half the height. The reflection under the bar gets the same corners. It works without `selection_bar_radius`. Applies until the listener changes Bar Corners |
| `list_artwork_radius` | follows the selection bar | the corner radius of the pictures in tall list rows, 0 to 22: covers, film posters, podcasts, game icons and the All Songs icon. The pictures are 44 pixels wide. `22` makes them circles. Needs a `selection_bar_radius` above 0. Applies until the listener changes Bar Corners |
| `cover_radius` | `0` | the corner radius of the covers in Now Playing and Cover Flow, 0 to 64. It is measured on a cover 128 pixels wide and scales with the cover. Up to `44` the corners ease into the edges and look as round as a circle of this radius. Above that they turn into a circle. The cover is round at `64`. `0`: square. Rounded in the Cover Corners row is `12`. The page with an album's tracks in Cover Flow has corners of at most `24`. It works with the tilted and with the flat cover. Applies until the listener changes Cover Corners |

Stock blue art for selection, focus and progress that the theme leaves stock is recoloured with `selection` or `accent_fill`, keeping its shading. This covers option bar thumbs, the active button, picker and calendar highlights, the Settings checkmark, the progress and Genius sliders, new-item dots, rating stars and playback glyphs. The bluish calendar day cell takes the hue of `accent_fill` and keeps its lightness. Classic's dark appearance gives the day cells of the shown month the same hue under every accent but Mono. Replaced art is not recoloured.

Stock white art of highlighted rows that the theme leaves stock and untinted takes `on_accent` while `on_accent` differs from white. This covers the submenu chevron, the Settings checkmark, the playing and video icons, the Genius icons, the Genius slider icon and the podcast new-item dots.

Screens RepriseOS draws itself use `dim`, `paragraph`, `fill`, `separator` and `accent_wash` for their greys and the selected cell. They draw the highlighted row or the cell being edited on the lists' selection bar with `on_accent` text, and use `accent_text` for accent text.

### Glass

`[light.glass]` and `[dark.glass]` put glass panes behind the controls of Now Playing, the title in Cover Flow, the letter shown while scrolling fast and the Search box. An empty table is enough. Without the table there is no glass. The listener can choose On or Off in the Glass row. On shows the default look in every theme. Off shows no panes. The row does not change the selection bar. Glass works with tilted, flat and round covers and with Album Glow.

```toml
[light.glass]           # all four panes, with the default look
clearness = 40          # a value for all four

[light.glass.now_playing]
round_scrubber = true   # a value for one

[dark.glass]
cover_flow = false      # no pane in Cover Flow
selection_bar = true    # and a glass bar in lists
```

| Element | Default | What it is |
|---|---|---|
| `now_playing` | on | a pane behind the times, the volume, the rating, the shuffle choice and Genius. The playback and volume bars are slim. Chapters are gaps in the playback bar. The pane slides with its controls |
| `cover_flow` | on | a pane behind the album and the artist. It is as wide as the longer line needs, up to `max_width`. A line that does not fit scrolls between the round corners |
| `quick_scroll` | on | a pane behind the letter shown while scrolling fast. It takes the place of the dark tile |
| `search` | on | a pane behind the letters of Search and the field with the typed text |
| `selection_bar` | off | light and shade on the bar behind the highlighted row in lists |

An element is `true`, `false` or a table of its own values. A value in `[<appearance>.glass]` applies to the four panes. A value in the element's table comes first. The selection bar only takes values from its own table.

The panes blur what lies behind them. Where that is too bright or too dark for the `text` colour, the pane is made darker or lighter. The accent colours the playback bar and the chosen shuffle mode. The theme's own art is used for the scrubber, the volume icons, the stars, the shuffle icon and the knob of Genius, so draw it for a pane.

**All four panes**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `tint` | a colour or `"accent"` | `"#c8c8c8"` | `"#ffffff"` | the colour of the glass |
| `tint_top` | 0 to 100 | `40` | `4` | percent of the tint at the top. More makes the pane more even and less see-through |
| `tint_bottom` | 0 to 100 | `40` | `1` | percent of the tint at the bottom |
| `clearness` | 0 to 100 | `50`, Search `34` | `50`, Search `34` | percent of the picture behind that shows less blurred. `0` is frosted glass |
| `softness` | 0 to 3 | `3` | `3` | how blurred that part is. `0` shows it sharp |
| `saturation` | 0 to 200 | `141` | `125` | strength of the colours behind, in percent. `100` leaves them |
| `bend` | 0 to 10 | `9` | `9` | how far the edge bends the picture, in pixels |
| `light_top` | 0 to 100 | `100` | `55` | light on the upper edge, in percent |
| `light_side` | 0 to 100 | `80` | `16` | light on the round ends |
| `light_bottom` | 0 to 100 | `90` | `31` | light on the lower edge |
| `edge_reflection` | 0 to 100 | `90` | `90` | percent of that light that takes the colours around the pane. `0` is white light |
| `edge_min_brightness` | 0 to 100 | `100` | `35` | the least brightness of these colours, in percent |
| `edge_spill` | 0 to 100 | `26`, Cover Flow `39` | `26`, Cover Flow `39` | percent of these colours that runs into the pane |
| `edge_shade` | 0 to 100 | `0` | `0` | percent of shade just inside the edge |
| `shadow` | 0 to 100 | `12` | `0` | percent of shadow around the pane |

**`now_playing`**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `corner_radius` | 0 to 15 | `15` | `15` | of the pane, in pixels. `15` makes round ends |
| `fit_controls` | `true`, `false` | `true` | `true` | `true`: the panes of the rating, the shuffle choice and Genius are as wide as these. `false`: all are as wide as the playback pane |
| `round_scrubber` | `true`, `false` | `false` | `false` | `true`: a white round scrubber in place of the art |
| `bar_height` | 2 to 9 | `5` | `5` | of the playback and volume bars, in pixels |
| `bar_corner_radius` | 0 to 5 | `5` | `5` | of these bars. From half of `bar_height` on, the ends are round |
| `control_corner_radius` | 0 to 12 | `12` | `12` | of the field behind the chosen shuffle mode, and of the slider of Genius |
| `groove_color` | a colour | `"#000000"` | `"#ffffff"` | of the empty part of the bars and of the slider of Genius |
| `groove_opacity` | 0 to 100 | `15` | `20` | of the groove, in percent |

**`cover_flow`**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `corner_radius` | 0 to 22 | `22` | `22` | of the pane, in pixels. `22` makes round ends |
| `min_width` | 60 to 300 | `170` | `170` | the least width, in pixels. Odd values round down |
| `max_width` | 60 to 300 | `300` | `300` | the greatest width |

**`quick_scroll`**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `corner_radius` | 0 to 33 | `18` | `18` | of the pane, in pixels |

**`search`**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `corner_radius` | 0 to 21 | `21` | `21` | of the pane, in pixels. `21` makes round ends |
| `field_color` | a colour | `"#ffffff"` | `"#ffffff"` | of the field with the typed text |
| `field_opacity` | 0 to 100 | `92` | `24` | of the field, in percent |
| `field_corner_radius` | 0 to 13 | `13` | `13` | of the field. `13` makes round ends |

**`selection_bar`**

| Key | Values | Light | Dark | |
|---|---|---|---|---|
| `tint` | a colour or `"accent"` | `"accent"` | `"accent"` | of the bar. A grey gives one bar for every accent |
| `tint_top` | 0 to 100 | `78` | `78` | percent of the tint at the top, the rest is `background` |
| `tint_bottom` | 0 to 100 | `90` | `90` | percent of the tint at the bottom |
| `light_top` | 0 to 100 | `90` | `90` | light on the upper edge, in percent |
| `light_side` | 0 to 100 | `35` | `35` | light on the ends |
| `light_bottom` | 0 to 100 | `55` | `55` | light on the lower edge |
| `edge_shade` | 0 to 100 | `4` | `4` | percent of shade just inside the edge |

A glass bar needs round corners. `selection_bar_radius` is `11` when the theme leaves it out, and `0` is an error. With Square in the Bar Corners row the bar is Apple's. The text on the bar is `on_accent`. For a flat bar leave `selection_bar` out and set `flat_selection`.

### Round shapes

A key rounds the shapes in the first row. Art rounds the others.

| Shape | Rounded by |
|---|---|
| Selection bar, pictures in lists, covers, the bar in Now Playing and in the video player | the [rendering keys](#rendering) |
| Dialog buttons and their tray, option bars, the shuffle selector, the Search field, the Brightness slider, the bars of TV output, storage, disk mode and the charging screen | their `Left` and `Right` art |
| Pickers, lock digits, calendar days, the Quick Scroll letter | the whole picture |
| Title bar | keep it square: split menus show only a part of it |

### Fonts

`[fonts]` gives the theme a font for both appearances. `regular` draws the text the iPod draws in Helvetica. `bold`, which needs `regular`, draws the text in Helvetica Bold. Without `bold`, bold text stays Helvetica Bold. Each is a `.ttf` or `.otf` file inside the theme folder: TrueType, or OpenType with CFF outlines, one font per file. Collections, WOFF, CFF2 and fonts with embedded bitmaps are refused. A variable font draws its default weight. [Preparing a font](#preparing-a-font) shows how to pick another.

`family` uses a font that ships with the Appearance extension, regular and bold. The theme file then holds no font and `credits.toml` needs no entry for it. `family` goes without `regular` and `bold`:

```toml
[fonts]
family = "inter"
```

| `family` | Font | Greek | Cyrillic | Vietnamese |
|---|---|---|---|---|
| `inter` | Inter | yes | yes | yes |
| `roboto` | Roboto | yes | yes | yes |
| `opensans` | Open Sans | yes | yes | yes |
| `figtree` | Figtree | no | no | no |
| `lexend` | Lexend | no | no | yes |
| `atkinson` | Atkinson Hyperlegible Next | no | no | no |
| `nunito` | Nunito | no | yes | yes |
| `varelaround` | Varela Round, without a bold weight | no | no | yes |
| `comfortaa` | Comfortaa | yes | yes | yes |
| `baloo2` | Baloo 2 | no | no | yes |
| `orbitron` | Orbitron | no | no | no |
| `literata` | Literata | yes | yes | yes |
| `gelasio` | Gelasio, with the proportions of Georgia | no | no | yes |
| `comicneue` | Comic Neue, a handwritten font | no | no | no |

Varela Round's regular font draws bold text too. Orbitron lacks `ø`, most accented letters of central and eastern European languages and signs such as `« » ^ „ ™ ©`. Comic Neue lacks some Turkish, Romanian and Baltic letters, such as `ğ`, `ș` and `ē`. Those characters draw in Helvetica.

An Appearance version without the named font draws Helvetica.

Characters a font lacks draw in Helvetica. The compiler warns when a font lacks any of Basic Latin. It notes the Latin-1, Latin Extended-A, Greek, Cyrillic and punctuation characters of Apple's languages it lacks. Chinese, Japanese and Korean characters it lacks draw in Apple's CJK fonts.

Text in the font sits where Helvetica's would: the font takes Helvetica's ascent, descent and line height at every size. Glyphs taller than Helvetica's line lose their top.

The iPod reads the font from the theme file while it builds glyphs, and the file stays on disk. Settings > Appearance > Font on Theme draws the theme's font. Its other values draw Helvetica, a font of the extension or one the listener copied to `/Reprise/Fonts/`. Credit a font in the theme folder as a `[[part]]` of `credits.toml` with its licence, such as `OFL-1.1`, and the copyright line of its `OFL.txt`, reserved font name included.

#### Preparing a font

[fonttools](https://github.com/fonttools/fonttools) makes the files. Install it with `pip install fonttools`, and create the `fonts` folder in the theme folder. Run the commands in the theme folder.

1. Make a file per weight from a variable font. Its default weight is Light or ExtraLight in some families. Set every axis of the font. `fonttools varLib.instancer Font.ttf --help` explains the axes:

```sh
fonttools varLib.instancer Figtree.ttf wght=400 -o Figtree-Regular.ttf
fonttools varLib.instancer Figtree.ttf wght=700 -o Figtree-Bold.ttf
```

2. Reduce each weight to the characters the theme needs:

```sh
pyftsubset Figtree-Regular.ttf --no-hinting --recalc-bounds --layout-features='' --drop-tables+=kern --unicodes="U+0020-007E,U+00A0-017F,U+0218-021B,U+0386-03CE,U+0400-045F,U+2013-2014,U+2018-201A,U+201C-201E,U+2022,U+2026,U+20AC,U+2122" --output-file=fonts/Figtree-Regular.ttf
pyftsubset Figtree-Bold.ttf --no-hinting --recalc-bounds --layout-features='' --drop-tables+=kern --unicodes="U+0020-007E,U+00A0-017F,U+0218-021B,U+0386-03CE,U+0400-045F,U+2013-2014,U+2018-201A,U+201C-201E,U+2022,U+2026,U+20AC,U+2122" --output-file=fonts/Figtree-Bold.ttf
```

The list covers Apple's languages outside Chinese, Japanese and Korean. `U+0218-021B` is for Romanian. Add `U+01A0-01A1,U+01AF-01B0,U+1EA0-1EF9` for Vietnamese. The font can lack characters of the list.

| Option | Why |
|---|---|
| `--no-hinting` | Removes the hinting tables and `hdmx`. The iPod draws without hinting. A font's `hdmx` table would stay in memory |
| `--recalc-bounds` | Updates the font's widest letter. The iPod spaces every letter of a fixed-width font by it |
| `--layout-features=''` | Removes ligatures and alternate letters. The iPod does not draw them |
| `--drop-tables+=kern` | Removes the `kern` table. The iPod does not apply kerning. The table would stay in memory |

The iPod keeps the font's character map and letter widths in memory while the font is in use. Fewer characters use less memory.

Some fonts under the OFL reserve their name. The first lines of `OFL.txt` say so. A subset is a changed font. A changed font cannot use the reserved name. `pyftsubset --obfuscate-names` takes the name out of the file. Leave it out of the theme's name too.

## credits.toml

`credits.toml` sits beside `theme.toml` and is required. It names who holds the theme's own work, the theme's licence and each outside work the theme contains. The compiler writes two pages from it into the file: the Notice page and the Licence page. Settings > RepriseOS Info shows both. `[package] license` is the licence in the file's header.

```toml
[package]
copyright = ["2026 Your Name"]   # required: the copyright lines of the theme's own work
license = "CC-BY-4.0"            # required: an SPDX id or LicenseRef-<Name>, up to 31 characters
license_file = "LICENSE"         # optional: the licence text, see below
notice = "Free text on the Notice page, after the contributors."  # optional

[[part]]                          # one per outside work, in the order the Notice page lists them
name = "Example Icons"            # required: the label on both pages
by = "Upstream Author"            # optional: who made it
source = "github.com/example/icons, Icons.ttf"  # optional: where to find it
used_for = "the glyphs of the artwork"  # optional: what the theme uses it for, without "Used for"
license = "MIT"                   # required: one SPDX id or LicenseRef-<Name>
copyright = ["2016 Upstream Author"]  # optional under a no-notice licence (NO_NOTICE in rvt/credits.py) or when license_file has copyright lines
license_file = "LICENSE.example-icons"   # optional: the upstream licence file
```

The SDK's `docs/credits.md` is the full reference: every key, the rules and the layout of both pages. Extensions and eApps use the same file. In short:

- A copyright value is the text after "Copyright (C)", which the compiler writes.
- The compiler has the texts of the GPL and LGPL family, MPL-2.0, Apache-2.0, MIT, BSD-2-Clause, BSD-3-Clause, 0BSD, Zlib, OFL-1.1, CC-BY-3.0, CC-BY-4.0, CC-BY-SA-4.0 and CC0-1.0. Any other licence and every `LicenseRef-<Name>` need `license_file`, a file in the theme folder. Set `license_file` too when the upstream wording differs from the template, such as a named organisation in BSD-3-Clause.
- The header's licence field holds 31 characters. A `WITH` exception does not fit: write the licence's id and put the exception in its `license_file`.
- The Notice page starts with the copyright lines, the licence and the repository. The package's `notice` follows, then one paragraph per part and a pointer to the Licence page.
- The Licence page starts with the package licence. Other licence texts follow from smallest to largest. GPL, LGPL, AGPL and GFDL texts keep their title and body together. The Notice page lists the works and their copyright lines. Other sections show the title, the names and copyright lines, then the text.
- Every text holds only the system font's characters: printable ASCII, U+00A0 to U+017F and `– — ‘ ’ “ ” „ • … € ™`. Files are UTF-8. Notices and licence files are written in paragraphs separated by blank lines.
- The Notice page holds at most 8 KiB. The Licence page holds at most six parts of 24,000 bytes. A larger page stops the compile.

A theme is data. Its author picks its licence. Art derived from Classic's dark background or other RepriseOS art is GPL-3.0-only. A theme with such art is GPL-3.0-only too. A theme holds no Apple pixels; recolour rules over Apple's art are fine.

## Art

A file in `light/apple/` or `dark/apple/` is named after a catalog bitmap. `Settings_About_Band_Image.png` replaces its pixels; `Settings_About_Band_Image.toml` [derives](#derived-art) them from the stock bitmap. A name the catalog lists more than once is given as its hex id, such as `light/apple/0x0DAD012A.png`. Every file must match a catalog bitmap, once per appearance.

Art must be the bitmap's exact native size. The compiler converts it to the native format:

| Format | Art |
|---|---|
| Masks (4 and 8) | Opaque grayscale; 4-bit masks round to 16 levels |
| Paletted (0x64, 0x65) | Any RGBA; extra colours are reduced to fit the native palette, with a warning (`palette_reduced` in `report.json`) |
| RGB565 | Opaque |
| BGRA8888 (0x1888) | Any RGBA |

### Tint

`[light.tint]` draws bitmaps in a colour role, following the picked accent. Each key is a role other than `accent_wash`, listing catalog names, hex ids, case-sensitive globs (`*`, `?`, `[...]`) or extension bitmaps as `<id>/<asset>` ([below](#extension-bitmaps)). A glob that matches nothing is a warning; an unknown name is an error. A bitmap may appear under one role only.

Coverage comes from the PNG if there is one (its alpha, else its gray level; coloured opaque art is rejected), otherwise from the stock bitmap. Tinted art with more coverage levels than the palette holds is reduced on coverage alone.

| Format | Needs art | How it is tinted |
|---|---|---|
| Masks | No | At draw time |
| Paletted | No | Palette entries rewritten, alpha kept |
| BGRA8888 | No | Pixels rewritten, alpha kept |
| RGB565 | Cannot be tinted | |

`darkness_coverage` lists tinted bitmaps whose coverage is their darkness instead of their alpha, for stock glyphs drawn black on transparent. `solid_coverage` lists tinted bitmaps drawn flat: coverage levels from 150 of 255 up become full and lower levels stay, for stock masks with gloss in their levels, such as the Apple logo. Both apply to stock bitmaps only. A bitmap can be in one list only. A tinted bitmap cannot also be derived.

`keep_shading` lists tinted bitmaps whose PNG is drawn in shades of the role. Middle grey (`#808080`) becomes the colour itself. Lighter greys go toward white, darker ones toward black. The alpha stays. A tile keeps its bright rim and its shine this way, in every accent and in Mono. The PNG must be grey. Masks and extension bitmaps have one colour only. With an accent-coloured tile, set `icons_on_accent` so the icons of extensions stay readable on it.

```toml
[light.rendering]
icons_on_accent = true

[light.tint]
icon_tint = ["Settings_BasePanel_Image"]
keep_shading = ["Settings_BasePanel_Image"]
```

### Derived art

A rule describes a bitmap as a change to the stock bitmap, which the iPod computes from its firmware when the theme is applied. A rule is either an entry of `[dark.derive]`, keyed by catalog name, hex id or glob, or a file `dark/apple/<CatalogName>.toml` with the same table. The file suits a long recolour map. A `[derive]` rule must match at least one bitmap, none with a PNG or `.toml`, and no bitmap matched by another rule. A rule has a `kind` and that kind's keys:

| `kind` | Keys | Formats | Result |
|---|---|---|---|
| `recolor` | `[map]`: `"#rrggbbaa" = "#rrggbbaa"`, a stock colour and its replacement; keys must be quoted | paletted, BGRA8888, RGB565 | Each palette entry, pixel or RGB565 word equal to a stock colour in the map takes its replacement; the rest stay |
| `alias` | `source`: a catalog name or hex id | any but masks, the same size | The pixels of `source` (the theme's version if it has one, else stock), re-encoded when the layouts differ; a paletted target must have room for the source's colours |
| `invert` | | any but masks | RGB inverted, alpha kept |
| `relight` | the rule's values, all optional, below | paletted | A light icon on a light square redrawn as grays on a dark one |

Any kind may add `from_other = true` to start from the theme's PNG for that bitmap in the other appearance instead of the stock bitmap. The compiler computes and stores the result. That PNG must exist and must not be tinted. An alias with `from_other` takes the other appearance's PNG of `source`, or of the bitmap itself when `source` is left out.

```toml
# theme.toml
[dark.derive]
"Clock_*_Image_*" = { kind = "alias", from_other = true }      # every digit reuses its light art
"Settings_Brightness_Image" = { kind = "invert", from_other = true }
"NowPlaying_White_Pause_Image" = { kind = "alias", source = "NowPlaying_Black_Pause_Image" }
"Media_*Proxy_Image" = { kind = "relight" }

# dark/apple/System_ScrollbarCenter_Image.toml
kind = "recolor"
[map]
"#ffffff26" = "#91919126"
"#00000073" = "#7e7e7e73"
```

On RGB565 both recolour colours are opaque, with `r` and `b` multiples of 8 and `g` a multiple of 4. An alias may not point at another alias or a tinted bitmap. Aliases with `from_other` do not count against the alias [limit](#limits).

#### Relight keys

The keys are `t_zero` and `t_full` (the offsets from the row's background at which a pixel counts as no icon and as all icon), `bg_base`, `bg_ref`, `bg_slope`, `bg_lo`, `bg_hi`, `icon_base`, `icon_luma`, `icon_row`, `icon_lo` and `icon_hi`. [File format](format.md#relight) gives the arithmetic. The defaults are Classic's: `t_zero = 3`, `t_full = 14`, `bg_base = 25`, `bg_ref = 216`, `bg_slope = 0.357` (stored as 91/256), `bg_lo = 24`, `bg_hi = 35`, `icon_base = 394.6`, `icon_luma = -1.170`, `icon_row = -1.769`, `icon_lo = 40`, `icon_hi = 160`.

Values are rounded to 1/256 and must satisfy `0 <= t_zero < t_full <= 255`, `0 <= bg_lo <= bg_hi <= icon_lo <= icon_hi <= 255`, `bg_base` and `icon_base` within ±1024, `bg_ref`, `icon_luma` and `icon_row` within ±255 and `bg_slope` within ±16. The bitmap must have at most 3,840 pixels and a palette of at least `icon_hi - bg_lo + 1` entries.

#### Recolour rule from a PNG

With a decrypted firmware:

```sh
python3 -m rvt recolor mytheme/dark/apple/Foo.png --firmware osos.bin
```

writes `dark/apple/Foo.toml` when the PNG is a pure recolour of the stock bitmap, ignoring small dithering and stray pixels. Otherwise it lists the stock colours painted in more than one colour. Delete the PNG to use the rule.

#### Previewing derived art

```sh
python3 -m rvt preview mytheme --firmware osos.bin
```

renders every derived bitmap to `dist/mytheme/derived/<appearance>/<CatalogName>.png`, writes `derived.json` with the address, size and CRC-32 of each, and warns about map colours that match nothing.

## Extension bitmaps

Extensions ship bitmaps as assets: the 78 x 121 Settings icon of their row and any pictures their screens draw. `light/extensions/<id>/<asset>.png` replaces asset `<asset>` of extension `<id>` in light, `dark/extensions/` in dark. The core's id is `reprise`, the reserved owner id of the core's own bitmaps in the theme format, and its bitmaps go in `light/reprise/` and `dark/reprise/`. The extension asset [catalog](catalog.md#extension-asset-catalog) lists which bitmaps exist:

```sh
python3 -m rvt catalog list --extensions                  # id, asset, size, format, palette, menu
python3 -m rvt catalog list --extensions --group appearance
python3 -m rvt catalog show appearance/settings-moon
```

[Extension bitmaps](extension-bitmaps.md) is the same list as a page. For an extension outside the built-in catalog, pass its `assets.json` to `check`, `compile` and `inspect` with `--extension` (repeatable). Its author makes the file with `python3 <sdk>/assets.py manifest.toml file.rvx > assets.json`. The compiler encodes the art as the extension's build would:

| Bitmap | Art | Stored as |
|---|---|---|
| Settings icon (`menu` in the catalog) | Exactly 78 x 121; coverage is the alpha if any pixel is translucent, else the gray level; coloured opaque art is rejected | A Mask8 coverage mask drawn in the icon tint |
| Status indicator icon (`mask8` without `menu`) | Exactly the catalog's width and height; coverage as for a Settings icon | A Mask8 coverage mask drawn in the ink of Now Playing's shuffle glyph |
| Any other bitmap | Exactly the catalog's width and height, any RGBA | Indexed8 with a palette when the art has at most 256 colours, else BGRA8888; at most 65,536 bytes with its header |

A `[tint]` role can list a picture as `<id>/<asset>` (`reprise/<asset>` for the core). `icon_tint = ["homebrew/apps"]` reads `extensions/homebrew/apps.png` as coverage, like a Settings icon, and draws it in that role. The PNG is needed in every appearance that lists it, `darkness_coverage` and `solid_coverage` do not apply, and Settings icons and indicator icons cannot be listed because they are already drawn in a tint.

An unknown (id, asset) compiles only as a Settings icon, from a 78 x 121 coverage PNG, with a warning. Any other size is an error asking for `--extension`. The iPod ignores bitmaps no installed extension uses.

A Settings icon's art box is rows 12..62, centred on column 39. Stock icons hold their reflection from row 79 down, the tiles behind them from row 78 down. With `flat_icons` ([Rendering](#rendering)) off, an icon with nothing below row 78 is a warning, because the icons the theme leaves stock keep their reflection. Icons are coverage in both appearances, so one shape goes into both folders.

## Limits

| What | Limit |
|---|---|
| `id` | `[a-z0-9][a-z0-9_-]{0,30}`; `classic` is reserved |
| `name` | at most 47 UTF-8 bytes, no control characters |
| Art size | the bitmap's native width and height, nothing else; Settings icons 78 x 121, other extension bitmaps the catalog's size |
| Extension bitmaps | at most 64 per appearance, each at most 65,536 bytes encoded; ids `[a-z][a-z0-9_-]{0,31}`, assets `[a-z0-9_-]{1,31}`, no two with equal hashes; a tinted one is a picture, not a Settings icon |
| Art files | non-interlaced PNG with 8-bit channels or a palette, at most 16 MiB; plain file names inside the folder, no symlinks that leave it |
| `theme.toml`, rule files | at most 256 KiB each |
| Palette per bitmap | the native palette's entries (see [Bitmaps](bitmaps.md)); more colours are reduced with a warning |
| Recolour map | at most 512 pairs, and no more than the bitmap has palette entries or pixels |
| Aliases of stock art | at most 16 per appearance; an alias between differing layouts is re-encoded on the iPod and allowed for bitmaps of at most 3,840 pixels |
| Relight | bitmaps of at most 3,840 pixels; the bounds above |
| Colours | opaque `#rrggbb`; translucent roles are not supported |
| Fonts | at most 4 MiB each; TrueType or CFF OpenType, one font per file; at most 16,384 glyphs |

## Unsupported

Layouts, metrics, animations, sounds, strings, wallpapers, italic fonts, new bitmaps, bitmaps of another size, translucent colours and appearances other than light and dark.
