#!/usr/bin/env bash
# windows/loader.c code only Windows can check, run on a real Windows from WSL (tools/tests/win_probe.c):
#   - open_linux (ALBW_OPEN_BLOCK): open(O_CREAT | O_EXCL) never follows a link at the name (GitHub #122);
#   - lx_nftw (ALBW_NFTW_BLOCK): a top folder that is a junction is reported as a link and not walked, so the
#     format's walk deletes nothing in its target (Codex review F2);
#   - folders named outside ASCII: HOME, USERPROFILE, APPDATA and LOCALAPPDATA point at <temp>/Zoë/データ for the
#     probe only (WSLENV, set on its command line: nothing of the Windows user's changes), and rom_path / albw.log
#     (win_data_paths, ALBW_DATAPATHS_BLOCK) land under it, installed and portable, names byte for byte.
# Always checked here: the block opens O_EXCL files with CREATE_NEW and FILE_FLAG_OPEN_REPARSE_POINT. The Windows leg
# needs MinGW-w64 (i686 gcc, windres) and WSL interop; it is skipped without them (CI). The probe runs with ALBW.exe's
# manifest in a new folder under the Windows user's %TEMP%, removed afterwards; it is not ALBW.exe and changes no
# setting or folder of the Windows user.
set -euo pipefail
cd "$(dirname "$0")/../.."
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
sed -n '/ALBW_OPEN_BLOCK_BEGIN/,/ALBW_OPEN_BLOCK_END/p' windows/loader.c > "$TMP/open_block.inc"
sed -n '/ALBW_DATAPATHS_BLOCK_BEGIN/,/ALBW_DATAPATHS_BLOCK_END/p' windows/loader.c > "$TMP/datapaths_block.inc"
sed -n -e '/ALBW_DIRLIST_BLOCK_BEGIN/,/ALBW_DIRLIST_BLOCK_END/p' -e '/ALBW_NFTW_BLOCK_BEGIN/,/ALBW_NFTW_BLOCK_END/p' windows/loader.c > "$TMP/nftw_block.inc"
grep -q 'static int lx_nftw(const char \*dir' "$TMP/nftw_block.inc" && grep -q 'static int dir_is_link(' "$TMP/nftw_block.inc" \
    || { echo "win_probe_test: windows/loader.c ALBW_DIRLIST / ALBW_NFTW blocks with dir_is_link() and lx_nftw() not found" >&2; exit 1; }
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
# the user folder of this run, outside ASCII; made from here, so its name is the UTF-8 one
ZD="$W/Zo"$'\xc3\xab'"/"$'\xe3\x83\x87\xe3\x83\xbc\xe3\x82\xbf'
mkdir -p "$ZD/AppData/Roaming" "$ZD/AppData/Local"
rc=0
(cd "$W" && WSLENV="HOME/p:USERPROFILE/p:APPDATA/p:LOCALAPPDATA/p${WSLENV:+:$WSLENV}" HOME="$ZD" USERPROFILE="$ZD" \
    APPDATA="$ZD/AppData/Roaming" LOCALAPPDATA="$ZD/AppData/Local" ./win_probe.exe "$(wslpath -w "$W")\\work") || rc=$?
if [[ $rc == 77 ]]; then echo "[SKIP] win_probe_test (Windows leg): see above"; exit 0; fi
[[ $rc == 0 ]] || { echo "win_probe_test: the Windows probe failed (exit $rc)" >&2; exit 1; }
# what the probe wrote, seen from here: the same names, the same bytes
rom_line="C:/"$'\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0'"/Zo"$'\xc3\xab'".3ds"
game="$ZD/"$'\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0'" Zo"$'\xc3\xab'
for f in "$ZD/.config/albw-port/rom_path" "$game/albw-data/config/albw-port/rom_path"; do
    [[ -f $f && $(head -n1 "$f" | tr -d '\r') == "$rom_line" ]] \
        || { echo "win_probe_test: $f missing or not as the probe wrote it" >&2; exit 1; }
done
[[ -f "$game/albw-data/state/albw-port/albw.log" ]] || { echo "win_probe_test: portable albw.log not in albw-data" >&2; exit 1; }
echo "  win_probe_test: Windows probe ok"
