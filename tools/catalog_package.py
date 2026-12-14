"""Verify a catalog package with the SDK selected by SDK."""

import json
import os
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(
    0, str(Path(os.environ.get("SDK", ROOT.parent / "osos-lab/rvx-sdk")).resolve())
)
import manifest
import rvx


def verify(doc, package):
    compiled = manifest.compile_manifest(doc)
    header, _ = rvx.unpack(package)
    if (
        header["manifest"] != len(compiled)
        or package[rvx.HEADER.size : rvx.HEADER.size + len(compiled)] != compiled
    ):
        raise ValueError("package contains a different manifest")
    if rvx.fnv1a(package[rvx.HEADER.size :]) != header["body_hash"]:
        raise ValueError("package body checksum mismatch")
    api = manifest.api_word(doc["api"])
    if header["api"] >> 16 != api >> 16 or header["api"] < api:
        raise ValueError("package and manifest API mismatch")

    category = manifest.category(doc)
    if hasattr(manifest, "is_library") and manifest.is_library(doc):
        category = "library"
    entry = {field: doc[field] for field in manifest.TEXT_FIELDS}
    entry.update(
        category=category,
        api=doc["api"],
        requires=manifest.libraries(doc)[0],
        firmware_id=f"{header['firmware']:08x}",
    )
    return entry


if __name__ == "__main__":
    try:
        doc = tomllib.loads(Path(sys.argv[1]).read_text())
        print(json.dumps(verify(doc, Path(sys.argv[2]).read_bytes())))
    except ValueError as exc:
        sys.exit(str(exc))
