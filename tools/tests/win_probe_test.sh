#!/usr/bin/env bash
# windows/loader.c code only Windows can check, run on a real Windows from WSL (tools/tests/win_probe.c):
#   - open_linux (ALBW_OPEN_BLOCK): open(O_CREAT | O_EXCL) never follows a link at the name (GitHub #122).
# Always checked here: the block opens O_EXCL files with CREATE_NEW and FILE_FLAG_OPEN_REPARSE_POINT. The Windows leg
# needs MinGW-w64 (i686 gcc, windres) and WSL interop; it is skipped without them (CI). The probe runs with ALBW.exe's
# manifest in a new folder under the Windows user's %TEMP%, removed afterwards; it is not ALBW.exe and changes no
# setting or folder of the Windows user.
set -euo pipefail
cd "$(dirname "$0")/../.."
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
sed -n '/ALBW_OPEN_BLOCK_BEGIN/,/ALBW_OPEN_BLOCK_END/p' windows/loader.c > "$TMP/open_block.inc"
grep -q 'static int open_linux(const char \*path, int flags)' "$TMP/open_block.inc" \
    || { echo "win_probe_test: windows/loader.c ALBW_OPEN block with open_linux() not found" >&2; exit 1; }
grep -q 'lx_open(const char \*path, int flags, ...)' windows/loader.c && grep -q 'return open_linux(path, flags);' windows/loader.c \
    || { echo "win_probe_test: windows/loader.c lx_open must go through open_linux" >&2; exit 1; }
for w in CREATE_NEW FILE_FLAG_OPEN_REPARSE_POINT; do
    grep -q "$w" "$TMP/open_block.inc" \
        || { echo "win_probe_test: open_linux must open O_EXCL files with CREATE_NEW | FILE_FLAG_OPEN_REPARSE_POINT (no $w; GitHub #122)" >&2; exit 1; }
done

CC=i686-w64-mingw32-gcc
if ! command -v "$CC" >/dev/null || ! command -v i686-w64-mingw32-windres >/dev/null; then
    echo "[SKIP] win_probe_test (Windows leg): no MinGW-w64 i686 gcc / windres"; exit 0
fi
if [[ ! -e /proc/sys/fs/binfmt_misc/WSLInterop ]] || ! command -v cmd.exe >/dev/null || ! command -v wslpath >/dev/null; then
    echo "[SKIP] win_probe_test (Windows leg): no Windows to run on (WSL interop)"; exit 0
fi
WTEMP=$(cd / && cmd.exe /d /c "echo %TEMP%" 2>/dev/null | tr -d '\r') || WTEMP=""
if [[ -z $WTEMP || $WTEMP == *%* ]] || ! LTEMP=$(wslpath -u "$WTEMP" 2>/dev/null) || [[ ! -d $LTEMP ]]; then
    echo "[SKIP] win_probe_test (Windows leg): the Windows temporary folder cannot be reached"; exit 0
fi
W="$LTEMP/albw-probe-$$-$RANDOM"
mkdir "$W"
trap 'rm -rf "$TMP" "$W"' EXIT
printf '1.0.0\n' > "$TMP/VERSION"
bash windows/resources.sh "$TMP/res.o" "$TMP/VERSION" >/dev/null
"$CC" -O1 -Wall -Wextra -Werror -Wno-unused-function -I"$TMP" tools/tests/win_probe.c "$TMP/res.o" -o "$W/win_probe.exe"
rc=0
(cd "$W" && ./win_probe.exe "$(wslpath -w "$W")\\work") || rc=$?
if [[ $rc == 77 ]]; then echo "[SKIP] win_probe_test (Windows leg): see above"; exit 0; fi
[[ $rc == 0 ]] || { echo "win_probe_test: the Windows probe failed (exit $rc)" >&2; exit 1; }
echo "  win_probe_test: Windows probe ok"
