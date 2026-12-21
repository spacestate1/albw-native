#!/usr/bin/env bash
# AppRun's portable mode (packaging/appimage/AppRun, the ALBW_DATA_PATHS block): with ALBW_DATA_DIR, or a folder
# named albw-data next to the AppImage file (runtime/entry.c albw_portable_dirs, albw-update.sh upd_cfg_dir), the
# remembered ROM path (CFG) and the log folder (LOGDIR: last-run.log, report.txt, bug reports) are inside it, so
# portable mode writes nothing outside the folder. Each case runs in a child with its own environment (env -i).
set -euo pipefail
cd "$(dirname "$0")/../.."
APPRUN=packaging/appimage/AppRun
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
sed -n '/^# ALBW_DATA_PATHS_BEGIN/,/^# ALBW_DATA_PATHS_END/p' "$APPRUN" > "$T/block.sh"
grep -q 'CFG=' "$T/block.sh" && grep -q 'LOGDIR=' "$T/block.sh" \
    || { echo "apprun_portable_test: AppRun's ALBW_DATA_PATHS block (CFG, LOGDIR) not found" >&2; exit 1; }
# the rest of AppRun uses the block's CFG and LOGDIR and names no other place for them
rest=$(sed '/^# ALBW_DATA_PATHS_BEGIN/,/^# ALBW_DATA_PATHS_END/d' "$APPRUN")
if grep -qE '(^|[^_A-Z])(CFG|LOGDIR)=' <<<"$rest"; then
    echo "apprun_portable_test: AppRun sets CFG or LOGDIR outside the ALBW_DATA_PATHS block" >&2; exit 1
fi
grep -qF '> "$CFG/rom_path"' <<<"$rest" && grep -qF 'mkdir -p "$LOGDIR"' <<<"$rest" \
    || { echo "apprun_portable_test: AppRun no longer writes rom_path to \$CFG / the log to \$LOGDIR" >&2; exit 1; }

fails=0
home="$T/home" game="$T/Zo\xc3\xab"
game=$(printf '%b' "$game")
mkdir -p "$home" "$game"
paths() { env -i PATH="$PATH" HOME="$home" "$@" bash -c 'source "$0"; printf "%s|%s" "$CFG" "$LOGDIR"' "$T/block.sh"; }
expect() {   # $1 = what, $2 = want, then the environment
    local what=$1 want=$2 got
    shift 2
    got=$(paths "$@")
    [[ $got == "$want" ]] || { echo "apprun_portable_test: $what: got '$got', expected '$want'" >&2; fails=$((fails + 1)); }
}
# installed: the user's folders
expect "no albw-data" "$home/.config/albw-port|$home/.local/state/albw-port" APPIMAGE="$game/ALBW.AppImage"
expect "XDG folders" "$T/c/albw-port|$T/s/albw-port" APPIMAGE="$game/ALBW.AppImage" XDG_CONFIG_HOME="$T/c" XDG_STATE_HOME="$T/s"
# ALBW_DATA_DIR wins
expect "ALBW_DATA_DIR" "$T/d/config/albw-port|$T/d/state/albw-port" APPIMAGE="$game/ALBW.AppImage" ALBW_DATA_DIR="$T/d" XDG_CONFIG_HOME="$T/c"
# an albw-data folder next to the AppImage file
mkdir "$game/albw-data"
expect "albw-data folder" "$game/albw-data/config/albw-port|$game/albw-data/state/albw-port" APPIMAGE="$game/ALBW.AppImage"
expect "albw-data folder, XDG folders set" "$game/albw-data/config/albw-port|$game/albw-data/state/albw-port" \
    APPIMAGE="$game/ALBW.AppImage" XDG_CONFIG_HOME="$T/c" XDG_STATE_HOME="$T/s"
expect "ALBW_DATA_DIR over the albw-data folder" "$T/d/config/albw-port|$T/d/state/albw-port" APPIMAGE="$game/ALBW.AppImage" ALBW_DATA_DIR="$T/d"
# no APPIMAGE (AppRun run by hand): no albw-data lookup
expect "no APPIMAGE" "$home/.config/albw-port|$home/.local/state/albw-port"
[[ $fails == 0 ]] || exit 1
echo "  AppRun portable mode: 7 cases ok"
