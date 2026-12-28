# Languages

Adds rows to Settings > Language for languages Apple lacks, and for regional variants of Apple's languages. Each language is one file, `apple/<tag>.toml`.

Various Artists shows in full under a compilation in Apple's languages. The Japanese text shows its 々.

Choosing a row stores the language's base, one of Apple's languages, as Apple's language setting. Apple's date formats follow the base, with the file's month and day names. Apple's menus and screens show the file's strings. A string the file lacks shows in the base language, then in English. The core and every extension switch to their `<tag>.toml` files.

| | |
|---|---|
| Default | off |
| Memory | image; a language's strings stay in RAM from its first choice until reboot, in Apple's heap |
| Settings | the added rows in Settings > Language |

## A language file

```toml
[language]
name = "Tiếng Việt"   # the row, in the language itself
locale = "vi_VN"      # the locale the core and extensions see
base = "en_US"        # the Apple language stored and shown for missing strings

[strings]
dad00d6 = "Nhạc"      # an Apple string id in hex, its text
```

A regional variant names its Apple language as base and holds only the strings that differ:

```toml
[language]
name = "Deutsch (Schweiz)"
locale = "de_CH"
base = "de_DE"

[strings]
dad0bf2 = "Alle Einstellungen zurücksetzen"
```

While a variant ships, Apple's row of its base shows the name `apple/regions.toml` gives it, such as "Deutsch (Deutschland)". The added rows follow Apple's 21, sorted by name.

## Adding a language

The SDK's `apple_strings.py` reads Apple's strings from your own `osos.bin`. Apple's text stays out of this repository: language files hold ids and translations only.

| Step | Command |
|---|---|
| 1. List Apple's strings with their ids, beside a related Apple language | `apple_strings.py reference --inputs <osos.bin> --compare ru_RU -o build/reference.toml` |
| 2. Start the file: every id, commented out | `apple_strings.py new --inputs <osos.bin> --name "Українська" --locale uk_UA apple/uk_UA.toml` |
| 3. Translate: uncomment an id and replace its text | |
| 4. Check every file of the folder | `apple_strings.py check --inputs <osos.bin> apple/*.toml` |
| 5. See what else the language needs | `translations.py status uk_UA --extensions ..` |
| 6. Build and try it | `make SDK=<sdk> INPUTS=<osos.bin>`, then the emulator |

Step 5 lists the core's and each extension's texts. Those are translated in `core/runtime/translations/<tag>.toml` of the RepriseOS repository and in each extension's `translations/<tag>.toml`.

## Rules

| Rule | |
|---|---|
| One file per locale | `locale` is a language and region, `uk_UA`, outside Apple's 21 |
| `base` is one of Apple's 21 locales | `en_US` when no Apple language is closer |
| A variant's base needs a name in `regions.toml` | a variant shares its language with its base, `de_CH` and `de_DE` |
| Names are unique | Apple's 21 names included, at most 47 bytes |
| Texts read the same conversions as English | `%d` and `%s` in the same order; date templates (`%b %-d %Y`) may reorder theirs |
| Characters up to U+FFFF | Apple's Helvetica draws Latin, Greek and Cyrillic, including Vietnamese; Chinese, Japanese and Korean come from Apple's CJK fonts |
| A script Apple's fonts lack is named | `script = "Hebr"`, its ISO 15924 code. The row shows while [Scripts](../scripts/) draws that script. A script Scripts lacks is added there, as [Adding a script](../scripts/README.md#adding-a-script) describes. |

Text Apple builds in code, outside its string resources, stays in the base language.
