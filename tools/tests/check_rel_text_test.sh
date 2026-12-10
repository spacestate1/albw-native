#!/usr/bin/env bash
# tools/check_rel_text.sh (tools/link.sh's .rel.text check) against stub readelf outputs: a section
# list far longer than a pipe buffer with .rel.text near the top (the case `readelf | grep -q` under
# pipefail failed on: SIGPIPE), one without it, and a readelf that fails.
set -euo pipefail
cd "$(dirname "$0")/../.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cat > "$T/readelf_long" <<'SH'
#!/usr/bin/env bash
echo "There are 100002 section headers, starting at offset 0x1000:"
echo "  [ 1] .rel.text         REL             00000000 001000 000100 08   I 40  13  4"
yes '  [99] .filler           PROGBITS        00000000 000000 000000 00      0   0  1' | head -n 100000
SH
cat > "$T/readelf_none" <<'SH'
#!/usr/bin/env bash
echo "  [ 1] .text             PROGBITS        08049000 001000 000100 00  AX  0   0 16"
echo "  [ 2] .rel.text.unused  REL             00000000 002000 000100 08   I 40  13  4"
SH
printf '#!/usr/bin/env bash\nexit 3\n' > "$T/readelf_fail"
chmod +x "$T"/readelf_*
fail=0
# the fixture reproduces the old pipeline's false failure (else the test proves nothing)
if (set -o pipefail; "$T/readelf_long" -SW x | grep -q ' \.rel\.text '); then
    echo "check_rel_text_test: the stub did not make readelf | grep -q fail (no SIGPIPE)" >&2
    fail=1
fi
bash tools/check_rel_text.sh "$T/readelf_long" x || { echo "check_rel_text_test: .rel.text in a long list not found" >&2; fail=1; }
rc=0; bash tools/check_rel_text.sh "$T/readelf_none" x || rc=$?
[[ $rc == 1 ]] || { echo "check_rel_text_test: no .rel.text: exit $rc, want 1" >&2; fail=1; }
rc=0; bash tools/check_rel_text.sh "$T/readelf_fail" x 2>/dev/null || rc=$?
[[ $rc == 2 ]] || { echo "check_rel_text_test: failing readelf: exit $rc, want 2" >&2; fail=1; }
(( fail == 0 )) && echo "check_rel_text_test: ok"
exit $fail
