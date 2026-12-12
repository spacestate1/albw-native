#!/usr/bin/env bash
# Tests of the AppImage update code (packaging/appimage/albw-update.sh; docs/specs/SPEC-update-flow.md 5.1, 5.4):
# the version order and the every-launch rule (the same cases as native/platform/test/update_flow_test.c), the
# check against a stubbed request (no network), the install request, the download check, the swap, the boot
# check and the rollback. Downloads are local copies; "new AppImages" are small scripts.
#
#   bash tools/tests/appimage_update_test.sh
set -uo pipefail
cd "$(dirname "$0")/../.."
LIB=packaging/appimage/albw-update.sh
[[ -f $LIB ]] || { echo "appimage_update_test: $LIB missing" >&2; exit 1; }
# shellcheck source=../../packaging/appimage/albw-update.sh
source "$LIB"

PASS=0 FAIL=0
ok() { PASS=$((PASS + 1)); }
bad() { FAIL=$((FAIL + 1)); echo "FAIL line ${BASH_LINENO[1]}: $*" >&2; }
check() { if eval "$1"; then ok; else bad "$1"; fi; }
eq() { if [[ $1 == "$2" ]]; then ok; else bad "got '$1', expected '$2' ${3:-}"; fi; }

T0=$(mktemp -d)
trap 'chmod -R u+w "$T0" 2>/dev/null; rm -rf "$T0"' EXIT

# ---------------------------------------------------------------- version order (albw_upd_compare)
vc() { local r; r=$(upd_ver_cmp "$1" "$2"); echo "$r"; }
eq "$(vc 0.2.28 0.2.29)" -1
eq "$(vc 0.2.29 0.2.28)" 1
eq "$(vc v0.2.28 0.2.28)" 0
eq "$(vc V0.2.28 v0.2.28)" 0
eq "$(vc 0.2.9 0.2.10)" -1
eq "$(vc 0.3.0 0.2.99)" 1
eq "$(vc 1.0 1.0.0)" 0
eq "$(vc 1.0.0.1 1.0.0)" 1
eq "$(vc v0.3.0-rc1 0.3.0)" -1
eq "$(vc 0.3.0 v0.3.0-rc1)" 1
eq "$(vc v0.3.0-rc1 0.2.28)" 1
eq "$(vc 0.3.0-rc.2 0.3.0-rc.10)" -1
eq "$(vc 0.3.0-alpha 0.3.0-alpha.1)" -1
eq "$(vc 0.3.0-alpha.1 0.3.0-alpha.beta)" -1
eq "$(vc 0.3.0-beta 0.3.0-alpha)" 1
eq "$(vc 0.3.0-1 0.3.0-alpha)" -1
eq "$(vc 1.0.0+build.5 1.0.0)" 0
for b in "" v abc 0.2.x 0.2. .1 0..2 1.2.3.4.5 01.2.3 "0.2.28 " 0.2.28- 0.2.28+ 1234567890.0 "javascript:alert(1)" -1.0; do
    eq "$(vc "$b" 0.1.0)" 2 "(bad version '$b')"
done

# ---------------------------------------------------------------- every launch (albw_upd_due)
due() {   # <now> <ver> <last> <checked> <retry>
    U_LAST=$3 U_CVER=$4 U_RETRY=$5
    upd_due "$1" "$2" && echo due || echo no
}
t=2000000
eq "$(due $t 0.5.0 '' '' '')" due
eq "$(due $((t + 10)) 0.5.0 $t 0.5.0 '')" no
eq "$(due $((t + 59)) 0.5.0 $t 0.5.0 '')" no
eq "$(due $((t + 60)) 0.5.0 $t 0.5.0 '')" due
eq "$(due $((t + 3600)) 0.5.0 $t 0.5.0 '')" due
eq "$(due $((t + 5)) 0.5.1 $t 0.5.0 '')" due
eq "$(due $((t - 3600)) 0.5.0 $t 0.5.0 '')" due
eq "$(due $((t + 120)) 0.5.0 $t 0.5.0 $((t + 3600)))" no
eq "$(due $((t + 3599)) 0.5.0 $t 0.5.0 $((t + 3600)))" no
eq "$(due $((t + 3600)) 0.5.0 $t 0.5.0 $((t + 3600)))" due
eq "$(due $((t + 120)) 0.5.1 $t 0.5.0 $((t + 3600)))" due
eq "$(due $((t + 120)) 0.5.0 $t 0.5.0 $((t + 120 + 3601)))" due

