import json
import os
import struct
import subprocess
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import catalog

BUILD_PACKAGE = """
import sys, tomllib
sys.path.insert(0, sys.argv[1])
import manifest, rvx
doc = tomllib.loads(sys.stdin.read())
compiled = manifest.compile_manifest(doc)
module = rvx.MODULE.pack(4, 0, 0, 0, 0, 0, 0) + bytes(4)
package, _ = rvx.pack_extension(
    compiled, [("main", module)], [], manifest.api_word(doc["api"]), 0x660eb6ff
)
sys.stdout.buffer.write(package)
"""


class CatalogFormatTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sdks = {
            4: Path(os.environ.get("SDK_V4", catalog.ROOT / ".sdk-v4/rvx-sdk")),
            5: Path(catalog.manifest.__file__).parent,
        }
        cls.fixtures = {version: cls.build(version) for version in (4, 5)}

    @classmethod
    def build(cls, version, library=False, capabilities=None):
        api = "2.4" if version == 4 else "2.6"
        category = "library" if version == 4 and library else "system"
        document = f'''id = "example"
name = "Example"
description = "A catalog test."
version = "1.0.0"
author = "Example author"
license = "GPL-3.0-only"
api = "{api}"
'''
        if version == 4 or not library:
            document += f'category = "{category}"\n'
        if library:
            document += 'exports = ["example_call"]\n'
        if version == 5:
            document += 'repository = "https://example.com/issues"\n'
            if library:
                document += "library = true\n"
        elif not library:
            document += '[libraries]\nrequired = ["dsp"]\n'
        if capabilities:
            document += f"capabilities = {json.dumps(capabilities)}\n"
        document += '[[module]]\nname = "main"\ntrigger = "always"\n'
        result = subprocess.run(
            [sys.executable, "-c", BUILD_PACKAGE, str(cls.sdks[version])],
            input=document.encode(),
            capture_output=True,
            check=False,
        )
        if result.returncode:
            raise RuntimeError(result.stderr.decode())
        return document.encode(), result.stdout

    def snapshot(self, document, package):
        files = {
            "manifest.toml": document,
            "listing.toml": b'details = "A test extension."\n',
        }
        return catalog.snapshot(
            "example",
            {"repo": "creator/example"},
            "1.0.0",
            files.__getitem__,
            package,
            None,
        )[0]

    def test_both_formats_preserve_metadata_and_package(self):
        for version, (document, package) in self.fixtures.items():
            with self.subTest(version=version):
                entry = self.snapshot(document, package)
                self.assertEqual(entry["id"], "example")
                self.assertEqual(entry["firmware_id"], "660eb6ff")
                self.assertEqual(entry["category"], "system")
                self.assertEqual(entry["rvx"]["manifest_version"], version)
                self.assertEqual(entry["rvx"]["sdk"], entry["api"])
                self.assertEqual(entry["package"]["size"], len(package))
                self.assertEqual(
                    entry["repository"],
                    "https://github.com/creator/example"
                    if version == 4
                    else "https://example.com/issues",
                )
                self.assertEqual(entry["requires"], ["dsp"] if version == 4 else [])

    def test_capabilities_reach_the_release_record(self):
        for value in (None, ["interface", "raw-sites"]):
            with self.subTest(capabilities=value):
                entry = self.snapshot(*self.build(5, capabilities=value))
                self.assertEqual(entry.get("capabilities"), value)
                listing, record = catalog.catalog_v2.split(entry, {})
                self.assertEqual(record.get("capabilities"), value)
                self.assertNotIn("capabilities", listing)

    def test_api1_uses_original_required_library_format(self):
        sdk = Path(os.environ.get("SDK_API1", catalog.ROOT / ".sdk-api1/rvx-sdk"))
        document = self.fixtures[4][0].replace(b'api = "2.4"', b'api = "1.82"')
        document = document.replace(b"[libraries]\nrequired =", b"requires =")
        package = subprocess.check_output(
            [sys.executable, "-c", BUILD_PACKAGE, str(sdk)], input=document
        )
        entry = self.snapshot(document, package)
        self.assertEqual(entry["requires"], ["dsp"])
        self.assertEqual(entry["rvx"]["optional"], [])
        self.assertEqual(entry["rvx"]["sdk"], "1.82")

    def test_both_formats_reject_different_tagged_manifest(self):
        for version, (document, package) in self.fixtures.items():
            with self.subTest(version=version):
                changed = document.replace(
                    b"A catalog test.", b"Different description."
                )
                with self.assertRaisesRegex(ValueError, "different manifest"):
                    self.snapshot(changed, package)

    def test_both_formats_reject_corrupt_body(self):
        for version, (document, package) in self.fixtures.items():
            with self.subTest(version=version):
                corrupt = bytearray(package)
                corrupt[-1] ^= 1
                with self.assertRaisesRegex(ValueError, "checksum"):
                    self.snapshot(document, corrupt)

    def test_both_formats_reject_package_api_mismatch(self):
        for version, (document, package) in self.fixtures.items():
            with self.subTest(version=version):
                corrupt = bytearray(package)
                struct.pack_into("<I", corrupt, 8, 0x20003)
                with self.assertRaisesRegex(ValueError, "API mismatch"):
                    self.snapshot(document, corrupt)

    def test_both_library_formats_keep_library_category(self):
        for version in (4, 5):
            with self.subTest(version=version):
                entry = self.snapshot(*self.build(version, library=True))
                self.assertEqual(entry["category"], "library")

    def test_release_gate_accepts_v4_and_holds_unreleased_v5(self):
        with patch.object(catalog, "core_releases", return_value=[("0.5.1", 0x20004)]):
            entry = self.snapshot(*self.fixtures[4])
            catalog.require_release("example", entry)
            self.assertEqual(entry["min_repriseos"], "0.5.1")
            with self.assertRaises(catalog.HeldBack):
                catalog.require_release("example", self.snapshot(*self.fixtures[5]))

    def test_v5_still_requires_repository(self):
        document, package = self.fixtures[5]
        document = document.replace(b'repository = "https://example.com/issues"\n', b"")
        with self.assertRaisesRegex(ValueError, "missing repository"):
            self.snapshot(document, package)

    def test_missing_legacy_sdk_fails_closed(self):
        with patch.dict(os.environ, {"SDK_V4": str(catalog.ROOT / "missing-sdk")}):
            with self.assertRaisesRegex(ValueError, "SDK_V4"):
                self.snapshot(*self.fixtures[4])

    def test_unknown_and_truncated_formats_are_rejected(self):
        document, package = self.fixtures[4]
        corrupt = bytearray(package)
        struct.pack_into("<I", corrupt, catalog.rvx.HEADER.size + 4, 6)
        for invalid in (b"", package[:30], corrupt):
            with self.subTest(size=len(invalid)), self.assertRaises(ValueError):
                self.snapshot(document, invalid)
