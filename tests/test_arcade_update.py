import unittest

from tools import arcade_update

FILE = f"{arcade_update.ARCADE}/engine/games/arcade/arcade.h"
DIFF = f"""diff --git a/{FILE} b/{FILE}
--- a/{FILE}
+++ b/{FILE}
@@ -17 +17 @@
-#define ARCADE_API_VERSION 3
+#define ARCADE_API_VERSION 4
"""


class ArcadeUpdateTest(unittest.TestCase):
    def test_names_what_a_reader_has_to_check(self):
        text = arcade_update.describe(
            "a" * 40, "b" * 40, DIFF, "vm2.c: new in PodBox\n"
        )
        self.assertIn(f"compare/{'a' * 40}...{'b' * 40}", text)
        self.assertIn("- The game interface went from version 3 to 4.", text)
        self.assertIn("- vm2.c: new in PodBox", text)
        self.assertNotIn("licence lines", text)

    def test_finds_changed_licence_lines(self):
        diff = DIFF + "+ * Copyright (C) 2027 Someone\n"
        self.assertEqual(arcade_update.licence_changes(diff), ["games/arcade/arcade.h"])

    def test_a_plain_update_has_nothing_to_check(self):
        text = arcade_update.describe("a", "b", DIFF.replace("API_VERSION", "X"), "")
        self.assertNotIn("To check", text)

    def test_raises_the_version_once(self):
        manifest = 'version = "0.3.9"\napi = "2.57"\n'
        self.assertEqual(
            arcade_update.next_version(manifest), 'version = "0.3.10"\napi = "2.57"\n'
        )


if __name__ == "__main__":
    unittest.main()
