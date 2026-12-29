"""Build the static RVX catalog from reviewed sources and tagged release assets."""

import argparse
import hashlib
import io
import json
import os
import re
import struct
import subprocess
import sys
import tarfile
import tempfile
import tomllib
from functools import cache, partial
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import quote
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(
    0, str(Path(os.environ.get("SDK", ROOT.parent / "repriseos/rvx-sdk")).resolve())
)
import catalog_package
import catalog_v2
import manifest
import rvx
from catalog_v2 import VERSION, version_key

RAW_VALUE_NOTICES = 30
REPO = re.compile(r"[A-Za-z0-9_-]+/[A-Za-z0-9_.-]+")
FIRST_PARTY = "RepriseOS/repriseos-extensions"
CORE = "RepriseOS/repriseos"
CORE_API = re.compile(r"^RV_API := (\d+)\.(\d+)$", re.MULTILINE)
MIB = 1024 * 1024
RAW_VALUE_SOURCE_BYTES = 256 * MIB


def required_libraries(doc):
    """The required library ids. For SDKs older than RVX API 1.84, which have no
    libraries(), the table is read here."""
    if hasattr(manifest, "package_libraries"):
        return manifest.package_libraries(doc)[0]
    if hasattr(manifest, "libraries"):
        return manifest.libraries(doc)[0]
    if "libraries" in doc:
        required = doc["libraries"].get("required", [])
        if not isinstance(required, list) or not all(
            isinstance(i, str) for i in required
        ):
            raise ValueError("libraries.required is a list of extension ids")
        return required
    return manifest.requires(doc)


def relative(value):
    if not isinstance(value, str) or not all(
        re.fullmatch(r"[a-zA-Z0-9_-][a-zA-Z0-9_.-]*", part) for part in value.split("/")
    ):
        raise ValueError(f"expected a relative repository path: {value!r}")
    return value


def registry(path):
    sources = tomllib.loads(path.read_text())
    for identifier, source in sources.items():
        if (
            not manifest.ID_PATTERN.fullmatch(identifier)
            or identifier in manifest.RESERVED_IDS
        ):
            raise ValueError(f"invalid extension ID: {identifier}")
        if not isinstance(source, dict) or set(source) - {"repo", "path", "tag_prefix"}:
            raise ValueError(f"invalid source: {identifier}")
        if not REPO.fullmatch(source.get("repo", "")) or source["repo"].split("/")[
            1
        ] in {".", ".."}:
            raise ValueError(f"invalid GitHub repository: {identifier}")
        if "path" in source:
            relative(source["path"])
        relative(source.get("tag_prefix", "v"))
    return sources


def read_url(url, limit, api=False):
    headers = {"User-Agent": "RepriseOS-extension-catalog"}
    if api and os.environ.get("GITHUB_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]
    with urlopen(Request(url, headers=headers), timeout=30) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f"file exceeds {limit} bytes: {url}")
    return data


def api_json(repo, path):
    return json.loads(
        read_url(f"https://api.github.com/repos/{repo}/{path}", 16 * MIB, api=True)
    )


@cache
def all_releases(repo):
    result = []
    page = 1
    while True:
        batch = api_json(repo, f"releases?per_page=100&page={page}")
        result.extend(r for r in batch if not r["draft"])
        if len(batch) < 100:
            return result
        page += 1


def releases(repo):
    return [r for r in all_releases(repo) if not r["prerelease"]]


def newest(source, rules=None):
    prefix = source.get("tag_prefix", "v")
    candidates = {}
    for release in releases(source["repo"]):
        tag = release["tag_name"]
        if tag.startswith(prefix) and VERSION.fullmatch(tag[len(prefix) :]):
            version = tag[len(prefix) :]
            if catalog_v2.legacy_allowed((rules or {}).get(version, {})):
                candidates[version_key(version)] = release
    return candidates[max(candidates)] if candidates else None


class HeldBack(Exception):
    """A verified release whose RVX API no RepriseOS release provides yet."""

    def __init__(self, message, entry):
        super().__init__(message)
        self.entry = entry


