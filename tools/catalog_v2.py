"""Versioned RVX releases. Only the current listing carries artwork and copy."""

import hashlib
import json
import re
import tomllib
from datetime import datetime, timezone

VERSION = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", re.ASCII)
INDEX = "catalog-v2.json"
RELEASE_FIELDS = (
    "version",
    "api",
    "firmware_id",
    "requires",
    "capabilities",
    "rvx",
    "min_repriseos",
    "models",
    "package",
    "release",
    "stability",
    "note",
    "license",
    "category",
)


def version_key(version):
    if not isinstance(version, str) or not VERSION.fullmatch(version):
        raise ValueError(f"expected a stable x.y.z version: {version!r}")
    return tuple(map(int, version.split(".")))


def policy(path, sources):
    rules = tomllib.loads(path.read_text())
    for identifier, extension in rules.items():
        if identifier not in sources or set(extension) - {
            "deprecated",
            "replacement",
            "releases",
        }:
            raise ValueError(f"unknown extension or policy field: {identifier}")
        if "deprecated" in extension and not isinstance(extension["deprecated"], str):
            raise ValueError("deprecated must explain why")
        if "replacement" in extension and (
            extension["replacement"] not in sources
            or extension["replacement"] == identifier
        ):
            raise ValueError(f"invalid replacement for {identifier}")
        for version, rule in extension.get("releases", {}).items():
            version_key(version)
            if set(rule) - {
                "channel",
                "withdrawn",
                "conflicts",
                "exclude_repriseos",
                "minimum_versions",
            }:
                raise ValueError(f"unknown release policy for {identifier} {version}")
            if rule.get("channel", "stable") not in {"stable", "beta", "nightly"}:
                raise ValueError("unknown release channel")
            if "withdrawn" in rule and not (
                isinstance(rule["withdrawn"], str) and rule["withdrawn"].strip()
            ):
                raise ValueError("withdrawn must explain why")
            for key in ("conflicts", "exclude_repriseos"):
                if not isinstance(rule.get(key, []), list):
                    raise ValueError(f"{key} must be a list")
            for other in rule.get("conflicts", []):
                if other not in sources or other == identifier:
                    raise ValueError(f"invalid conflict with {other}")
            for excluded in rule.get("exclude_repriseos", []):
                version_key(excluded)
            for minimum in rule.get("minimum_versions", {}).values():
                version_key(minimum)
    return rules


def legacy_allowed(rule):
    # Older installers cannot enforce release restrictions.
    return not rule or rule == {"channel": "stable"}


def split(entry, release):
    listing = {k: v for k, v in entry.items() if k not in RELEASE_FIELDS}
    record = {k: entry[k] for k in RELEASE_FIELDS if k in entry}
    record["prerelease"] = release.get("prerelease", False)
    record["changelog"] = release.get("body") or ""
    return listing, record


def assemble(listing, records, rules):
    identifier = listing["id"]
    result = dict(listing)
    for key in ("deprecated", "replacement"):
        result.pop(key, None)
        if key in rules:
            result[key] = rules[key]
    result["releases"] = []
    for version in sorted(records, key=version_key, reverse=True):
        record = dict(records[version])
        rule = rules.get("releases", {}).get(version, {})
        deps = record["requires"] + record["rvx"]["optional"]
        if set(rule.get("minimum_versions", {})) - set(deps):
            raise ValueError(f"{identifier} {version}: minimum for undeclared library")
        record["channel"] = "beta" if record["prerelease"] else "stable"
        record.pop("policy", None)
        if rule:
            record["policy"] = rule
            if not record["prerelease"] or rule.get("channel") == "nightly":
                record["channel"] = rule.get("channel", record["channel"])
        result["releases"].append(record)
    return result


def supports_library(lib, dependent, minimum, imports):
    return (
        lib["category"] == "library"
        and not lib.get("policy", {}).get("withdrawn")
        and lib["firmware_id"] == dependent["firmware_id"]
        and lib["api"].split(".")[0] == dependent["api"].split(".")[0]
        and version_key(lib["version"]) >= version_key(minimum)
        and lib["channel"] in {"stable", dependent["channel"]}
        and imports.issubset(lib["rvx"]["exports"])
    )


def check_libraries(entries, fnv1a):
    # A release can arrive before its library. Keep its identity for inventory.
    for entry in entries.values():
        for record in entry["releases"]:
            rule = record.get("policy", {})
            minimum = rule.get("minimum_versions", {})
            missing = []
            for library in record["requires"]:
                versions = entries.get(library, {}).get("releases", [])
                key = f"{fnv1a(library.encode()):08x}"
                imports = set(record["rvx"]["imports"].get(key, []))
                if not any(
                    supports_library(
                        lib, record, minimum.get(library, "0.0.0"), imports
                    )
                    for lib in versions
                ):
                    missing.append(library)
            record["unavailable_libraries"] = missing
            if rule.get("withdrawn"):
                record["status"] = "withdrawn"
            elif missing:
                record["status"] = "unavailable"
            else:
                record["status"] = "available"


def write_assets(out, files):
    for name, data in files.items():
        path = out / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def publish(out, previous, entries):
    extensions = [entries[k] for k in sorted(entries)]
    if previous.get("extensions") == extensions:
        return
    document = {
        "schema_version": 2,
        "revision": previous.get("revision", 0) + 1,
        "generated_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "extensions": extensions,
    }
    path = out / INDEX
    tmp = path.with_suffix(".tmp")
    tmp.write_text(
        json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    tmp.replace(path)


def verify_assets(out, entries):
    for entry in entries.values():
        assets = [r["package"] for r in entry["releases"]]
        assets.extend(entry["screenshots"])
        if "icon" in entry:
            assets.append(entry["icon"])
        for asset in assets:
            path = out / asset["url"]
            if (
                path.stat().st_size != asset["size"]
                or hashlib.sha256(path.read_bytes()).hexdigest() != asset["sha256"]
            ):
                raise ValueError(f"catalog asset mismatch: {asset['url']}")