# ---------------------------------------------------------------- the check, with the request stubbed
CFG=$T0/cfg
mkdir -p "$CFG"
STUB_STATUS=200 STUB_ETAG='W/"e1"' STUB_BODY="" STUB_INM=""
upd_api_get() {   # <hdr> <body> <ver> [<if-none-match>]: what the stub was asked, then its canned answer
    STUB_INM=${4:-}
    echo "$STUB_INM" > "$T0/inm"
    printf 'HTTP/2 %s\r\netag: %s\r\n\r\n' "$STUB_STATUS" "$STUB_ETAG" > "$1"
    printf '%s' "$STUB_BODY" > "$2"
    echo "$STUB_STATUS"
}
rel_body() {   # <tag> [prerelease]
    printf '{\n  "html_url": "https://github.com/spacestate1/albw-native/releases/tag/%s",\n  "tag_name": "%s",\n  "prerelease": %s,\n  "draft": false,\n  "assets": [{"name": "ALBW-native-%s-x86_64.AppImage", "digest": "sha256:%064d"}]\n}\n' \
        "$1" "$1" "${2:-false}" "$1" 0
}
key() { grep "^$1=" "$CFG/update.cache" | cut -d= -f2-; }
STUB_BODY=$(rel_body v0.6.0)
upd_check "$CFG" 0.5.0 1000000
eq "$(key latest_ver)" v0.6.0
eq "$(key release_url)" https://github.com/spacestate1/albw-native/releases/tag/v0.6.0
eq "$(key etag)" 'W/"e1"'
eq "$(key last_check_epoch)" 1000000
eq "$(key checked_ver)" 0.5.0
check '[[ -f $CFG/update.release.json ]] && grep -q "\"tag_name\": \"v0.6.0\"" "$CFG/update.release.json"'
check '! grep -q retry_after_epoch "$CFG/update.cache"'
# within the minute: no request
STUB_STATUS=500
upd_check "$CFG" 0.5.0 1000030
eq "$(key last_check_epoch)" 1000000
# 304 a launch later: If-None-Match sent (the body matches the cache), the JSON kept
STUB_STATUS=304 STUB_BODY=""
upd_check "$CFG" 0.5.0 1000100
eq "$(cat "$T0/inm")" 'W/"e1"'
eq "$(key last_check_epoch)" 1000100
check '[[ -s $CFG/update.release.json ]]'
# the JSON lost: the next request is unconditional (review finding 7)
rm -f "$CFG/update.release.json"
STUB_STATUS=200 STUB_BODY=$(rel_body v0.6.0)
upd_check "$CFG" 0.5.0 1000200
eq "$(cat "$T0/inm")" ""
check '[[ -s $CFG/update.release.json ]]'
# a JSON of another release than the cache: unconditional too
STUB_BODY=$(rel_body v0.5.9)
printf '%s' "$STUB_BODY" > "$CFG/update.release.json"
STUB_STATUS=304 STUB_BODY=""
upd_check "$CFG" 0.5.0 1000300
eq "$(cat "$T0/inm")" ""
# rate limited: an hour's back-off, fields kept
STUB_STATUS=403
upd_check "$CFG" 0.5.0 1000400
eq "$(key retry_after_epoch)" $((1000400 + 3600))
eq "$(key latest_ver)" v0.6.0
upd_check "$CFG" 0.5.0 1000500   # during the back-off: no request
eq "$(key last_check_epoch)" 1000400
STUB_STATUS=503
upd_check "$CFG" 0.5.0 $((1000400 + 3600))
eq "$(key retry_after_epoch)" $((1000400 + 3600 + 600))
# a pre-release: release fields kept, ETag and JSON dropped
STUB_STATUS=200 STUB_BODY=$(rel_body v0.7.0-rc1 true)
upd_check "$CFG" 0.5.0 1010000
eq "$(key latest_ver)" v0.6.0
eq "$(key etag)" ""
check '[[ ! -e $CFG/update.release.json ]]'
check '! grep -q retry_after_epoch "$CFG/update.cache"'
# no answer (offline): nothing written
before=$(cat "$CFG/update.cache")
upd_api_get() { echo 000; }
upd_check "$CFG" 0.5.0 1020000
eq "$(cat "$CFG/update.cache")" "$before"

