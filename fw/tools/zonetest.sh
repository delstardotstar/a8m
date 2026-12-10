#!/bin/sh
# Builds and runs tools/zonetest.c on the host with ASan/UBSan: ops.c, preset.c,
# yml.c and the vendored voices.
# usage: tools/zonetest.sh [MZ_STOCK_DIR]   (default ../tmp/zones/fixtures/MZ STOCK, skipped if absent)
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
work=$root/tmp/zonetest
mkdir -p "$work/obj"
inc="-I$here/src -I$here/tallent -I$here/mdkit/include"
for d in "$here"/mdkit/src/*/*; do inc="$inc -I$d"; done
mnmd="-I$here/mnmd/include -I$here/mnmd/voices -I$here/mdkit/include -I$here/src"
for f in "$here"/mnmd/src/*.cpp; do
  c++ -std=c++11 -O1 -fwrapv -fno-exceptions -fno-rtti -w $mnmd -c "$f" -o "$work/mnmd-$(basename "$f" .cpp).o"
done
(cd "$work/obj" && cc -std=c99 -O1 -w $inc -c "$here/src/voices.c" "$here/src/sine_tables.c" "$here"/mdkit/src/*/*/*.c)
dir=${1:-$root/tmp/zones/fixtures/MZ STOCK}
[ -d "$dir" ] || dir=
cc -std=c11 -O1 -g -Wall -Wextra -Wno-deprecated-declarations -Wno-gnu-variable-sized-type-not-at-end \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined $inc \
  "$here/tools/zonetest.c" "$here/src/ops.c" "$here/src/preset.c" "$here/src/yml.c" "$here/src/zsel.c" "$here/src/wavecvt.c" "$here/src/r80law.c" "$here/src/r80_programs.c" \
  "$here/src/r70law.c" "$here/src/r70_programs.c" "$here/tallent/eq_math.c" "$work"/obj/*.o "$work"/mnmd-*.o -lm -o "$work/zonetest"
if [ -n "$dir" ]; then "$work/zonetest" "$dir"; else "$work/zonetest"; fi
