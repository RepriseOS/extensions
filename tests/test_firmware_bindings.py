# SPDX-License-Identifier: GPL-3.0-only
"""Check an extension source tree against the SDK used for its build."""

import os
import re
import sys
import tomllib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = Path(os.environ.get("SDK", ROOT.parent / "repriseos/rvx-sdk")) / "osos-2.0.5.h"


def check_sources(root, header):
    symbols = dict(
        re.findall(
            r"^#define ((?:ADDR|SITE)_\w+) (0x[0-9a-fA-F]+)$", header.read_text(), re.M
        )
    )
    if not symbols:
        raise ValueError(f"No firmware symbols found in {header}")
    addresses = {int(value, 16): name for name, value in symbols.items()}
    for path in root.rglob("*"):
        if {"build", ".git", ".sdk", "sdk", "tests"} & set(
            path.relative_to(root).parts
        ):
            continue
        if path.name == "manifest.toml":
            for site in tomllib.loads(path.read_text()).get("site", []):
                fields = {"address": "SITE_"}
                if site.get("kind") == "vtable":
                    fields["expected"] = "ADDR_"
                for field, prefix in fields.items():
                    value = site.get(field)
                    if not str(value).startswith(prefix) or value not in symbols:
                        yield f"{path}: {site.get('name', 'site')} {field} needs a generated {prefix} name"
        elif path.suffix in {".c", ".h", ".S"}:
            for number, line in enumerate(
                path.read_text(errors="replace").splitlines(), 1
            ):
                for literal in re.findall(
                    r"\b0[xX][0-9a-fA-F]{7,8}(?=[uUlL]*\b)", line
                ):
                    name = addresses.get(int(literal, 16))
                    if name:
                        yield f"{path}:{number}: use {name} for {literal}"


class FirmwareBindings(unittest.TestCase):
    def test_extensions_use_named_addresses(self):
        self.assertEqual(list(check_sources(ROOT / "extensions", HEADER)), [])


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 tests/test_firmware_bindings.py <extension checkout>")
    errors = list(check_sources(Path(sys.argv[1]), HEADER))
    if errors:
        sys.exit("\n".join(errors))