@cache
def core_releases():
    result = []
    for release in releases(CORE):
        tag = release["tag_name"]
        if not tag.startswith("v") or not VERSION.fullmatch(tag[1:]):
            continue
        # The SDK declares the core's API here; releases before RVX lack the file.
        url = f"https://raw.githubusercontent.com/{CORE}/{quote(tag, safe='')}/rvx-sdk/rv_firmware.mk"
        try:
            config = read_url(url, MIB).decode()
        except HTTPError as exc:
            if exc.code == 404:
                continue
            raise
        match = CORE_API.search(config)
        if not match:
            raise ValueError(f"RepriseOS {tag} declares no recognizable RVX API")
        result.append((tag[1:], int(match[1]) << 16 | int(match[2])))
    return sorted(result, key=lambda r: version_key(r[0]))


def first_release(api):
    return next(
        (v for v, word in core_releases() if word >> 16 == api >> 16 and word >= api),
        None,
    )


def require_release(identifier, entry):
    """Raise min_repriseos to the first release whose core loads the entry.

    Raises HeldBack when no release loads it yet.
    """
    core = first_release(manifest.api_word(entry["api"]))
    if not core:
        raise HeldBack(
            f"{identifier} {entry['version']} waits for a RepriseOS release with RVX API {entry['api']}",
            entry,
        )
    if version_key(core) > version_key(entry.get("min_repriseos", "0.0.0")):
        entry["min_repriseos"] = core


def required_text(value, name):
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f"missing text for {name}")
    return value


def package_metadata(document, package):
    if len(package) < rvx.HEADER.size + 8:
        raise ValueError("short package manifest")
    magic, version = struct.unpack_from("<II", package, rvx.HEADER.size)
    if magic != manifest.MAGIC or version not in (4, 5):
        raise ValueError(
            f"unsupported package manifest: {magic:08x}, version {version}"
        )
    if version == manifest.VERSION:
        return catalog_package.verify(tomllib.loads(document.decode()), package)

    api1 = struct.unpack_from("<I", package, 8)[0] >> 16 == 1
    variable = "SDK_API1" if api1 else "SDK_V4"
    folder = ".sdk-api1" if api1 else ".sdk-v4"
    sdk = Path(os.environ.get(variable, ROOT / folder / "rvx-sdk")).resolve()
    if not (sdk / "manifest.py").is_file():
        raise ValueError(
            f"manifest v4 validation needs {variable} pointing to the pinned rvx-sdk"
        )
    # SDK modules use the same import names, so keep the older SDK in its own process.
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        manifest_path = folder / "manifest.toml"
        package_path = folder / "extension.rvx"
        manifest_path.write_bytes(document)
        package_path.write_bytes(package)
        result = subprocess.run(
            [
                sys.executable,
                catalog_package.__file__,
                str(manifest_path),
                str(package_path),
            ],
            env=os.environ | {"SDK": str(sdk)},
            capture_output=True,
            text=True,
            check=False,
        )
    if result.returncode:
        raise ValueError(result.stderr.strip())
    return json.loads(result.stdout)


def carries_notice(package):
    """Whether a package holds the Notice page the packer writes from its
    credits.toml, entry `notice`."""
    try:
        _, entries = rvx.unpack(package)
    except ValueError:
        return False
    return any(entry["name"] == rvx.fnv1a(b"notice") for entry in entries)


def missing_notice(identifier, source, has_notice):
    """The warning for an outside package without a Notice page: Settings >
    RepriseOS Info then shows only its manifest details. None for a
    first-party package or one with a Notice page."""
    if source["repo"] == FIRST_PARTY or has_notice:
        return None
    return (
        f"{identifier} carries no Notice page. Settings > RepriseOS Info shows"
        " only its name, version, author, licence and repository."
    )


