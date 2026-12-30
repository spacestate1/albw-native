#!/usr/bin/env bash
# The licence texts every package ships (packaging/copy_licenses.sh): what the overview (packaging/licenses/README.txt) names is
# there, what is there is named, and albw-decomp-ai's MIT notice, which has to go with every copy of its functions, is complete.
# The AppImage is packed in a container that gets a list of files of its own (tools/make_release_appimage.sh): the same again
# from a folder that holds only those.
set -euo pipefail
cd "$(dirname "$0")/../.."
TMP=$(mktemp -d "${TMPDIR:-/tmp}/licenses_test.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
bad() { echo "licenses_test: $*" >&2; exit 1; }

check() {   # folder, what it is
    local f n=0
    for f in $(grep -oE '[A-Za-z0-9_.-]+\.txt' "$1/README.txt" | sort -u); do
        [[ -s $1/$f ]] || bad "$2: README.txt names $f, which is not there"
        n=$((n + 1))
    done
    ((n >= 10)) || bad "$2: README.txt names only $n texts"
    for f in "$1"/*.txt; do
        f=${f##*/}
        [[ $f == README.txt ]] || grep -qF "$f" "$1/README.txt" || bad "$2: $f is not named in README.txt"
    done
    cmp -s decomp/LICENSE "$1/albw-decomp-ai-MIT.txt" || bad "$2: no copy of decomp/LICENSE (albw-decomp-ai-MIT.txt)"
}

for f in 'Copyright (c) 2026 albw-decomp-ai contributors' 'Permission is hereby granted, free of charge' \
         'The above copyright notice and this permission notice shall be included in all' 'THE SOFTWARE IS PROVIDED "AS IS"'; do
    grep -qF "$f" decomp/LICENSE 2>/dev/null || bad "decomp/LICENSE lacks: $f"
done
bash packaging/copy_licenses.sh "$TMP/out"
check "$TMP/out" copy_licenses.sh

# the container's copies: the script's own lines from the licence comment to the last of them, /src and /work replaced
sed -n '/^# the licence texts (packaging\/copy_licenses.sh)/,/^cp \/src\/VERSION/p' tools/make_release_appimage.sh \
    | grep -E '^(cp|mkdir) ' | grep -v VERSION > "$TMP/list"
[[ $(wc -l < "$TMP/list") -ge 4 ]] || bad "the licence lines of tools/make_release_appimage.sh were not found"
mkdir "$TMP/work"
cp -r packaging "$TMP/work/"
sed -e "s#/src/#$PWD/#g" -e "s#/work/#$TMP/work/#g" "$TMP/list" > "$TMP/copy.sh"
bash -e "$TMP/copy.sh" || bad "the licence lines of tools/make_release_appimage.sh failed"
bash "$TMP/work/packaging/copy_licenses.sh" "$TMP/appimage" || bad "copy_licenses.sh fails with what the AppImage container is given"
check "$TMP/appimage" "the AppImage container"
