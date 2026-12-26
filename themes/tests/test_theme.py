# SPDX-License-Identifier: GPL-3.0-only
"""Every form of theme.toml: accents, rendering, tints and derive rules."""

import re
import shutil
import tempfile
import unittest
from pathlib import Path

import fixtures
from fixtures import rgba_png
from rvt import bar, inspector, rvtfile, style, theme
from rvt.compiler import compile_theme

THEME = (
    'schema = 1\nid = "test"\nname = "Test"\nversion = "1.0"\nauthor = "Tester"\n'
    'repository = "https://example.com/test"\n'
)

ART = rgba_png(4, 2, bytes((10, 10, 10, 255)) * 8)


class ThemeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name) / "src"
        self.root.mkdir()
        self.catalog = fixtures.catalog()

    def tearDown(self):
        self.directory.cleanup()

    def compile(self, toml, **files):
        (self.root / "theme.toml").write_text(THEME + toml)
        (self.root / "credits.toml").write_text(fixtures.CREDITS)
        for appearance in ("light", "dark"):
            if (self.root / appearance).is_dir():
                shutil.rmtree(self.root / appearance)
        for path, content in files.items():
            target = self.root / path
            target.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(content, bytes):
                target.write_bytes(content)
            else:
                target.write_text(content)
        return compile_theme(self.catalog, self.root)

    def pack(self, build, appearance="light"):
        return inspector.inspect(build.data, self.catalog)["appearances"][appearance]

    def rejects(self, pattern, toml, **files):
        with self.assertRaisesRegex(ValueError, re.escape(pattern)):
            self.compile(toml, **files)

    # Accents

    def test_accent_forms(self):
        build = self.compile(
            '[light.colors]\non_accent = "#111111"\nselection = "#222222"\n'
            'icon_tint = "#333333"\n'
            "[light.accents]\n"
            'blue = "#007AFF"\n'
            'yellow = { accent = "#ffcc00", on_accent = "#000000" }\n'
            'teal = { accent_fill = "#006666" }\n'
        )
        accents = self.pack(build)["accents"]
        self.assertEqual(
            accents["blue"],
            {
                "accent_fill": "#007aff",
                "accent_text": "#007aff",
                "selection": "#007aff",
                "on_accent": "#111111",
                "icon_tint": "#007aff",
                "selection_start": "#3194fd",
                "selection_end": "#0263ce",
                "selection_top_line": "#82befe",
                "accent_wash": "#d7eaff",
            },
        )
        self.assertEqual(accents["yellow"]["on_accent"], "#000000")
        self.assertEqual(accents["yellow"]["selection"], "#ffcc00")
        # The long form and the built-in accents follow the built-in colours for
        # selection and icon tint; only on_accent is the appearance's own.
        self.assertEqual(accents["teal"]["accent_fill"], "#006666")
        self.assertEqual(accents["teal"]["accent_text"], "#007378")
        self.assertEqual(accents["teal"]["selection"], "#007378")
        self.assertEqual(accents["red"]["accent_fill"], "#d02028")
        self.assertEqual(accents["red"]["selection"], "#d02028")
        self.assertEqual(accents["red"]["on_accent"], "#111111")
        self.assertEqual(accents["red"]["icon_tint"], "#d02028")
        self.assertEqual(
            build.report["appearances"]["light"]["accents_builtin"],
            ["purple", "pink", "red", "orange", "green", "graphite"],
        )

    def test_bar_roles_are_derived_unless_set(self):
        build = self.compile(
            '[light.colors]\nselection_end = "#ff0000"\n'
            '[light.accents]\nred = { selection_start = "#000000" }\n'
        )
        pack = self.pack(build)
        start, _, top_line = bar.derive(pack["colors"]["selection"])
        self.assertEqual(
            [pack["colors"][role] for role in style.BAR_ROLES],
            [start, "#ff0000", top_line],
        )
        red = pack["accents"]["red"]
        _, end, top_line = bar.derive(red["selection"])
        self.assertEqual(
            [red[role] for role in style.BAR_ROLES], ["#000000", end, top_line]
        )

    def test_yellow_keeps_its_bar_while_its_selection_stays(self):
        def bar_of(toml):
            yellow = self.pack(self.compile(toml))["accents"]["yellow"]
            return [yellow[role] for role in style.BAR_ROLES]

        builtin = ["#e89f08", "#a77d03", "#f4d087"]
        self.assertEqual(
            bar_of('[light.accents]\nyellow = { accent_fill = "#ffcc00" }\n'), builtin
        )
        self.assertEqual(
            bar_of('[light.accents]\nyellow = "#ff0000"\n'), list(bar.derive("#ff0000"))
        )
        self.assertEqual(
            bar_of("[light.rendering]\nflat_selection = true\n"), ["#ffb800"] * 3
        )

    def test_mono_is_text_on_background_with_a_title_bar(self):
        build = self.compile(
            '[light.colors]\ntext = "#402010"\n'
            '[dark.colors]\nbackground = "#000000"\n'
            "[dark.rendering]\nflat_selection = true\n"
        )
        light = self.pack(build)["accents"]["mono"]
        self.assertEqual(
            [light[slot] for slot in ("accent_fill", "accent_text", "selection")],
            ["#402010"] * 3,
        )
        self.assertEqual(light["on_accent"], "#ffffff")
        self.assertEqual(
            [light[role] for role in style.BAR_ROLES],
            ["#2f2f2f", "#1d1d1d", "#828282"],
        )
        dark = self.pack(build, "dark")["accents"]["mono"]
        self.assertEqual(dark["on_accent"], "#000000")
        self.assertEqual([dark[role] for role in style.BAR_ROLES], ["#e8e8e8"] * 3)

    def test_mixed_roles_are_derived_unless_set(self):
        build = self.compile(
            '[light.colors]\nbackground = "#102030"\ntext = "#f0e0d0"\n'
            'accent_fill = "#40a0ff"\ndim = "#123456"\n'
            '[light.accents]\nred = { accent_wash = "#abcdef" }\n'
        )
        colors = self.pack(build)["colors"]
        self.assertEqual(colors["dim"], "#123456")
        self.assertEqual(colors["paragraph"], style.mixed("#f0e0d0", "#102030", 71))
        self.assertEqual(colors["fill"], style.mixed("#102030", "#f0e0d0", 28))
        self.assertEqual(colors["separator"], style.mixed("#102030", "#f0e0d0", 46))
        # A dark background takes the stronger wash.
        self.assertEqual(colors["accent_wash"], style.mixed("#102030", "#40a0ff", 64))
        accents = self.pack(build)["accents"]
        self.assertEqual(accents["red"]["accent_wash"], "#abcdef")
        self.assertEqual(
            accents["teal"]["accent_wash"],
            style.mixed("#102030", accents["teal"]["accent_fill"], 64),
        )

    def test_tints_name_only_tint_roles(self):
        self.rejects(
            "expected one of",
            '[light.tint]\naccent_wash = ["Settings_MainMenu_CheckmarkBlack_Image"]\n',
        )

    def test_contrast_warns_once_per_pair_the_theme_colours(self):
        build = self.compile(
            '[light.colors]\ntext = "#777777"\non_accent = "#dddddd"\n'
            '[light.accents]\nblue = "#007aff"\n'
        )
        about_text = [w for w in build.warnings if w.startswith("light: text on")]
        self.assertEqual(len(about_text), 1)
        self.assertIn("with accent Theme Default", about_text[0])
        # on_accent is an accent role, so its pairs are warned about per accent.
        on_accent = [w for w in build.warnings if w.startswith("light: on_accent")]
        accents = {w.split("with accent ")[1].split(";")[0] for w in on_accent}
        self.assertTrue({"Theme Default", "blue"} <= accents)

    def test_accent_rejections(self):
        cases = {
            'light.accents.blue: expected "#rrggbb" or a table': "blue = 1\n",
            "light.accents.blue.accent_fill: unknown key": 'blue = { accent = "#000000", accent_fill = "#000000" }\n',
            'light.accents.blue.accent: expected "#rrggbb"': 'blue = { accent = "blue" }\n',
            "light.accents.blue.fill: unknown key": 'blue = { fill = "#000000" }\n',
            "light.accents.cyan: unknown key": 'cyan = "#000000"\n',
            "light.accents.mono: Mono follows text and background": 'mono = "#000000"\n',
        }
        for pattern, line in cases.items():
            with self.subTest(pattern):
                self.rejects(pattern, "[light.accents]\n" + line)

    # Rendering

    def test_rendering_booleans_and_the_menu_covers_default(self):
        build = self.compile(
            "[light]\nmenu_covers_default = false\n"
            "[light.rendering]\nflat_selection = true\nflat_now_playing = true\n"
            "[dark]\nmenu_covers_default = true\n"
        )
        self.assertEqual(self.pack(build)["rendering"], 3)
        self.assertEqual(self.pack(build, "dark")["rendering"], 0)
        cases = {
            "light.menu_covers_default: expected true or false": 'menu_covers_default = "off"\n',
            "light.rendering.flat_selection: expected true or false": "[light.rendering]\nflat_selection = 1\n",
            "light.rendering.covers: unknown key; known: cover_radius, flat_icons": "[light.rendering]\ncovers = true\n",
            "light.rendering.selection_bar_radius: expected a whole number from 0 to 11": "[light.rendering]\nselection_bar_radius = 12\n",
            "light.rendering.playback_bar_radius: expected a whole number from 0 to 14": "[light.rendering]\nplayback_bar_radius = 15\n",
            "light.rendering.list_artwork_radius: expected a whole number from 0 to 22": "[light.rendering]\nlist_artwork_radius = true\n",
            "light.rendering.list_artwork_radius: needs selection_bar_radius above 0": "[light.rendering]\nlist_artwork_radius = 4\n",
            "light.rendering.cover_radius: expected a whole number from 0 to 64": "[light.rendering]\ncover_radius = 65\n",
            "light.rendering.menu_covers: unknown key": "[light.rendering]\nmenu_covers = true\n",
        }
        for pattern, line in cases.items():
            with self.subTest(pattern):
                self.rejects(pattern, "[light]\n" + line)

    def test_corner_radii(self):
        build = self.compile(
            "[light.rendering]\nselection_bar_radius = 11\nlist_artwork_radius = 0\n"
            "cover_radius = 64\nplayback_bar_radius = 14\n"
            "[dark.rendering]\nselection_bar_radius = 6\n"
        )
        self.assertEqual(
            self.pack(build)["radii"],
            {"selection": 11, "playback": 14, "artwork": 0, "cover": 64},
        )
        self.assertEqual(
            self.pack(build, "dark")["radii"],
            {"selection": 6, "playback": 0, "artwork": None, "cover": 0},
        )

    # Tints

    def test_grouped_tints_with_globs_and_darkness(self):
        build = self.compile(
            "[light.tint]\n"
            'icon_tint = ["[BET]*", "Alpha", "0xb0"]\n'
            'text = ["Delta", "Nope_*"]\n'
            'darkness_coverage = ["Lambda", "[BT]?eta"]\n'
            'solid_coverage = ["Alpha"]\n'
        )
        tinted = self.pack(build)["tinted"]
        self.assertEqual(
            {t["name"]: (t["role"], t["coverage"]) for t in tinted.values()},
            {
                "Alpha": ("icon_tint", "solid"),
                "Beta": ("icon_tint", "alpha"),
                "Epsilon": ("icon_tint", "alpha"),
                "Eta": ("icon_tint", "alpha"),
                "Theta": ("icon_tint", "darkness"),
                "Lambda": ("icon_tint", "darkness"),
                "Delta": ("text", "alpha"),
            },
        )
        self.assertEqual(
            build.warnings, ["light.tint.text: 'Nope_*' matches no catalog bitmap"]
        )

    def test_tint_rejections(self):
        cases = {
            "light.tint.text: expected a list of catalog names": 'text = "Beta"\n',
            "light.tint.well: expected one of": 'well = ["Alpha"]\n',
            "light.tint.text: Eta is already tinted icon_tint": 'icon_tint = ["Eta"]\ntext = ["[ET]*"]\n',
            "light.tint.darkness_coverage: Alpha has no tint role": 'darkness_coverage = ["Alpha"]\n',
            "light.tint.darkness: expected one of": 'darkness = ["Alpha"]\n',
            "light.tint.solid_coverage: Alpha has no tint role": 'solid_coverage = ["Alpha"]\n',
            "already takes its coverage from darkness": (
                'icon_tint = ["Alpha"]\ndarkness_coverage = ["Alpha"]\n'
                'solid_coverage = ["Alpha"]\n'
            ),
            "light.tint.icon_tint: 'Nope' is not a catalog bitmap name": 'icon_tint = ["Nope"]\n',
            "light.tint.icon_tint: Zeta cannot be tinted": 'icon_tint = ["Zeta"]\n',
            "light.tint.icon_tint: expected a catalog name": "icon_tint = [1]\n",
        }
        for pattern, lines in cases.items():
            with self.subTest(pattern):
                self.rejects(pattern, "[light.tint]\n" + lines)

    def test_icon_tint_follows_accent_text_unless_set(self):
        build = self.compile('[light.colors]\nicon_tint = "#123456"\n')
        self.assertEqual(self.pack(build)["colors"]["icon_tint"], "#123456")
        build = self.compile('[light.colors]\naccent_text = "#654321"\n')
        self.assertEqual(self.pack(build)["colors"]["icon_tint"], "#654321")
        self.rejects("light.icon_tint: unknown key", 'light.icon_tint = "#123456"\n')

    # Derive rules

    def test_glob_rules(self):
        build = self.compile(
            "[light]\n[dark.derive]\n"
            '"*[eE]ta" = { kind = "alias", from_other = true }\n'
            '"Lambda" = { kind = "invert" }\n'
            '"Kappa" = { kind = "alias", source = "Iota" }\n',
            **{
                "light/apple/Beta.png": rgba_png(3, 1, bytes(12)),
                "light/apple/Zeta.png": rgba_png(4, 1, bytes([8, 4, 8, 255]) * 4),
                "light/apple/Eta.png": ART,
                "light/apple/Theta.png": ART,
            },
        )
        records = self.pack(build, "dark")["records"]
        self.assertEqual(
            {
                r["name"]: "pixels" if r["kind"] in rvtfile.PIXEL_KINDS else r["kind"]
                for r in records
            },
            {
                "Beta": "pixels",
                "Zeta": "pixels",
                "Eta": "pixels",
                "Theta": "pixels",
                "Lambda": "invert",
                "Kappa": "alias",
            },
        )
        self.assertEqual(
            sorted(build.resolved["dark"]), ["Beta", "Eta", "Theta", "Zeta"]
        )
        self.assertEqual(
            build.notes,
            [
                "dark.derive.'*[eE]ta' matches 4 bitmaps",
                "dark.derive.'Lambda' matches 1 bitmap",
                "dark.derive.'Kappa' matches 1 bitmap",
            ],
        )
        counts = build.report["appearances"]["dark"]["records"]
        self.assertEqual((counts.get("alias"), counts.get("invert")), (1, 1))
        self.assertEqual(sum(counts.get(k, 0) for k in rvtfile.PIXEL_KINDS), 4)

    def test_rule_rejections(self):
        both = "[light]\n[dark.derive]\n"
        cases = {
            "dark.derive.'Nope_*': matches no catalog bitmap": (
                both + '"Nope_*" = { kind = "invert" }\n',
                {},
            ),
            "dark.derive.'Nope': 'Nope' is not a catalog bitmap name": (
                both + '"Nope" = { kind = "invert" }\n',
                {},
            ),
            "dark.derive.'E*': matches Eta, which has Eta.png": (
                both + '"E*" = { kind = "invert" }\n',
                {"dark/apple/Eta.png": ART},
            ),
            "dark.derive.'Eta': matches Eta, which has Eta.toml": (
                both + '"Eta" = { kind = "invert" }\n',
                {"dark/apple/Eta.toml": 'kind = "invert"\n'},
            ),
            "dark.derive.'*ta': matches Eta, which 'Eta' matches too": (
                both + '"Eta" = { kind = "invert" }\n"*ta" = { kind = "invert" }\n',
                {},
            ),
            "dark.derive.'Eta'.from_other: expected true or false": (
                both + '"Eta" = { kind = "invert", from_other = "light" }\n',
                {},
            ),
            "dark.derive.'Eta': expected a table": (both + '"Eta" = "invert"\n', {}),
            "dark.derive: expected a table of rules": (
                "[light]\n[dark]\nderive = 1\n",
                {},
            ),
            "dark.derive.'Eta'.from_other: Eta has no art in light/apple/": (
                both + '"Eta" = { kind = "invert", from_other = true }\n',
                {},
            ),
            "dark.derive.'Eta'.from_other: Eta is tinted in light/apple/": (
                both.replace("[light]\n", '[light.tint]\ntext = ["Eta"]\n')
                + '"Eta" = { kind = "alias", from_other = true }\n',
                {"light/apple/Eta.png": ART},
            ),
            "dark.tint.Eta: Eta is derived by dark.derive": (
                '[light]\n[dark.tint]\ntext = ["Eta"]\n[dark.derive]\n'
                '"Eta" = { kind = "invert" }\n',
                {},
            ),
        }
        for pattern, (toml, files) in cases.items():
            with self.subTest(pattern):
                self.rejects(pattern, toml, **files)

    def test_template_compiles(self):
        text = theme.template("mine", "Mine")
        (self.root / "theme.toml").write_text(text)
        (self.root / "credits.toml").write_text(theme.credits_template())
        build = compile_theme(self.catalog, self.root)
        self.assertEqual(sorted(self.pack(build)), sorted(self.pack(build, "dark")))
        self.assertEqual(build.warnings, [])
        for key in (
            "background",
            "cover_border",
            "icon_tint",
            "flat_selection",
            "menu_covers_default",
            "darkness_coverage",
        ):
            self.assertIn(key, text)
        for appearance in rvtfile.APPEARANCES:
            for table in ("colors", "accents", "rendering", "tint", "derive"):
                self.assertIn(f"[{appearance}.{table}]", text)


if __name__ == "__main__":
    unittest.main()
