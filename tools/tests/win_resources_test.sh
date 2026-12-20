#!/usr/bin/env bash
# ALBW.exe's resources (windows/resources.sh, linked by windows/build_windows.sh): the application manifest
# says UTF-8 for the ANSI code page (every narrow Win32 / C-library call then takes and returns UTF-8 paths,
# as the game's Linux code and SDL3 expect), long paths, the Windows versions it was tested on, and nothing
# that changes how the window is scaled (no dpiAware / dpiAwareness: SDL3 manages that) or how files are
# written (no requestedExecutionLevel: it would turn off UAC file virtualization, which older installs in
# protected folders rely on).
# Needs i686-w64-mingw32-windres (MinGW-w64 binutils); skipped without it.
set -euo pipefail
cd "$(dirname "$0")/../.."
command -v i686-w64-mingw32-windres >/dev/null || { echo "[SKIP] win_resources_test: no i686-w64-mingw32-windres"; exit 0; }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

[[ -f windows/albw.manifest ]] || { echo "win_resources_test: windows/albw.manifest missing" >&2; exit 1; }
[[ -f windows/resources.sh ]] || { echo "win_resources_test: windows/resources.sh missing" >&2; exit 1; }
printf '1.2.3\n' > "$TMP/VERSION"
bash windows/resources.sh "$TMP/res.o" "$TMP/VERSION" >/dev/null

python3 - windows/albw.manifest "$TMP/res.o" <<'PY'
import sys
import xml.etree.ElementTree as ET

manifest_path, obj_path = sys.argv[1], sys.argv[2]
raw = open(manifest_path, 'rb').read()
fail = []
root = ET.fromstring(raw)


def local(tag):
    return tag.rsplit('}', 1)[-1]


found = {}
for el in root.iter():
    found.setdefault(local(el.tag), []).append(el)
acp = [e.text for e in found.get('activeCodePage', [])]
if acp != ['UTF-8']:
    fail.append(f'activeCodePage is {acp}, want [UTF-8]')
lpa = [e.text for e in found.get('longPathAware', [])]
if lpa != ['true']:
    fail.append(f'longPathAware is {lpa}, want [true]')
for bad in ('dpiAware', 'dpiAwareness', 'requestedExecutionLevel', 'trustInfo'):
    if bad in found:
        fail.append(f'{bad} must not be in the manifest')
os_ids = {e.get('Id', '').lower() for e in found.get('supportedOS', [])}
want = {
    '{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}': 'Windows 10 / 11',
    '{1f676c76-80e1-4239-95bb-83d0f6d0da78}': 'Windows 8.1',
    '{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}': 'Windows 8',
    '{35138b9a-5d96-4fbd-8e2d-a2440225f93a}': 'Windows 7',
}
for gid, name in want.items():
    if gid not in os_ids:
        fail.append(f'supportedOS {name} {gid} missing')
# the namespaces Windows looks the settings up in (a wrong one is silently ignored)
ns = {
    'activeCodePage': 'http://schemas.microsoft.com/SMI/2019/WindowsSettings',
    'longPathAware': 'http://schemas.microsoft.com/SMI/2016/WindowsSettings',
}
for name, uri in ns.items():
    for e in found.get(name, []):
        if not e.tag.startswith('{' + uri + '}'):
            fail.append(f'{name} is in {e.tag.split("}")[0][1:]}, want {uri}')

obj = open(obj_path, 'rb').read()
if raw not in obj:
    fail.append('the manifest is not embedded byte for byte in the resource object')
if fail:
    sys.exit('win_resources_test: ' + '; '.join(fail))
print('win_resources_test: manifest ok (UTF-8 code page, long paths, supportedOS, no DPI / execution level)')
PY

# the resource object is a manifest resource (type 24 = RT_MANIFEST, id 1 = the process manifest)
i686-w64-mingw32-windres -J coff -O rc -i "$TMP/res.o" -o "$TMP/res.rc"
grep -qE '^1 24\b' "$TMP/res.rc" || { echo "win_resources_test: no RT_MANIFEST resource with id 1:" >&2; head -5 "$TMP/res.rc" >&2; exit 1; }
echo "win_resources_test: ok"
