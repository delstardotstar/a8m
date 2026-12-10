#!/bin/sh
# Builds and runs tools/appidtest.c on the host. Real images are checked when present:
# fw/build/app (A8M), the reference stock app (stock/app-v304), tmp/installer/app.2026.4.0.
# usage: tools/appidtest.sh
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
work=$root/tmp/appid
mkdir -p "$work"
cc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$here/src" "$here/tools/appidtest.c" "$here/src/appid.c" -o "$work/appidtest"
set --
[ -f "$here/build/app" ] && set -- "$@" "$here/build/app" "$(sed -n 's/^#define FW_VERSION "\(.*\)"/A8M \1/p' "$here/build/version.h")"
[ -f "$root/stock/app-v304" ] && set -- "$@" "$root/stock/app-v304" "STOCK 3.04"
[ -f "$root/tmp/installer/app.2026.4.0" ] && set -- "$@" "$root/tmp/installer/app.2026.4.0" "A8M 2026.4.0"
exec "$work/appidtest" "$@"
