#!/usr/bin/env bash
# usage: tools/check_rel_text.sh <readelf> <elf>
# Exit 0 when <elf> has a .rel.text section (the static code relocations save-state conversion
# compares: tools/link.sh --emit-relocs, native/runtime/ss_convert.c), 1 when it has none, 2 when
# <readelf> -SW fails. The section list is read whole before it is searched: `readelf -SW | grep -q`
# under pipefail failed the link whenever grep stopped at the match and readelf, still writing,
# died of SIGPIPE.
set -euo pipefail
(( $# == 2 )) || { echo "usage: $0 <readelf> <elf>" >&2; exit 2; }
sections=$("$1" -SW "$2") || { echo "check_rel_text: $1 -SW $2 failed" >&2; exit 2; }
[[ $sections == *' .rel.text '* ]]
