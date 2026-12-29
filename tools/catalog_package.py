"""Verify a catalog package with the SDK selected by SDK."""

import json
import os
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(
    0, str(Path(os.environ.get("SDK", ROOT.parent / "repriseos/rvx-sdk")).resolve())
)
import manifest
import rvx


def module_metadata(doc, package, entries, compiled):
    modules = []
    imports = {}
    exports = set()
    classes = rvx.manifest_module_classes(compiled)
    for i, preload in enumerate(classes):
        entry = entries[i]
        end = entry["offset"] + entry["stored"]
        start_exports = end - rvx.EXPORT.size * entry["exports"]
        start_imports = start_exports - rvx.IMPORT.size * entry["imports"]
        for _, library, name in rvx.IMPORT.iter_unpack(
            package[start_imports:start_exports]
        ):
            imports.setdefault(f"{library:08x}", set()).add(f"{name:08x}")
        for name, _ in rvx.EXPORT.iter_unpack(package[start_exports:end]):
            exports.add(f"{name:08x}")
        modules.append(
            {
                "name": doc["module"][i]["name"],
                "preload": manifest.PRELOAD[preload],
                "image_bytes": entry["text"] + entry["data"] + entry["bss"],
            }
        )
    return {
        "modules": modules,
        "imports": {k: sorted(v) for k, v in sorted(imports.items())},
        "exports": sorted(exports),
    }


def verify(doc, package):
    compiled = manifest.compile_manifest(doc)
    header, entries = rvx.unpack(package)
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

    if hasattr(manifest, "package_libraries"):
        required, optional = manifest.package_libraries(doc)
    elif hasattr(manifest, "libraries"):
        required, optional = manifest.libraries(doc)
    else:
        required, optional = manifest.requires(doc), []
    category = manifest.category(doc)
    if hasattr(manifest, "is_library") and manifest.is_library(doc):
        category = "library"
    entry = {field: doc[field] for field in manifest.TEXT_FIELDS}
    entry.update(
        category=category,
        api=doc["api"],
        requires=required,
        rvx={
            "sdk": f"{header['api'] >> 16}.{header['api'] & 0xFFFF}",
            "manifest_version": manifest.VERSION,
            "optional": optional,
            "content": manifest.content_folders(doc),
            **module_metadata(doc, package, entries, compiled),
        },
        firmware_id=f"{header['firmware']:08x}",
    )
    return entry


if __name__ == "__main__":
    try:
        doc = tomllib.loads(Path(sys.argv[1]).read_text())
        print(json.dumps(verify(doc, Path(sys.argv[2]).read_bytes())))
    except ValueError as exc:
        sys.exit(str(exc))
