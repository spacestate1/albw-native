#!/usr/bin/env bash
# ALBW.exe's resources (windows/resources.sh, linked by windows/build_windows.sh): the application manifest
# says UTF-8 for the ANSI code page (every narrow Win32 / C-library call then takes and returns UTF-8 paths,
# as the game's Linux code and SDL3 expect), long paths, the Windows versions it supports, and nothing
# that changes how the window is scaled (no dpiAware / dpiAwareness: SDL3 manages that) or how files are
# written (no requestedExecutionLevel: it would turn off UAC file virtualization, which older installs in
# protected folders rely on).
# It also carries a VERSIONINFO filled from the VERSION file (product, versions, GPL licence).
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

# the VERSIONINFO (Properties > Details): numbers and strings from the VERSION file, the GPL named, and no word
# that makes Windows' installer detection ask for administrator rights (the manifest has no execution level)
python3 - "$TMP/res.rc" <<'PY'
import re
import sys

rc = open(sys.argv[1], encoding='utf-8', errors='replace').read()
fail = []
if not re.search(r'^\S+ VERSIONINFO\b', rc, re.M):
    sys.exit('win_resources_test: no VERSIONINFO resource in:\n' + rc[:400])
for key in ('FILEVERSION', 'PRODUCTVERSION'):
    m = re.search(rf'^\s*{key}\s+(\d+),\s*(\d+),\s*(\d+),\s*(\d+)', rc, re.M)
    if not m or m.groups() != ('1', '2', '3', '0'):
        fail.append(f'{key} is {m.groups() if m else None}, want 1,2,3,0')
values = dict(re.findall(r'VALUE\s+"([^"]+)",\s*"([^"]*)"', rc))
for key in ('FileVersion', 'ProductVersion'):
    if values.get(key) != '1.2.3':
        fail.append(f'{key} is {values.get(key)!r}, want 1.2.3')
for key in ('ProductName', 'FileDescription', 'OriginalFilename', 'InternalName', 'CompanyName'):
    if not values.get(key):
        fail.append(f'{key} missing')
if values.get('OriginalFilename') != 'ALBW.exe':
    fail.append(f"OriginalFilename is {values.get('OriginalFilename')!r}, want ALBW.exe")
legal = values.get('LegalCopyright', '')
if not re.search(r'GPL version 2|GPL-2\.0|GPLv2', legal) or 'MIT' in legal:
    fail.append(f'LegalCopyright {legal!r} must name the GNU GPL version 2 (and not MIT)')
for key, val in values.items():
    if key != 'LegalCopyright' and re.search(r'instal|setup|updat|patch', val, re.I):
        fail.append(f'{key} {val!r} has an installer-detection keyword')
if fail:
    sys.exit('win_resources_test: ' + '; '.join(fail))
print('win_resources_test: VERSIONINFO ok (' + ', '.join(f'{k}={v!r}' for k, v in sorted(values.items())) + ')')
PY
echo "win_resources_test: ok"
