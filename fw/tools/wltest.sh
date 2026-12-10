#!/bin/sh
# Builds tools/wltest.c on the host: the real samples.c (entry table, aux pool) and wavelist.c, with the
# card and the ARM barriers stubbed. usage: tools/wltest.sh
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
work=$root/tmp/wltest
mkdir -p "$work/shim"
cat > "$work/shim/mmu.h" <<'H'
#ifndef MMU_H_INCLUDED
#define MMU_H_INCLUDED
#include <stdint.h>
#define DMA_REGION 0xffffffffu
#define POOL_GUARD 0u
#define CACHE_LINE 64u
static inline void dcache_inval_lines(const volatile void *p, uint32_t n) { (void)p; (void)n; }
static inline void dcache_sync(void) {}
static inline void preload_lines(const volatile void *p, uint32_t n) { (void)p; (void)n; }
#endif
H
for f in samples wavelist; do
  sed 's/__asm__ volatile("dmb" ::: "memory")/(void)0/' "$here/src/$f.c" > "$work/$f.c"
done
cc -std=c11 -O1 -g -Wall -Wextra -Wno-pointer-to-int-cast -Wno-void-pointer-to-int-cast -fsanitize=address,undefined \
  -DSAMPLE_POOL_LIMIT=700000u -I"$work/shim" -I"$here/src" -I"$here/fatfs" -I"$here/tallent" -I"$here/mdkit/include" \
  "$here/tools/wltest.c" "$work/samples.c" "$work/wavelist.c" "$here/src/wavecvt.c" "$here/src/wavefile.c" "$here/src/wav.c" -lm -o "$work/wltest" 2>&1 | head -60
exec "$work/wltest"
