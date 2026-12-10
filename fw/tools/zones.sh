#!/bin/sh
# Writes the A8M ZONES folder: tools/zones.sh OUTDIR [WAVDIR]
# WAVDIR holds Sine.wav, Click.wav, 160-09L.wav and 160-09R.wav (default: A8M TEST in tmp/testcard).
# ZONES_TRIG=1 makes every live channel fire when its preset is selected (emulator runs).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/..
out=${1:?usage: tools/zones.sh OUTDIR [WAVDIR]}
wav=${2:-$here/../../tmp/testcard/A8M TEST}
tmp=$(mktemp -d)
inc="-I$src/src -I$src/tallent -I$src/mdkit/include"
for f in "$src"/mnmd/src/*.cpp; do
  c++ -std=c++11 -O1 -w -fwrapv -fno-exceptions -fno-rtti -I"$src/mnmd/include" -I"$src/mnmd/voices" \
    $inc -c "$f" -o "$tmp/$(basename "$f" .cpp).o"
done
cc -std=c99 -O1 -w $inc $(for d in "$src"/mdkit/src/*/*; do printf -- "-I%s " "$d"; done) \
  "$here/zones.c" "$src/src/yml.c" "$src/src/preset.c" "$src/src/ops.c" "$src/src/zsel.c" "$src/src/r80law.c" \
  "$src/src/r80_programs.c" "$src/src/r70law.c" "$src/src/r70_programs.c" "$src/tallent/eq_math.c" \
  "$src/src/voices.c" "$src/src/wavecvt.c" "$src/src/sine_tables.c" "$src"/mdkit/src/*/*/*.c "$tmp"/*.o -lc++ -lm -o "$tmp/zones"
mkdir -p "$out"
"$tmp/zones" "$out"
rm -rf "$tmp"
for f in Sine.wav Click.wav 160-09L.wav 160-09R.wav; do
  cp "$wav/$f" "$out/"
done
cp "$here/zones-README.txt" "$out/README.txt"
