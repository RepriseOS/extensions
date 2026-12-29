# Catalog submissions

Keep your extension in your own public GitHub repository. Open one PR adding its ID to [sources.toml](sources.toml). For example:

```toml
[my-extension]
repo = "your-name/my-extension"
```

The SDK names Apple's functions, data addresses, offsets and resource ids, as [Firmware symbols](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/firmware-symbols.md) describes. Use the names where they exist. A missing name can be added to [RepriseOS/reversing](https://github.com/RepriseOS/reversing). Raw addresses and raw sites also work. `python3 /path/to/rvx-sdk/names.py --header /path/to/rvx-sdk/osos-2.0.5.h /path/to/extension` lists the values your source writes as numbers. The submission check shows the first 30 as notices. From this repository, `SDK=/path/to/rvx-sdk python3 tests/test_firmware_bindings.py /path/to/extension` checks the manifest sites against the SDK.

In the PR, briefly describe the extension and link the source and release. The submission check validates the registry format, the tagged manifests, the package, its dependencies and its images.

Publish a stable GitHub Release tagged `v1.0.0` with a `my-extension.rvx` asset. The tagged source must contain the matching SDK `manifest.toml` and a `listing.toml` alongside it. The SDK packs the Notice and Licence pages of `credits.toml` beside the manifest. Settings > RepriseOS Info shows them. The submission check warns about a package without a Notice page. For monorepos, set `path` and `tag_prefix` as in the first-party entries. Publish a higher version for subsequent updates, including artwork or copy changes.

```toml
details = "Explain what the extension does and where to find it on the iPod."

[[screenshots]]
file = "screenshots/settings.png"
alt = "Describe the screen and the setting shown."
```

Screenshots are optional. Use PNGs relative to the listing. The catalog uses the manifest's pane icon unless the listing sets `icon`. Optional listing fields include `author_handle` (GitHub username), `min_repriseos` (x.y.z) and `models` (iPod model names). Omit unknown compatibility values. Catalog v1 sets `min_repriseos` to the first RepriseOS release that supports the manifest's `api`; a listing value only raises it.

## Publishing

First-party releases request a refresh immediately. The scheduled job checks all approved repositories about every five hours. A refresh verifies the RVX against the tagged manifest, retains the last valid release on errors and copies verified assets to the `catalog` branch. Removing a registry entry removes its listing.

- `catalog-v1.json` keeps the stable, released-OS compatibility gate for older clients.
- `catalog-v2.json` groups verified releases under each ID, newest first. It includes unreleased APIs and records the author's explicit OS minimum. Check the target API, SDK layout, firmware ID, dependencies and [release policy](policy.toml) before installing an available release. GitHub prereleases with matching numeric tags default to beta. Manifest stability is independent.
- `rvx.imports` maps library ID hashes to function hashes. Exports use the same RVX FNV-1a encoding. Module `image_bytes` sums text, data and BSS, excluding runtime allocations.

For publication, configure a dedicated Ed25519 PEM key pair in Actions. Set secret `CATALOG_SIGNING_KEY` first and variable `CATALOG_PUBLIC_KEY` second. Until configured, CI publishes only v1. The raw `catalog-v2.json.sig` signs the exact JSON bytes. Verify with a trusted public key before use. The revision changes only when the catalog content changes.

For local history checks use OpenSSL 3 and set `SDK_V4` and `SDK_API1` to the `rvx-sdk` directories from `v0.5.1` and `sdk/v1.82.0` respectively.

For the extensions in this repo, a tag such as `balance/v0.1.0` builds and publishes the matching package. For a beta, run **Build extensions** on main with an unused `beta_tag` matching the manifest, for example `homebrew/v0.4.1`. The workflow creates the tag and marks the release as a prerelease. Promote the same release on GitHub to make it eligible for Stable. Keep its asset unchanged.

To preview the listings locally with the SDK and ARM compiler available:

```sh
make -j8 PYTHON=python3.11 CROSS_COMPILE="$PWD/../repriseos/toolchains/rockbox-arm/bin/arm-elf-eabi-"
python3.11 tools/catalog.py preview
```

Both previews in `build/catalog/` use local builds and have no signature or release link.
