#!/usr/bin/env bash
# ALBW.exe's Windows resources, compiled to an object that windows/build_windows.sh links into the exe:
#   - windows/albw.manifest (UTF-8 code page, long paths, supported Windows versions)
#
#   windows/resources.sh OUT.o [VERSION_FILE]      (VERSION_FILE: default VERSION at the repository root)
#
# Needs i686-w64-mingw32-windres (MinGW-w64 binutils). Checked by tools/tests/win_resources_test.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: windows/resources.sh OUT.o [VERSION_FILE]}
WINDRES=${WINDRES:-i686-w64-mingw32-windres}
command -v "$WINDRES" >/dev/null || { echo "Missing tool: $WINDRES (MinGW-w64 i686 binutils)"; exit 1; }

mkdir -p "$(dirname "$OUT")"
RC=$OUT.rc
# 1 = CREATEPROCESS_MANIFEST_RESOURCE_ID, 24 = RT_MANIFEST (numbers: no Windows headers needed)
cat > "$RC" <<'EOF'
1 24 "albw.manifest"
EOF
"$WINDRES" --include-dir "$ROOT/windows" -O coff -i "$RC" -o "$OUT"
