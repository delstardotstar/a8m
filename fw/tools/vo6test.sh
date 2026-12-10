#!/bin/sh
# Builds and runs tools/vo6test.c on the host: VO-6 after a release (see the file).
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
work=$root/tmp/vo6test
mkdir -p "$work"
inc="-I$here/src -I$here/mdkit/include"
for d in "$here"/mdkit/src/*/*; do inc="$inc -I$d"; done
mnmd="-I$here/mnmd/include -I$here/mnmd/voices -I$here/mdkit/include -I$here/src"
for f in "$here"/mnmd/src/*.cpp; do
  c++ -std=c++11 -O2 -fwrapv -fno-exceptions -fno-rtti -w $mnmd -c "$f" -o "$work/mnmd-$(basename "$f" .cpp).o"
done
cc -std=c99 -O2 -w $inc "$here/tools/vo6test.c" "$here/src/voices.c" "$here/src/wavecvt.c" "$here/src/sine_tables.c" \
  "$here"/mdkit/src/*/*/*.c "$work"/mnmd-*.o -lc++ -lm -o "$work/vo6test"
"$work/vo6test"
