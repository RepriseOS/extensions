import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import catalog_sign
import catalog_v2

import catalog


class CatalogHistoryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.out = Path(temp.name)
        self.index = self.out / catalog_v2.INDEX
        self.sources = {"player": {"repo": "creator/player"}}
        self.releases = [{"tag_name": "v1.0.0", "prerelease": False}]
        releases = patch.object(catalog, "all_releases", return_value=self.releases)
        releases.start()
        self.addCleanup(releases.stop)
        download = patch.object(catalog, "download_release", side_effect=self.fetch)
        self.fetches = download.start()
        self.addCleanup(download.stop)

    def fetch(self, identifier, source, release):
        version = release["tag_name"][1:]
        data = version.encode()
        url = f"assets/{identifier}/{version}.rvx"
        return {
            "id": identifier,
            "repo": source["repo"],
            "tag_prefix": "v",
            "source_path": "",
            "version": version,
            "name": f"Name at {version}",
            "screenshots": [],
            "release": {"tag": release["tag_name"]},
            "api": "2.20",
            "firmware_id": "660eb6ff",
            "requires": [],
            "category": "media",
            "rvx": {"optional": []},
            "package": {
                "url": url,
                "size": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            },
        }, {url: data}

    def sync(self, rules=None):
        self.assertEqual(catalog.generate_v2(self.sources, self.out, rules or {}), [])
        return json.loads(self.index.read_bytes())

    def test_numeric_history_and_unreleased_apis_keep_v1_gate(self):
        self.releases.extend(
            [
                {"tag_name": "v1.10.0", "prerelease": True, "body": "Upcoming"},
                {"tag_name": "v1.2.0", "prerelease": False},
                {"tag_name": "other/v2.0.0", "prerelease": False},
            ]
        )
        with patch.object(catalog, "core_releases", return_value=[("0.5.3", 0x20006)]):
            self.assertEqual(
                catalog.generate(self.sources, self.out, catalog.remote), []
            )
            self.assertEqual(
                json.loads((self.out / "catalog-v1.json").read_bytes())["extensions"],
                [],
            )
            entry = self.sync()["extensions"][0]
        self.assertEqual(entry["name"], "Name at 1.10.0")
        releases = entry["releases"]
        self.assertEqual([r["version"] for r in releases], ["1.10.0", "1.2.0", "1.0.0"])
        self.assertEqual(releases[0]["channel"], "beta")
        self.assertEqual(releases[0]["changelog"], "Upcoming")
        self.assertNotIn("screenshots", releases[0])
        self.assertNotIn("min_repriseos", releases[1])

    def test_identical_refresh_reuses_verified_history(self):
        self.sync()
        data = self.index.read_bytes()
        self.sync()
        self.assertEqual(self.fetches.call_count, 1)
        self.assertEqual(data, self.index.read_bytes())
        self.releases.clear()
        self.sync()
        self.assertEqual(data, self.index.read_bytes())
        self.sources.clear()
        self.assertEqual(self.sync()["extensions"], [])

    def test_release_notes_change_without_download(self):
        self.sync()
        self.releases[0]["body"] = "Fixes"
        updated = self.sync()
        self.assertEqual(self.fetches.call_count, 1)
        self.assertEqual(updated["revision"], 2)
        self.assertEqual(updated["extensions"][0]["releases"][0]["changelog"], "Fixes")

    def test_invalid_older_tag_does_not_block_migration(self):
        with patch.object(catalog, "core_releases", return_value=[("0.6.0", 0x20014)]):
            self.assertEqual(
                catalog.generate(self.sources, self.out, catalog.remote), []
            )
        self.releases.append({"tag_name": "v0.9.0", "prerelease": False})

        def historical(*args):
            if args[2]["tag_name"] == "v0.9.0":
                raise ValueError("invalid legacy manifest")
            return self.fetch(*args)

        self.fetches.side_effect = historical
        with patch("sys.stderr") as stderr:
            releases = self.sync()["extensions"][0]["releases"]
        self.assertIn("invalid legacy manifest", str(stderr.write.call_args_list))
        self.assertEqual([r["version"] for r in releases], ["1.0.0"])

    def test_incomplete_bootstrap_keeps_v1_and_does_not_create_v2(self):
        with patch.object(catalog, "core_releases", return_value=[("0.6.0", 0x20014)]):
            self.assertEqual(
                catalog.generate(self.sources, self.out, catalog.remote), []
            )
        self.releases.clear()
        with self.assertRaisesRegex(ValueError, "cannot verify the v1 package"):
            self.sync()
        self.assertFalse(self.index.exists())
        self.assertTrue((self.out / "catalog-v1.json").exists())

    def test_changed_source_drops_history(self):
        self.sync()
        self.sources["player"]["repo"] = "new/player"
        self.releases.clear()
        self.assertEqual(self.sync()["extensions"], [])

    def test_failed_release_preserves_signed_content(self):
        before = self.sync()
        self.releases.append({"tag_name": "v2.0.0", "prerelease": False})
        self.fetches.side_effect = ValueError("invalid package")
        errors = catalog.generate_v2(self.sources, self.out, {})
        self.assertIn("invalid package", errors[0])
        self.assertEqual(before, json.loads(self.index.read_bytes()))

    def test_corrupt_cached_package_is_rejected(self):
        record = self.sync()["extensions"][0]["releases"][0]
        (self.out / record["package"]["url"]).write_bytes(b"9.9.9")
        with self.assertRaisesRegex(ValueError, "asset mismatch"):
            self.sync()

    def test_policy_applies_and_can_be_removed_without_republishing_packages(self):
        self.sync()
        rules = {
            "player": {
                "deprecated": "Retired",
                "releases": {
                    "1.0.0": {
                        "withdrawn": "Bad release",
                        "exclude_repriseos": ["0.5.0"],
                    }
                },
            }
        }
        changed = self.sync(rules)
        self.assertEqual(changed["revision"], 2)
        entry = changed["extensions"][0]
        self.assertEqual(entry["deprecated"], "Retired")
        self.assertEqual(entry["releases"][0]["status"], "withdrawn")
        restored = self.sync()["extensions"][0]
        self.assertNotIn("deprecated", restored)
        self.assertNotIn("policy", restored["releases"][0])
        self.assertEqual(restored["releases"][0]["status"], "available")
        self.assertEqual(self.fetches.call_count, 1)

    def test_policy_cannot_promote_a_github_prerelease(self):
        self.releases[0]["prerelease"] = True
        rules = {"player": {"releases": {"1.0.0": {"channel": "stable"}}}}
        release = self.sync(rules)["extensions"][0]["releases"][0]
        self.assertEqual(release["channel"], "beta")

    def test_marking_a_published_release_beta_restores_the_previous_stable(self):
        self.releases.append({"tag_name": "v2.0.0", "prerelease": False})
        with patch.object(catalog, "core_releases", return_value=[("0.6.0", 0x20014)]):
            for flag, expected in [(False, "2.0.0"), (True, "1.0.0")]:
                self.releases[1]["prerelease"] = flag
                errors = catalog.generate(
                    self.sources, self.out, catalog.remote, check_prereleases=True
                )
                self.assertEqual(errors, [])
                legacy = json.loads((self.out / "catalog-v1.json").read_bytes())
                self.assertEqual(legacy["extensions"][0]["version"], expected)
                latest = self.sync()["extensions"][0]["releases"][0]
                self.assertEqual(latest["channel"], "beta" if flag else "stable")

    def test_withdrawal_removes_already_published_v1_version(self):
        self.releases.append({"tag_name": "v2.0.0", "prerelease": False})
        rules = {"player": {"releases": {"2.0.0": {"withdrawn": "Broken"}}}}
        with patch.object(catalog, "core_releases", return_value=[("0.6.0", 0x20014)]):
            self.assertEqual(
                catalog.generate(self.sources, self.out, catalog.remote), []
            )

            def fetch(*args):
                return catalog.remote(*args, rules=rules)

            self.assertEqual(catalog.generate(self.sources, self.out, fetch, rules), [])
        legacy = json.loads((self.out / "catalog-v1.json").read_bytes())["extensions"][
            0
        ]
        self.assertEqual(legacy["version"], "1.0.0")
        self.assertNotIn("rvx", legacy)

    def test_promotion_cannot_replace_bytes(self):
        self.releases[0]["prerelease"] = True
        before = self.sync()
        self.releases[0]["prerelease"] = False

        def changed(*args):
            entry, files = self.fetch(*args)
            entry["package"]["sha256"] = "a" * 64
            return entry, files

        self.fetches.side_effect = changed
        self.assertIn(
            "version bump", catalog.generate_v2(self.sources, self.out, {})[0]
        )
        self.assertEqual(json.loads(self.index.read_bytes()), before)
        self.fetches.side_effect = self.fetch
        self.assertEqual(
            self.sync()["extensions"][0]["releases"][0]["channel"], "stable"
        )

    def test_policy_validation(self):
        path = self.out / "policy.toml"
        for field in [
            'channel="unknown"',
            "withdrawn=true",
            'conflicts=["player"]',
            'exclude_repriseos=["latest"]',
            "typo=true",
        ]:
            path.write_text(f'[player.releases."1.0.0"]\n{field}\n')
            with self.subTest(field=field), self.assertRaises(ValueError):
                catalog_v2.policy(path, self.sources)
        path.write_text('[player.releases."1.0.0"]\nminimum_versions={dsp="1.0.0"}')
        with self.assertRaisesRegex(ValueError, "undeclared"):
            self.sync(catalog_v2.policy(path, self.sources))

    def test_actual_rvx_libraries_and_memory(self):
        sources = catalog.registry(catalog.ROOT / "catalog/sources.toml")
        packages = catalog.ROOT / "build/Extensions"
        selected = {
            i: sources[i]
            for i in ("crossfeed", "dsp", "appearance", "extension-management")
        }
        self.assertEqual(catalog.generate_v2(selected, self.out, {}, packages), [])
        entries = {
            e["id"]: e["releases"][0]
            for e in json.loads(self.index.read_bytes())["extensions"]
        }
        effect = entries["crossfeed"]
        dsp = entries["dsp"]
        self.assertEqual(effect["requires"], ["dsp"])
        self.assertEqual(effect["status"], "available")
        self.assertEqual(entries["appearance"]["rvx"]["content"], ["Themes", "Fonts"])
        manager = entries["extension-management"]
        self.assertEqual(manager["requires"], [])
        self.assertEqual(manager["rvx"]["optional"], ["reprise"])
        self.assertEqual(effect["rvx"]["manifest_version"], 5)
        self.assertGreater(effect["rvx"]["modules"][0]["image_bytes"], 0)
        self.assertEqual(effect["rvx"]["modules"][0]["preload"], "always")
        key = f"{catalog.rvx.fnv1a(b'dsp'):08x}"
        self.assertTrue(
            set(effect["rvx"]["imports"][key]) <= set(dsp["rvx"]["exports"])
        )
        self.assertFalse(catalog_v2.supports_library(dsp, effect, "0.0.0", {"missing"}))
        for rules in [
            {"dsp": {"releases": {dsp["version"]: {"withdrawn": "Broken"}}}},
            {
                "crossfeed": {
                    "releases": {
                        effect["version"]: {"minimum_versions": {"dsp": "9.0.0"}}
                    }
                }
            },
        ]:
            self.assertEqual(
                catalog.generate_v2(selected, self.out, rules, packages), []
            )
            entry = next(
                e
                for e in json.loads(self.index.read_bytes())["extensions"]
                if e["id"] == "crossfeed"
            )
            self.assertEqual(entry["releases"][0]["unavailable_libraries"], ["dsp"])
            self.assertEqual(entry["releases"][0]["status"], "unavailable")


class CatalogSigningTests(unittest.TestCase):
    def test_edited_index_and_wrong_signer_fail(self):
        private = subprocess.check_output(
            ["openssl", "genpkey", "-algorithm", "ED25519"]
        )
        other = subprocess.check_output(["openssl", "genpkey", "-algorithm", "ED25519"])
        public = subprocess.check_output(["openssl", "pkey", "-pubout"], input=private)
        with tempfile.TemporaryDirectory() as directory:
            index = Path(directory) / "catalog-v2.json"
            index.write_bytes(b'{"schema_version":2}')
            signature = Path(directory) / "catalog-v2.json.sig"
            catalog_sign.sign(index, signature, public.decode(), private.decode())
            with self.assertRaises(subprocess.CalledProcessError):
                catalog_sign.sign(index, signature, public.decode(), other.decode())
            catalog_sign.verify(index, signature, public.decode())
            index.write_bytes(b'{"schema_version":3}')
            with self.assertRaises(subprocess.CalledProcessError):
                catalog_sign.verify(index, signature, public.decode())
