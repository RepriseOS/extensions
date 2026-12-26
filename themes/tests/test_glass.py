# SPDX-License-Identifier: GPL-3.0-only
"""[light.glass] and [dark.glass]: the values, their bytes and the refusals."""

import unittest

import test_theme

from rvt import glass, inspector, rvtfile

# Not a name of this module, or its tests would run here too.
Helpers = [test_theme.ThemeTests]


class GlassTests(unittest.TestCase):
    setUp, tearDown = Helpers[0].setUp, Helpers[0].tearDown
    compile, pack, rejects = Helpers[0].compile, Helpers[0].pack, Helpers[0].rejects

    def test_a_theme_without_the_table_has_no_section(self):
        build = self.compile("[light]\n[dark]\n[dark.glass]\n")
        header = rvtfile.decode_file(build.data)
        self.assertEqual(list(header["glass"]), ["dark"])
        self.assertEqual(self.pack(build)["glass"], {})
        self.assertEqual(self.pack(build)["radii"]["selection"], 0)

    def test_an_empty_table_turns_the_panes_on(self):
        build = self.compile("[light.glass]\n[dark.glass]\n")
        self.assertEqual(list(self.pack(build)["glass"]), ["now_playing", "cover_flow"])
        self.assertEqual(self.pack(build)["radii"]["selection"], 0)

    def test_every_element_with_its_defaults(self):
        build = self.compile(
            "[light.glass]\nselection_bar = true\n[dark.glass]\nselection_bar = true\n"
        )
        for appearance in ("light", "dark"):
            pack = self.pack(build, appearance)
            self.assertEqual(list(pack["glass"]), list(glass.ELEMENTS))
            self.assertEqual(pack["radii"]["selection"], 11)
            self.assertEqual(
                build.report["appearances"][appearance]["glass"],
                glass.DEFAULTS[appearance],
            )
        bubble = self.pack(build, "dark")["glass"]["cover_flow"]
        self.assertEqual(
            bubble,
            dict(
                tint_red=255,
                tint_green=255,
                tint_blue=255,
                tint_top=15,
                tint_bottom=5,
                light_top=140,
                light_side=41,
                light_bottom=79,
                edge_shade=8,
                shadow=0,
                bend=9,
                saturation=160,
                clearness=11,
                edge_reflection=230,
                edge_spill=99,
                edge_min_brightness=89,
                radius=22,
                flags=0,
                min_width=170,
                max_width=300,
            ),
        )

    def test_elements_and_shared_values(self):
        build = self.compile(
            '[light.glass]\ntint = "#102030"\nshadow = 0\n'
            "[light.glass.cover_flow]\nshadow = 100\nmin_width = 60\nmax_width = 61\n"
            "[light.glass.now_playing]\nfit_controls = false\nround_scrubber = true\n"
            'bar_height = 9\ngroove_color = "#a0b0c0"\ngroove_opacity = 100\n'
        )
        pack = self.pack(build)
        self.assertEqual(list(pack["glass"]), ["now_playing", "cover_flow"])
        self.assertEqual(pack["radii"]["selection"], 0)
        playing, bubble = pack["glass"].values()
        self.assertEqual((playing["tint_red"], playing["tint_blue"]), (0x10, 0x30))
        self.assertEqual((playing["shadow"], bubble["shadow"]), (0, 255))
        self.assertEqual((bubble["min_width"], bubble["max_width"]), (60, 60))
        self.assertEqual(
            playing["flags"], rvtfile.GLASS_FLAG_FULL | rvtfile.GLASS_FLAG_SCRUBBER
        )
        self.assertEqual(
            (playing["bar_height"], playing["groove_color"][:6]), (9, "a0b0c0")
        )
        self.assertIn(
            "glass         now_playing, cover_flow",
            inspector.describe(inspector.inspect(build.data)),
        )

    def test_the_selection_bar_ignores_shared_values(self):
        pack = self.pack(
            self.compile("[light.glass]\ntint_top = 0\nselection_bar = true\n")
        )
        bar = pack["glass"]["selection_bar"]
        self.assertEqual((bar["tint_top"], bar["flags"]), (199, 1))
        self.assertEqual(pack["glass"]["cover_flow"]["tint_top"], 0)

    def test_all_elements_off_is_no_glass(self):
        build = self.compile("[light.glass]\nnow_playing = false\ncover_flow = false\n")
        self.assertEqual(rvtfile.decode_file(build.data)["glass"], {})

    def test_rejections(self):
        for pattern, toml in {
            "light.glass: expected a table": "[light]\nglass = true\n",
            "light.glass.radius: unknown key": "[light.glass]\nradius = 1\n",
            "light.glass.tint: expected": '[light.glass]\ntint = "white"\n',
            "light.glass.bend: expected a whole number from 0 to 10": "[light.glass]\nbend = 11\n",
            "light.glass.saturation: expected a whole number from 0 to 200": "[light.glass]\nsaturation = 201\n",
            "light.glass.edge_shade: expected a whole number": "[light.glass]\nedge_shade = true\n",
            "light.glass.cover_flow: expected true, false or a table": "[light.glass]\ncover_flow = 1\n",
            "light.glass.cover_flow.bar_height: unknown key": "[light.glass.cover_flow]\nbar_height = 4\n",
            "light.glass.cover_flow.corner_radius: expected a whole number from 0 to 22": "[light.glass.cover_flow]\ncorner_radius = 23\n",
            "light.glass.cover_flow.min_width: is greater than max_width": "[light.glass.cover_flow]\nmin_width = 200\nmax_width = 100\n",
            "light.glass.now_playing.corner_radius: expected a whole number from 0 to 15": "[light.glass.now_playing]\ncorner_radius = 16\n",
            "light.glass.now_playing.round_scrubber: expected true or false": "[light.glass.now_playing]\nround_scrubber = 1\n",
            "light.glass.selection_bar.clearness: unknown key": "[light.glass.selection_bar]\nclearness = 4\n",
            "light.glass.selection_bar: needs selection_bar_radius above 0": "[light.rendering]\nselection_bar_radius = 0\n[light.glass]\nselection_bar = true\n",
        }.items():
            with self.subTest(pattern):
                self.rejects(pattern, toml)

    def test_damaged_sections(self):
        good = bytearray(glass.encode(glass.DEFAULTS["dark"]))
        glass.decode(bytes(good), "glass")
        cover = rvtfile.GLASS_PANES + rvtfile.GLASS_PANE_BYTES
        for at, value in (
            (0, 0),
            (0, 8),
            (1, 1),
            (cover + rvtfile.GLASS_FIELDS["bend"], 11),
            (cover + rvtfile.GLASS_FIELDS["clearness"], 33),
            (cover + rvtfile.GLASS_FIELDS["radius"], 23),
            (cover + rvtfile.GLASS_FIELDS["flags"], 8),
            (cover + rvtfile.GLASS_FIELDS["extra"], 200),
            (rvtfile.GLASS_PANES + rvtfile.GLASS_FIELDS["extra"], 1),
        ):
            with self.subTest(at=at, value=value), self.assertRaises(ValueError):
                bad = bytearray(good)
                bad[at] = value
                glass.decode(bytes(bad), "glass")
        with self.assertRaises(ValueError):
            glass.decode(bytes(good[:-1]), "glass")


if __name__ == "__main__":
    unittest.main()