# ---------------------------------------------------------------- the install request
SHA=$(printf 'new-appimage' | upd_sha256_stdin)
REQ=$T0/update.req
mkreq() { printf '%s\nver=%s\nsha256=%s\nsize=%s\n' "$1" "$2" "$3" "$4" > "$REQ"; }
mkreq 0123456789abcdef v0.6.0 "$SHA" 12
check 'upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
eq "$R_VER|$R_SHA|$R_SIZE" "v0.6.0|$SHA|12"
check '[[ ! -e $REQ ]]'   # read once, deleted at once
mkreq ffffffffffffffff v0.6.0 "$SHA" 12
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef v0.4.0 "$SHA" 12          # older (review finding 3)
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef v0.5.0 "$SHA" 12          # the same version
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef 'v0.6.0/../../x' "$SHA" 12
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef v0.6.0 "${SHA^^}" 12      # upper case
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef v0.6.0 "$SHA" 999999999999
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
mkreq 0123456789abcdef v0.6.0 "$SHA" 12x
check '! upd_req_parse "$REQ" 0123456789abcdef 0.5.0'
check '! upd_req_parse "$T0/no-such-request" 0123456789abcdef 0.5.0'
eq "$(upd_asset_url v0.6.0)" https://github.com/spacestate1/albw-native/releases/download/v0.6.0/ALBW-native-v0.6.0-x86_64.AppImage

# ---------------------------------------------------------------- the download check
F=$T0/dl
printf 'new-appimage' > "$F"
upd_magic_ok() { return 0; }   # the content check below is the hash; the magic check has its own case
check 'upd_verify "$F" "$SHA" 12'
check '! upd_verify "$F" "$SHA" 13'
check '! upd_verify "$F" "$(printf x | upd_sha256_stdin)" 12'
unset -f upd_magic_ok
source "$LIB"   # the real magic check back
check '! upd_magic_ok "$F"'
printf '\177ELF\002\001\001\000AI\002\000\000\000\000\000' > "$T0/ai"
check 'upd_magic_ok "$T0/ai"'
printf '\177ELF\002\001\001\000\000\000\000\000\000\000\000\000' > "$T0/elf"
check '! upd_magic_ok "$T0/elf"'

# ---------------------------------------------------------------- swap, boot check, rollback
# a fake installed AppImage folder; "AppImages" here are scripts, the download is a local copy
setup() {   # <script body of the "new" AppImage>
    D=$T0/apps.$RANDOM
    mkdir -p "$D"
    T=$D/ALBW-native-v0.5.0-x86_64.AppImage
    printf '#!/bin/sh\necho old\n' > "$T"
    chmod 755 "$T"
    NEW_SRC=$T0/new.$RANDOM
    printf '#!/bin/sh\n%s\n' "$1" > "$NEW_SRC"
    NSHA=$(upd_sha256 "$NEW_SRC")
    NSIZE=$(wc -c < "$NEW_SRC")
    OLD_SHA=$(upd_sha256 "$T")
    UPD_START_ID=$(upd_file_id "$T")
}
upd_fetch() { cp "$NEW_SRC" "$2"; }   # <url> <out> <max>: no network
upd_magic_ok() { return 0; }
UPD_BOOT_TIMEOUT=3
GOOD='[ -n "$ALBW_UPD_BOOT_MARKER" ] && printf "%s\n" "$ALBW_UPD_BOOT_TOKEN" > "$ALBW_UPD_BOOT_MARKER"; exit 0'

