#!/usr/bin/env bash
# ALBW.exe's Windows resources, compiled to an object that windows/build_windows.sh links into the exe:
#   - windows/albw.manifest (UTF-8 code page, long paths, supported Windows versions)
#   - a VERSIONINFO (Properties > Details, Task Manager's description) from the VERSION file
#
#   windows/resources.sh OUT.o [VERSION_FILE]      (VERSION_FILE: default VERSION at the repository root)
#
# Needs i686-w64-mingw32-windres (MinGW-w64 binutils). Checked by tools/tests/win_resources_test.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: windows/resources.sh OUT.o [VERSION_FILE]}
WINDRES=${WINDRES:-i686-w64-mingw32-windres}
command -v "$WINDRES" >/dev/null || { echo "Missing tool: $WINDRES (MinGW-w64 i686 binutils)"; exit 1; }

VERSION_FILE=${2:-$ROOT/VERSION}
[[ -f $VERSION_FILE ]] || { echo "resources.sh: no VERSION file ($VERSION_FILE)"; exit 1; }
VER=$(head -n1 "$VERSION_FILE" | tr -d '\r[:space:]')
[[ $VER =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)([-+.][0-9A-Za-z.+-]*)?$ ]] \
    || { echo "resources.sh: VERSION '$VER' is not MAJOR.MINOR.PATCH"; exit 1; }
NUM="${BASH_REMATCH[1]},${BASH_REMATCH[2]},${BASH_REMATCH[3]},0"

mkdir -p "$(dirname "$OUT")"
RC=$OUT.rc
# 1 = CREATEPROCESS_MANIFEST_RESOURCE_ID, 24 = RT_MANIFEST; VERSIONINFO: 0x3F = VS_FFI_FILEFLAGSMASK,
# 0x40004 = VOS_NT_WINDOWS32, 1 = VFT_APP (numbers: no Windows headers needed); 0x0409 / 1200 = US English, UTF-16.
# No string may contain "install", "setup", "update" or "patch": without an execution level in the manifest,
# Windows' installer detection would then ask for administrator rights (tools/tests/win_resources_test.sh).
cat > "$RC" <<RC
1 24 "albw.manifest"

1 VERSIONINFO
FILEVERSION $NUM
PRODUCTVERSION $NUM
FILEFLAGSMASK 0x3F
FILEFLAGS 0
FILEOS 0x40004
FILETYPE 1
FILESUBTYPE 0
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "albw-native contributors"
            VALUE "FileDescription", "A Link Between Worlds (native port)"
            VALUE "FileVersion", "$VER"
            VALUE "InternalName", "ALBW"
            VALUE "LegalCopyright", "Copyright (C) 2026 albw-native contributors. GNU GPL version 2 or later (GPL-2.0-or-later). The game is not included."
            VALUE "OriginalFilename", "ALBW.exe"
            VALUE "ProductName", "ALBW native port"
            VALUE "ProductVersion", "$VER"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
RC
"$WINDRES" --include-dir "$ROOT/windows" -O coff -i "$RC" -o "$OUT"
