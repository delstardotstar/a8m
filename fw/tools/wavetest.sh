#!/bin/sh
# Builds tools/wavetest.cpp on the host and runs it: the wave conversion, the cutting rules,
# the DP-WAVE octave read, the Elektron packs' banks and the big-file bounds.
# usage: tools/wavetest.sh   (reads ~/Downloads/{Oxford-Overdrive,Immortal-Waves}/Wavetables,
# ~/Local/My Samples and ~/Downloads/Architecture* read-only when present)
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
work=$root/tmp/wavetest
mkdir -p "$work"
cc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/src" -c \
  "$here/src/wavecvt.c" "$here/src/wavefile.c" "$here/src/wav.c"
mv wavecvt.o wavefile.o wav.o "$work/"
c++ -std=c++11 -O1 -g -Wall -Wextra -fwrapv -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$here/mnmd/include" -I"$here/mnmd/voices" -I"$here/mdkit/include" -I"$here/src" \
  "$here/tools/wavetest.cpp" "$here/mnmd/src/dpro.cpp" "$work"/wavecvt.o "$work"/wavefile.o "$work"/wav.o -o "$work/wavetest"
exec "$work/wavetest" "$@"
