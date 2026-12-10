#!/bin/sh
# DPRO parity: builds the host driver and renders the harness's cases through our voices,
# then runs the harness's accept.py. usage: dpro.sh HARNESS_DIR [OUT_DIR]
# HARNESS_DIR holds accept.py and out/refs (refs.py's output); the driver feeds its wave data
# straight to the voice core.
set -e
cd "$(dirname "$0")/.."
H=${1:?harness dir}
OUT=${2:-tmp/dpro/ours}
mkdir -p "$OUT" tmp/dpro
cc -O2 -std=c11 -Wall -Wextra -c -o tmp/dpro/wavecvt.o src/wavecvt.c
c++ -O2 -std=c++11 -fwrapv -Wall -Wextra -Imnmd/include -Imnmd/voices -Imdkit/include -Isrc \
    -o tmp/dpro/dprodrv tools/dprodrv.cpp mnmd/src/dpro.cpp tmp/dpro/wavecvt.o
uv run --no-project --with numpy python tools/dpro_cases.py "$H" tmp/dpro/dprodrv "$OUT"
(cd "$H" && uv run --no-project --with numpy python accept.py "$(cd - >/dev/null; pwd)/$OUT")