def snapshot(identifier, source, version, read_file, package, release):
    document = read_file("manifest.toml")
    doc = tomllib.loads(document.decode())
    if doc["id"] != identifier or doc["version"] != version:
        raise ValueError("release tag, registered ID and manifest must agree")
    version_key(version)
    warning = missing_notice(identifier, source, carries_notice(package))
    if warning:
        print(warning, file=sys.stderr)
    entry = package_metadata(document, package)
    entry.setdefault("repository", f"https://github.com/{source['repo']}")

    listing = tomllib.loads(read_file("listing.toml").decode())
    allowed = {
        "details",
        "icon",
        "screenshots",
        "author_handle",
        "min_repriseos",
        "models",
    }
    if listing.keys() - allowed:
        raise ValueError(f"unknown listing fields: {listing.keys() - allowed}")

    files = {}

    def asset(name, data):
        digest = hashlib.sha256(data).hexdigest()
        url = f"assets/{identifier}/{digest}/{name}"
        files[url] = data
        return {"url": url, "sha256": digest, "size": len(data)}

    def image(filename):
        data = read_file(relative(filename))
        if (
            not filename.lower().endswith(".png")
            or len(data) < 33
            or data[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"
            or data[-12:] != b"\x00\x00\x00\x00IEND\xaeB\x60\x82"
        ):
            raise ValueError(f"expected a PNG image: {filename}")
        width, height = struct.unpack_from(">II", data, 16)
        if not (0 < width <= 4096 and 0 < height <= 4096):
            raise ValueError(f"unsupported image dimensions: {filename}")
        return dict(asset(Path(filename).name, data), width=width, height=height)

    entry.update(
        repo=source["repo"],
        source_path=source.get("path", ""),
        tag_prefix=source.get("tag_prefix", "v"),
        details=required_text(listing["details"], "details"),
        release=release,
        package=asset(identifier + ".rvx", package),
    )
    for field in ("capabilities", "stability", "note"):
        if field in doc:
            entry[field] = doc[field]
    if "author_handle" in listing:
        if not re.fullmatch(r"[\w-]+", listing["author_handle"], re.ASCII):
            raise ValueError("invalid GitHub author handle")
        entry["author_handle"] = listing["author_handle"]
    if "min_repriseos" in listing:
        version_key(listing["min_repriseos"])
        entry["min_repriseos"] = listing["min_repriseos"]
    if "models" in listing:
        models = listing["models"]
        if not isinstance(models, list) or not all(
            isinstance(m, str) and m.strip() for m in models
        ):
            raise ValueError("models must be a list of iPod model names")
        entry["models"] = models
    icon = listing.get("icon") or next(
        (a["file"] for a in doc.get("asset", []) if a.get("kind") == "icon"), None
    )
    if icon:
        entry["icon"] = image(icon)
    entry["screenshots"] = [
        dict(image(shot["file"]), alt=required_text(shot["alt"], "screenshot alt"))
        for shot in listing.get("screenshots", [])
    ]
    return entry, files


def remote(identifier, source, old, *, rules=None):
    policies = (rules or {}).get(identifier, {}).get("releases", {})
    release = newest(source, policies)
    if not release:
        return None
    tag = release["tag_name"]
    version = tag[len(source.get("tag_prefix", "v")) :]
    if old and version_key(version) <= version_key(old["version"]):
        return None
    entry, files = download_release(identifier, source, release)
    require_release(identifier, entry)
    return entry, files


def download_release(identifier, source, release):
    tag = release["tag_name"]
    version = tag[len(source.get("tag_prefix", "v")) :]
    repo = source["repo"]
    escaped_tag = quote(tag, safe="")
    filename = identifier + ".rvx"
    assets = [
        a
        for a in release["assets"]
        if a["name"] == filename and a["state"] == "uploaded"
    ]
    if len(assets) != 1 or not 0 < assets[0]["size"] <= 16 * MIB:
        raise ValueError(f"{tag} needs a release asset named {filename} (max 16 MiB)")
    sha = api_json(repo, f"commits/{escaped_tag}")["sha"]
    if not re.fullmatch("[0-9a-f]{40}", sha):
        raise ValueError("invalid source revision")
    base = f"https://raw.githubusercontent.com/{repo}/{sha}/"
    if "path" in source:
        base += source["path"] + "/"
    package = read_url(
        f"https://github.com/{repo}/releases/download/{escaped_tag}/{filename}",
        16 * MIB,
    )
    info = {
        "tag": tag,
        "url": f"https://github.com/{repo}/releases/tag/{escaped_tag}",
        "commit": sha,
        "published_at": release["published_at"],
    }
    if len(package) != assets[0]["size"]:
        raise ValueError(f"{tag} has a different size from its release asset")
    digest = assets[0].get("digest")
    if digest and digest != "sha256:" + hashlib.sha256(package).hexdigest():
        raise ValueError(f"{tag} has a different checksum from its release asset")
    return snapshot(
        identifier,
        source,
        version,
        lambda name: read_url(base + name, 4 * MIB),
        package,
        info,
    )


def preview(identifier, source, old, *, packages):
    folder = ROOT / source.get("path", "")
    version = tomllib.loads((folder / "manifest.toml").read_text())["version"]
    return snapshot(
        identifier,
        source,
        version,
        lambda name: (folder / name).read_bytes(),
        (packages / (identifier + ".rvx")).read_bytes(),
        None,
    )


def published_entries(sources, index):
    old_entries = (
        json.loads(index.read_text())["extensions"] if index and index.exists() else []
    )
    old = {e["id"]: e for e in old_entries if e["id"] in sources}
    for identifier, entry in list(old.items()):
        source = sources[identifier]
        if (entry["repo"], entry["source_path"], entry["tag_prefix"]) != (
            source["repo"],
            source.get("path", ""),
            source.get("tag_prefix", "v"),
        ):
            del old[identifier]
    return old


def catalog_category(doc):
    """The catalog's category: "library" for a library, else the manifest's."""
    return "library" if manifest.is_library(doc) else manifest.category(doc)


def unavailable_libraries(entry, entries):
    return [
        d for d in entry["requires"] if entries.get(d, {}).get("category") != "library"
    ]


FETCH_ERRORS = (
    ValueError,
    TypeError,
    KeyError,
    IndexError,
    AttributeError,
    OverflowError,
    struct.error,
    URLError,
    OSError,
)


def generate(sources, out, fetch, rules=None, *, check_prereleases=False):
    index = out / "catalog-v1.json"
    old = published_entries(sources, index)
    for identifier, entry in list(old.items()):
        policies = (rules or {}).get(identifier, {}).get("releases", {})
        if not catalog_v2.legacy_allowed(policies.get(entry["version"], {})):
            del old[identifier]
    entries = dict(old)
    pending = {}
    errors = []
    held = set()
    for identifier, source in sources.items():
        try:
            # A release can be marked as a prerelease after it entered v1.
            previous = old.get(identifier, {}).get("release")
            if (
                check_prereleases
                and previous
                and any(
                    r["tag_name"] == previous["tag"] and r["prerelease"]
                    for r in all_releases(source["repo"])
                )
            ):
                del old[identifier]
                del entries[identifier]
            update = fetch(identifier, source, old.get(identifier))
            if update:
                if (
                    old.get(identifier, {}).get("category") == "library"
                    and update[0]["category"] != "library"
                ):
                    raise ValueError("a published library must stay a library")
                entry, pending[identifier] = update
                entries[identifier] = {k: v for k, v in entry.items() if k != "rvx"}
        except HeldBack as exc:
            held.add(identifier)
            print(exc, file=sys.stderr)
        except FETCH_ERRORS as exc:
            errors.append(f"{identifier}: {exc}")

    # Entries published before releases were checked gain min_repriseos.
    for identifier, entry in old.items():
        if entry["release"]:
            try:
                require_release(identifier, entry)
            except HeldBack:
                print(
                    f"{identifier} {entry['version']} stays listed without min_repriseos",
                    file=sys.stderr,
                )
            except (ValueError, URLError, OSError) as exc:
                errors.append(f"{identifier}: {exc}")

    # Dropping a library can strand entries checked before it, so repeat.
    changed = True
    while changed:
        changed = False
        for identifier, entry in list(entries.items()):
            missing = unavailable_libraries(entry, entries)
            if not missing:
                continue
            changed = True
            if held.issuperset(missing):
                held.add(identifier)
                print(f"{identifier} waits for libraries {missing}", file=sys.stderr)
            else:
                errors.append(f"{identifier}: unavailable libraries {missing}")
            pending.pop(identifier, None)
            previous = old.get(identifier)
            if previous and not unavailable_libraries(previous, entries):
                entries[identifier] = previous
            else:
                del entries[identifier]

    # The installer offers a deprecated extension's update as its replacement.
    for identifier, entry in entries.items():
        rule = (rules or {}).get(identifier, {})
        if "replacement" in rule and rule["replacement"] not in entries:
            rule = {}
        for key in ("deprecated", "replacement"):
            entry.pop(key, None)
            if key in rule:
                entry[key] = rule[key]

    for files in pending.values():
        catalog_v2.write_assets(out, files)
    out.mkdir(parents=True, exist_ok=True)
    catalog = {"schema_version": 1, "extensions": [entries[k] for k in sorted(entries)]}
    tmp = index.with_suffix(".tmp")
    tmp.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n")
    tmp.replace(index)
    return errors


def history_candidates(source):
    prefix = source.get("tag_prefix", "v")
    for release in all_releases(source["repo"]):
        tag = release["tag_name"]
        version = tag[len(prefix) :]
        if tag.startswith(prefix) and VERSION.fullmatch(version):
            yield version, release


def generate_v2(sources, out, rules, packages=None):
    out.mkdir(parents=True, exist_ok=True)
    index = out / catalog_v2.INDEX
    previous = json.loads(index.read_text()) if index.exists() else {}
    if index.exists() and previous.get("schema_version") != 2:
        raise ValueError("unsupported catalog history")
    history = {}
    legacy = {}
    if packages is None:
        history = published_entries(sources, index)
        legacy = published_entries(sources, out / "catalog-v1.json")
    entries = {}
    errors = []
    for identifier, source in sources.items():
        listing = dict(history.get(identifier, {}))
        records = {r["version"]: r for r in listing.pop("releases", [])}
        prior = legacy.get(identifier)
        candidates = [(None, {})]
        if packages is None:
            try:
                candidates = list(history_candidates(source))
            except FETCH_ERRORS as exc:
                errors.append(f"{identifier}: {exc}")
                candidates = []

        for version, release in candidates:
            saved = records.get(version)
            if saved and (release["prerelease"] or not saved["prerelease"]):
                saved["prerelease"] = release["prerelease"]
                saved["changelog"] = release.get("body") or ""
                continue
            try:
                if packages is None:
                    entry, files = download_release(identifier, source, release)
                else:
                    entry, files = preview(identifier, source, None, packages=packages)
                new_listing, record = catalog_v2.split(entry, release)
                # A promoted prerelease or a v1 migration must keep its original bytes.
                for original in (saved, prior):
                    if (
                        original
                        and original["version"] == version
                        and original["package"]["sha256"] != entry["package"]["sha256"]
                    ):
                        raise ValueError(
                            "published package changed without a version bump"
                        )
                if records and any(
                    (r["category"] == "library") != (record["category"] == "library")
                    for r in records.values()
                ):
                    raise ValueError("a library and an extension cannot share an ID")
                if not records or version_key(record["version"]) >= max(
                    map(version_key, records)
                ):
                    listing = new_listing
                records[record["version"]] = record
                catalog_v2.write_assets(out, files)
            except FETCH_ERRORS as exc:
                detail = f"{identifier} {version or 'preview'}: {exc}"
                # A malformed tag predating the approved listing must not fail every refresh.
                if (
                    prior
                    and isinstance(exc, ValueError)
                    and version_key(version) < version_key(prior["version"])
                ):
                    print(f"Skipping historical release {detail}", file=sys.stderr)
                else:
                    errors.append(detail)
        if records:
            entries[identifier] = catalog_v2.assemble(
                listing, records, rules.get(identifier, {})
            )

    # Never bootstrap a signed index missing a package that v1 already offers.
    for identifier, old in legacy.items():
        records = entries.get(identifier, {}).get("releases", [])
        if not any(
            r["version"] == old["version"]
            and r["package"]["sha256"] == old["package"]["sha256"]
            for r in records
        ):
            raise ValueError(
                f"{identifier} {old['version']}: cannot verify the v1 package in v2"
            )

    catalog_v2.check_libraries(entries, rvx.fnv1a)
    catalog_v2.verify_assets(out, entries)
    catalog_v2.publish(out, previous, entries)
    return errors


def submission_body(body, repo):
    body = re.sub(r"<!--.*?-->", "", body, flags=re.DOTALL)
    fields = {}
    for line in body.splitlines():
        label, separator, value = line.strip().removeprefix("- ").partition(":")
        if separator:
            fields[label.strip().lower()] = value.strip()
    if not fields.get("extension and what it does"):
        raise ValueError("fill in the extension description in the PR template")
    url = re.escape("https://github.com/" + repo)
    if not re.search(
        url + r"/?(?=[)\s,]|$)", fields.get("source repository", ""), re.IGNORECASE
    ):
        raise ValueError(f"link the source repository {repo} in the PR template")
    if not re.search(
        url + r"/releases/tag/[^ )]+",
        fields.get("stable release with the .rvx", ""),
        re.IGNORECASE,
    ):
        raise ValueError(f"link a tagged release from {repo} in the PR template")


def local_manifest(identifier, source):
    folder = ROOT / source.get("path", "")
    doc = tomllib.loads((folder / "manifest.toml").read_text())
    if doc["id"] != identifier or not (folder / "listing.toml").is_file():
        raise ValueError(f"{identifier}: expected matching local manifest and listing")
    return {"category": catalog_category(doc), "requires": required_libraries(doc)}


def raw_values(entry):
    """Apple values the tagged source of a submission writes as numbers.

    Read with the SDK's names.py, which lists values the header names and
    unnamed addresses inside the firmware; an SDK without it lists nothing.
    Only source files under the registered path are unpacked, up to
    RAW_VALUE_SOURCE_BYTES, and the submission's own names.allow applies.
    """
    try:
        import names
    except ImportError:
        return []
    archive = read_url(
        f"https://codeload.github.com/{entry['repo']}/tar.gz/{entry['release']['commit']}",
        64 * MIB,
    )
    header = Path(names.__file__).with_name("osos-2.0.5.h")
    with tempfile.TemporaryDirectory() as temporary:
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            members = tar.getmembers()
            if not members:
                return []
            top = members[0].name.split("/", 1)[0]
            prefix = f"{top}/{entry['source_path']}/".replace("//", "/")
            wanted = [
                m
                for m in members
                if m.isfile()
                and m.name.startswith(prefix)
                and (
                    Path(m.name).suffix in names.SUFFIXES
                    or Path(m.name).name in ("Makefile", "names.allow")
                )
            ]
            if sum(m.size for m in wanted) > RAW_VALUE_SOURCE_BYTES:
                raise ValueError("source too large to read")
            tar.extractall(temporary, members=wanted, filter="data")
        source = Path(temporary) / prefix
        if not source.is_dir():
            return []
        allow = source / "names.allow"
        return [
            finding.removeprefix(f"{temporary}/{top}/")
            for finding in names.check(
                [source], header, allow if allow.is_file() else None
            )
        ]


def workflow_text(text, title=False):
    """`text` escaped for a GitHub workflow command."""
    text = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    return text.replace(":", "%3A").replace(",", "%2C") if title else text


def report_raw_values(identifier, entry):
    title = workflow_text(f"{identifier} firmware value", title=True)
    try:
        findings = raw_values(entry)
    except (OSError, ValueError, tarfile.TarError) as exc:
        print(f"::notice title={title}::{workflow_text(f'source unread: {exc}')}")
        return
    for finding in findings[:RAW_VALUE_NOTICES]:
        print(f"::notice title={title}::{workflow_text(finding)}")
    if findings:
        print(
            f"{identifier}: firmware values written as numbers: {len(findings)}."
            " A missing name can be added to https://github.com/RepriseOS/reversing."
        )


def review(sources, previous, body=None, index=None):
    entries = published_entries(sources, index)
    proposed = {}
    local = {}
    for identifier, source in sources.items():
        if previous.get(identifier) == source:
            continue
        if source["repo"] == FIRST_PARTY:
            local[identifier] = local_manifest(identifier, source)
            proposed[identifier] = local[identifier]
            continue
        if identifier not in previous and body is not None:
            submission_body(body, source["repo"])
        try:
            release = remote(identifier, source, None)
        except HeldBack as exc:
            print(exc)
            release = exc.entry, {}
        if not release:
            raise ValueError(
                f"{identifier}: publish a stable release before submitting"
            )
        entry, _ = release
        if entry.get("release"):
            report_raw_values(identifier, entry)
        if (
            entries.get(identifier, {}).get("category") == "library"
            and entry["category"] != "library"
        ):
            raise ValueError(f"{identifier}: a published library must stay a library")
        proposed[identifier] = entries[identifier] = entry

    for identifier, entry in proposed.items():
        for dep in entry["requires"]:
            if dep not in sources:
                continue
            if identifier in local and sources[dep]["repo"] == FIRST_PARTY:
                if dep not in local:
                    local[dep] = local_manifest(dep, sources[dep])
            elif dep not in entries:
                try:
                    release = remote(dep, sources[dep], None)
                except HeldBack as exc:
                    print(exc)
                    release = exc.entry, {}
                if release:
                    entries[dep] = release[0]
        available = entries | local if identifier in local else entries
        missing = unavailable_libraries(entry, available)
        if missing:
            raise ValueError(f"{identifier}: unavailable libraries {missing}")
        if identifier not in local:
            print(
                f"Verified {identifier} {entry['version']} ({entry['package']['sha256']})"
            )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["preview", "sync", "review"])
    parser.add_argument("--out", type=Path)
    parser.add_argument("--v1-only", action="store_true")
    parser.add_argument("--packages", type=Path, default=ROOT / "build/Extensions")
    parser.add_argument("--base-registry", type=Path)
    parser.add_argument("--pr-event", type=Path)
    parser.add_argument("--published-index", type=Path)
    args = parser.parse_args()
    sources = registry(ROOT / "catalog/sources.toml")
    rules = catalog_v2.policy(ROOT / "catalog/policy.toml", sources)
    if args.mode == "review":
        previous = registry(args.base_registry) if args.base_registry else {}
        body = None
        if args.pr_event:
            body = (
                json.loads(args.pr_event.read_text())["pull_request"].get("body") or ""
            )
        review(sources, previous, body, args.published_index)
        return 0
    fetch = partial(remote, rules=rules)
    if args.mode == "preview":
        # A deprecated first-party source keeps only its published tag.
        sources = {
            k: v
            for k, v in sources.items()
            if v["repo"] == FIRST_PARTY and (ROOT / v.get("path", "")).is_dir()
        }

        fetch = partial(preview, packages=args.packages)

    default_out = "catalog" if args.mode == "preview" else "published"
    out = args.out or ROOT / "build" / default_out
    errors = generate(sources, out, fetch, rules, check_prereleases=args.mode == "sync")
    if not args.v1_only:
        packages = args.packages if args.mode == "preview" else None
        errors.extend(generate_v2(sources, out, rules, packages))
    for error in errors:
        print(error, file=sys.stderr)
    return 2 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
