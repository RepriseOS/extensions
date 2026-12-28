#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copies the engine from PodBox (github.com/anthonyfletcher/podbox).
#
#   ./update.sh [PODBOX]           copy the files of the newest commit and write
#                                  that commit to podbox.lock
#   ./update.sh --check [PODBOX]   compare them with the locked commit
#
# PODBOX is a checkout of PodBox; without it the script fetches one.
# Exit status 3: PodBox no longer has a file of engine/.
# engine/ holds exact copies. Changes for RepriseOS go into the files beside it.
set -eu
check=
if [ "${1-}" = --check ]; then
    check=yes
    shift
fi
podbox=${1:+$(cd "$1" && pwd)}
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
new=$work/new
if [ -z "$podbox" ]; then
    podbox=$work/podbox
    # History without file contents, then the contents of these folders at once.
    git clone --quiet --filter=blob:none --no-checkout \
        https://github.com/anthonyfletcher/podbox.git "$podbox"
    git -C "$podbox" sparse-checkout set apps-ipod/games apps-ipod/audio lib/fixedpoint arcade/sdk/fonts
    git -C "$podbox" checkout --quiet --detach "$(if [ "$check" ]; then cat podbox.lock; else echo HEAD; fi)"
fi
if [ "$check" ]; then
    commit=$(cat podbox.lock)
else
    commit=$(git -C "$podbox" rev-parse HEAD)
fi

# Where a file of engine/ is in PodBox.
upstream() {
    case $1 in
    fixedpoint/*) echo "lib/$1" ;;
    fonts/*) echo "arcade/sdk/$1" ;;
    *) echo "apps-ipod/$1" ;;
    esac
}

failed=0
for path in $(cd engine && find . -type f ! -name README.md ! -name '.*' | sed 's#^\./##' | sort); do
    source=$(upstream "$path")
    entry=$(git -C "$podbox" ls-tree "$commit" "$source")
    if [ -z "$entry" ]; then
        echo "$path: gone from PodBox" >&2
        failed=3
        continue
    fi
    git -C "$podbox" show "$commit:$source" > "$new"
    if [ "$check" ]; then
        cmp "$new" "engine/$path" || failed=1
    else
        cat "$new" > "engine/$path"
    fi
done
# A new file the engine may need: PodBox keeps the engine's own sources under
# these names.
git -C "$podbox" ls-tree --name-only "$commit" apps-ipod/games/arcade/ |
    sed 's#^apps-ipod/games/arcade/##' | grep -v '^fit_' | grep -E '^(core_|sys_)|_arm\.S$|\.def$' |
    while read -r name; do
        [ -e "engine/games/arcade/$name" ] || echo "$name: new in PodBox, not in engine/" >&2
    done
[ "$failed" = 0 ] || exit "$failed"
[ "$check" ] || echo "$commit" > podbox.lock
