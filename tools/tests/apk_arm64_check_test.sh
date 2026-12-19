#!/usr/bin/env bash
# packaging/android/build_apk.sh's ARM64 library check (its ALBW_APK_ARM64_CHECK block), run on small
# AArch64 libraries built here from runtime/arm64_layout.h as the staged libmain.so / libalbwboot.so:
# a library linked for the other layout (ALBW_ODIN_LAYOUT; a stale libmain.so packaged with
# ALBW_APK_SKIP_LINK=1) or one that does not sit in the game range is refused (PR #152 review F1).
# Needs clang with the AArch64 target, ld.lld and llvm-readelf (the pinned LLVM).
#   bash tools/tests/apk_arm64_check_test.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
T=$(mktemp -d "${TMPDIR:-/tmp}/apk_arm64_check.XXXXXX")
trap 'rm -rf "$T"' EXIT
re=$(command -v llvm-readelf) || { echo "apk_arm64_check_test: no llvm-readelf" >&2; exit 1; }
sed -n '/ALBW_APK_ARM64_CHECK_BEGIN/,/ALBW_APK_ARM64_CHECK_END/p' packaging/android/build_apk.sh > "$T/check.sh"
grep -q 'llvm-readelf' "$T/check.sh" || { echo "build_apk.sh: no ALBW_APK_ARM64_CHECK block" >&2; exit 1; }
# the NDK's llvm-readelf, as build_apk.sh finds it
mkdir -p "$T/ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
ln -s "$re" "$T/ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"

# a library at the game base, with what pmem.c / boot.c put in it from arm64_layout.h
cat > "$T/lib.c" <<'EOF'
#include "arm64_layout.h"
#ifdef ALBW_A64_LAYOUT_RECORD
ALBW_A64_LAYOUT_RECORD
#endif
#ifdef FIXTURE_BIG
char big[0x04000000];   /* ends past the game range */
#endif
int fixture_data = 1;
int fixture_fn(void) { return fixture_data; }
EOF
lib() {   # lib <out> [cflags / ldflags...]
    local out=$1; shift
    clang --target=aarch64-linux-android24 -fPIC -shared -nostdlib -fuse-ld=lld -O1 -Inative/runtime \
        -Wl,--image-base=0x66000000 -Wl,-z,max-page-size=16384 "$@" "$T/lib.c" -o "$T/$out"
}
lib default.so
lib odin.so -DALBW_ODIN_LAYOUT
lib big.so -DFIXTURE_BIG
cp "$T/default.so" "$T/bare.so"   # a library from before the layout record
llvm-objcopy --remove-section=.albw_layout "$T/bare.so"

fail=0
# expect <accept|refuse> <what> <libmain.so> <libalbwboot.so> <ALBW_ODIN_LAYOUT> [message the refusal names]
expect() {
    local want=$1 what=$2 main=$3 boot=$4 odin=$5 msg=${6:-} rc=0 layout=default
    [[ $odin == 1 ]] && layout=odin
    rm -rf "$T/out" && mkdir -p "$T/out/pkg/lib/arm64-v8a"
    # the link's layout marker says what the build asked for; the libraries are what is packaged
    echo -n $layout > "$T/out/arm64-layout.txt"
    cp "$T/$main" "$T/out/libmain.so"
    cp "$T/$main" "$T/out/pkg/lib/arm64-v8a/libmain.so"
    cp "$T/$boot" "$T/out/pkg/lib/arm64-v8a/libalbwboot.so"
    (ABI=arm64-v8a OUT=$T/out P=$T/out/pkg NDK=$T/ndk NDK_HOST=linux-x86_64 ALBW_ODIN_LAYOUT=$odin
     set -euo pipefail; . "$T/check.sh") > "$T/log" 2>&1 || rc=$?
    local ok=1
    if [[ $want == accept ]]; then
        [[ $rc == 0 ]] || ok=0
    else
        [[ $rc != 0 ]] && { [[ -z $msg ]] || grep -q "$msg" "$T/log"; } || ok=0
    fi
    if [[ $ok == 0 ]]; then
        echo "FAIL: $what: want $want, exit $rc" >&2; sed 's/^/    /' "$T/log" >&2; fail=1
    else
        echo "ok: $what ($want)"
    fi
}
expect accept "default libmain.so, default boot"  default.so default.so 0
expect accept "Odin libmain.so, Odin boot"        odin.so    odin.so    1
expect refuse "default libmain.so packaged for Odin (marker odin)"  default.so odin.so 1 'layout'
expect refuse "Odin libmain.so packaged for default (marker default)" odin.so default.so 0 'layout'
expect refuse "libmain.so without a layout record" bare.so default.so 0 'layout'
expect refuse "libmain.so past the game range"   big.so default.so 0 'game range'
exit $fail
