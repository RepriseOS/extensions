#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

tests=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$tests/../../.." && pwd)
workspace=$(dirname "$repo")
fixtures="$workspace/output/folder-sync/fixtures"
python=${PYTHON:-python3.11}
firmware=${FOLDER_SYNC_FIRMWARE:-"$workspace/repriseos/build/reprise.bin"}
export SDK=${SDK:-"$(dirname "$(dirname "$firmware")")/rvx-sdk"}
mode=${1:-host}

case "$mode" in
    quick) exec "$python" -Bu "$tests/run.py" "$SDK" ;;
    host|all)
        FOLDER_SYNC_LIMITS=1 FOLDER_SYNC_STRESS=30000 "$python" -Bu "$tests/run.py" "$SDK"
        if [[ "$mode" == host ]]; then exit 0; fi ;;
    vm|timing|playback) ;;
    *) echo "Usage: $0 [quick|host|vm|playback|timing|all]" >&2; exit 2 ;;
esac

base=${FOLDER_SYNC_IMAGE:-"$fixtures/empty.img"}
previous=${FOLDER_SYNC_BASELINE:-}
if [[ ! -f "$base" ]]; then
    echo "Set FOLDER_SYNC_IMAGE to a clean RepriseVM FAT32 test image." >&2
    exit 1
fi
build=$(mktemp -d /tmp/folder-sync-build.XXXXXXXX)
trap 'rm -rf "$build"' EXIT
cross=${CROSS_COMPILE:-"$workspace/repriseos/toolchains/rockbox-arm/bin/arm-elf-eabi-"}
make -C "$repo" -j8 folder-sync SDK="$SDK" OUT="$build" CROSS_COMPILE="$cross" PYTHON="$python -B"
vm=("$python" -Bu "$tests/emulator.py" --base "$base" --rvx "$build/Extensions/folder-sync.rvx")
if [[ -n "$previous" ]]; then vm+=(--baseline "$previous"); fi
case "$mode" in
    playback) "${vm[@]}" --playback ;;
    vm|all) "${vm[@]}" ;;
esac
if [[ "$mode" == all || "$mode" == timing ]]; then
    "${vm[@]}" --benchmark 15000
fi