# a good update: replaced in place, the old one kept as .backup, outcome "new"
setup "$GOOD"
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" new "($UPD_ERR)"
eq "$(upd_sha256 "$T")" "$NSHA"
eq "$(upd_sha256 "$T.backup")" "$OLD_SHA"
check '[[ -x $T ]]'
check '[[ -z $(ls -A "$D" | grep -v -e "^ALBW-native-v0.5.0-x86_64.AppImage$" -e "^ALBW-native-v0.5.0-x86_64.AppImage.backup$" -e "^\.ALBW-native-v0.5.0-x86_64.AppImage.update-lock$") ]]'

# the new one exits non-zero before confirming: rolled back byte for byte
setup 'exit 1'
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" restored "($UPD_ERR)"
eq "$(upd_sha256 "$T")" "$OLD_SHA"
check '[[ $UPD_ERR == *"failed to start"* ]]'

# the new one never confirms: rolled back after the timeout, its process group stopped
setup 'sleep 30'
s0=$SECONDS
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" restored "($UPD_ERR)"
eq "$(upd_sha256 "$T")" "$OLD_SHA"
check '(( SECONDS - s0 < 15 ))'

# exits 0 without confirming: rolled back too
setup 'exit 0'
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" restored "($UPD_ERR)"

# a corrupt download: nothing changes, outcome "kept"
setup "$GOOD"
upd_install_file "$T" v0.6.0 "$(printf x | upd_sha256_stdin)" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" kept
eq "$(upd_sha256 "$T")" "$OLD_SHA"
check '[[ ! -e $T.backup ]]'
check '[[ $UPD_ERR == *SHA-256* ]]'
check '[[ -z $(find "$D" -name ".albw-update.*") ]]'   # staging folder removed

# planted links at T.new and T.backup: their targets survive (review finding 1)
setup "$GOOD"
VICTIM=$T0/victim
printf 'precious' > "$VICTIM"
ln -s "$VICTIM" "$T.new"
ln -s "$VICTIM" "$T.backup"
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" new "($UPD_ERR)"
eq "$(cat "$VICTIM")" precious
check '[[ ! -L $T.backup ]]'
eq "$(upd_sha256 "$T.backup")" "$OLD_SHA"

# another installer holds the lock: refused (review finding 2)
setup "$GOOD"
mkdir -p "$D"
( exec 8>"$D/.$(basename "$T").update-lock"; flock 8; sleep 3 ) &
lockpid=$!
sleep 0.5
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" kept
check '[[ $UPD_ERR == *"in progress"* ]]'
eq "$(upd_sha256 "$T")" "$OLD_SHA"
wait $lockpid 2>/dev/null

# the file was replaced since this AppRun started (another copy updated it): refused
setup "$GOOD"
UPD_START_ID=0:0
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" kept
eq "$(upd_sha256 "$T")" "$OLD_SHA"

# a failed restore is reported as such, and the backup kept (review finding 4)
setup 'exit 1'
upd_rollback_mv() { return 1; }
upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
eq "$UPD_OUTCOME" stuck "($UPD_ERR)"
check '[[ -f $T.backup && $UPD_ERR == *"$T.backup"* ]]'
unset -f upd_rollback_mv
source "$LIB"
upd_fetch() { cp "$NEW_SRC" "$2"; }
upd_magic_ok() { return 0; }

# a folder that can't be written: refused before downloading (skipped as root, which writes anyway)
if [[ $EUID != 0 ]]; then
    setup "$GOOD"
    chmod 555 "$D"
    upd_install_file "$T" v0.6.0 "$NSHA" "$NSIZE" 0.5.0
    eq "$UPD_OUTCOME" kept
    check '[[ $UPD_ERR == *writ* ]]'
    chmod 755 "$D"
else
    echo "  (read-only folder case skipped: running as root)"
fi

# whether the game is offered the install at all (SPEC 5.4.3)
setup "$GOOD"
check 'APPIMAGE=$T upd_install_possible'
check '! APPIMAGE= upd_install_possible'
check '! APPIMAGE=relative/x.AppImage upd_install_possible'
check '! APPIMAGE=$D upd_install_possible'
check '! APPIMAGE=$D/missing.AppImage upd_install_possible'

echo "appimage_update_test: $PASS passed, $FAIL failed"
[[ $FAIL == 0 ]]
