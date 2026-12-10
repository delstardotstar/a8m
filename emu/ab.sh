#!/bin/sh
# Renders the machine kits (fw/tools/mach.c, emu/abkits.py) on two firmware images in the emulator and writes, per kit,
# <kit>-<old>.wav, <kit>-<new>.wav and <kit>-ab.wav (bars 1-2 old, bars 1-2 new, bars 3-4 old, bars 3-4 new; 50 ms of
# silence between them; levels as rendered), the drum kits' per-machine <kit>-<machine>-ab.wav cut from each channel's
# jack, and for the DP kits (new image only) <kit>.wav, to OUTDIR. abpost prints the checks.
# usage: A8_QEMU=<qemu tree> [A8_WAVES=<dir>:<dir>...] emu/ab.sh OLD NEW OUTDIR
#   OLD, NEW: an app image, or a git ref (tag, branch, commit) built here in a temporary detached
#   worktree that is removed afterwards. A ref v2026.4.0 is labelled 2026.4.0, any other ref its short hash.
#   A file app.NAME is labelled NAME (with app.NAME.stats next to it, the symbol addresses abrender reads).
# A8_WAVES: colon-separated folders holding the wave files the DP kits (16-18) list in their `Waves` key, each either
#   the pack's root or its Wavetables folder (Elektron's packs: Oxford-Overdrive, Immortal-Waves). They are copied
#   onto those kits' emulator cards only, never into the work folder, and those cards are deleted afterwards. The DP
#   kits are skipped when A8_WAVES is unset.
# The guest clock runs on QEMU's instruction counter (A8_ICOUNT, default shift=3,sleep=off), not the host's:
#   the host being busy, or JOBS renders at once, changes how long a render takes and nothing else. On the
#   host clock (A8_ICOUNT= empty) four renders at once made the guest repeat hundreds of audio blocks.
#   A8_TIMESCALE (default 16) stretches the peripherals' time against the instruction clock: the guest
#   runs about 2 G instructions per second of its own time, so its render_us figures are about 5 times
#   too small for the hardware.
# Kits 19-24 (SW-ENS / DP-DENS chords at CHRL 0, 64, 127; the DP-DENS ones need OSC-5/21/37 from A8_WAVES) are new-build only too;
#   with OLD = NEW only one image renders. JOBS (default 6) renders run at once. KITS (default 1-15, and 16-18 with A8_WAVES), A8_BARS (default 8).
# Needs macOS (hdiutil builds the card images), uv, and the ARM toolchain for refs.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
old=${1:?usage: emu/ab.sh OLD NEW OUTDIR}
new=${2:?}
out=${3:?}
: "${A8_QEMU:?set A8_QEMU to the QEMU tree}"
JOBS=${JOBS:-6}
KITS=${KITS:-1 2 3 4 5 6 7 8 9 10 11 12 13 14 15${A8_WAVES:+ 16 17 18}}
NEW_ONLY="16 17 18 19 20 21 22 23 24"
mkdir -p "$out"
out=$(cd "$out" && pwd)
work=$out/work
mkdir -p "$work/img"

image() {
  if [ -f "$1" ]; then
    label=$(basename "$1")
    label=${label#app.}
    cp "$1" "$work/app.$label"
    [ -f "$1.stats" ] && cp "$1.stats" "$work/app.$label.stats"
  else
    label=$(git -C "$root" rev-parse --short "$1^{commit}")
    case $1 in v[0-9]*) label=${1#v} ;; esac
    wt=$(mktemp -d)/w
    git -C "$root" worktree add --detach "$wt" "$1" >/dev/null 2>&1
    make -C "$wt/fw" >/dev/null
    cp "$wt/fw/build/app" "$work/app.$label"
    arm-none-eabi-nm "$wt/fw/build/fw.elf" | awk '$3=="audio_stats"||$3=="engine_status"{print $3, $1}' > "$work/app.$label.stats"
    grep -q 'uint32_t stolen' "$wt/fw/src/engine.h" && echo "stolen 1" >> "$work/app.$label.stats"
    git -C "$root" worktree remove --force "$wt"
  fi
  echo "$label"
}
oldl=$(image "$old")
newl=$(image "$new")

mkdir -p "$work/kits/A8M MACHINES"
SRC="$root/fw/tools/mach.c" sh "$root/fw/tools/presets.sh" "$work/kits/A8M MACHINES" >/dev/null
uv run --quiet --with numpy python -I "$root/emu/abwav.py" "$work/kits/A8M MACHINES"

waves_of() {
  sed -n 's/^    Waves : //p' "$1" | tr ',' '\n' | sed 's/^ *//; s/ *$//; s/^"//; s/"$//'
}
wave_file() {
  (
    IFS=:
    for d in $A8_WAVES; do
      for p in "$d/$1" "$d/Wavetables/$1"; do
        [ -f "$p" ] && { echo "$p"; exit 0; }
      done
    done
    echo "ab.sh: $1 is in none of A8_WAVES" >&2
    exit 1
  )
}

for k in $KITS; do
  case " $NEW_ONLY " in *" $k "*) waves_of "$work/kits/A8M MACHINES/prst$(printf %03d "$k").yml" | while read -r w; do wave_file "$w" >/dev/null; done ;; esac
done

hdiutil create -size 64m -fs "MS-DOS FAT32" -volname A8MKIT -layout MBRSPUD -ov "$work/card.dmg" >/dev/null
card() {
  hdiutil attach "$work/card.dmg" >/dev/null
  rm -rf "/Volumes/A8MKIT/A8M MACHINES"
  cp -R "$work/kits/A8M MACHINES" /Volumes/A8MKIT/
  case " $NEW_ONLY " in *" $1 "*)
    waves_of "$work/kits/A8M MACHINES/prst$(printf %03d "$1").yml" | while read -r w; do
      cp "$(wave_file "$w")" "/Volumes/A8MKIT/A8M MACHINES/$w"
    done ;;
  esac
  printf 'LastFolder : A8M MACHINES\nLastPreset : %03d\n' "$1" > /Volumes/A8MKIT/A8M-PREFS.YML
  dev=$(hdiutil info | awk '/A8MKIT/{print $1}' | sed 's/s1$//')
  hdiutil detach "$dev" >/dev/null
  rm -f "$work/card.cdr"
  hdiutil convert "$work/card.dmg" -format UDTO -o "$work/card" >/dev/null 2>&1
  mv "$work/card.cdr" "$work/img/kit$1.img"
}
for k in $KITS; do card $k; done

render() {
  k=$1; l=$2
  d=$work/run/kit$k-$l
  rm -rf "$d"; mkdir -p "$d"
  cp "$work/img/kit$k.img" "$d/sd1.img"
  python3 -I "$root/emu/abrender.py" "$k" "$work/app.$l" "$d/sd1.img" "$d" > "$d/render.log" 2>&1 || cat "$d/render.log"
  rm -f "$d/sd1.img"
}
for k in $KITS; do
  for l in $(printf '%s\n' "$oldl" "$newl" | sort -u); do
    [ "$l" = "$newl" ] || case " $NEW_ONLY " in *" $k "*) continue ;; esac
    while [ "$(jobs -r | wc -l)" -ge "$JOBS" ]; do sleep 2; done
    render "$k" "$l" &
  done
done
wait
for k in $NEW_ONLY; do rm -f "$work/img/kit$k.img"; done
rm -f "$work/card.dmg"
uv run --quiet --with numpy --with matplotlib python -I "$root/emu/abpost.py" "$work/run" "$out" "$oldl" "$newl"
echo "kits written to $out (old $oldl, new $newl)"
