# 4. Wave machines

The WAVE family plays waves taken from your own WAV files. It has three
models, modelled on the Monomachine's DPRO machines:

- **DP-WAVE**: a wavetable oscillator. Each wave is a 512-point table read as
  it is, without band-limiting, so it is gritty and aliases on purpose.
  WAVE picks the wave, WP and WPM scan between neighbouring waves, and it
  can hard-sync to SFRQ or to another channel's pitch (SYNC).
- **DP-DDRW**: two band-limited oscillators that crossfade between waves
  (WAV1, WAV2 and MIX), with a bit reduction on each (BR1, BR2) and a detune
  (WID). It stays clean high up the keyboard.
- **DP-DENS**: four band-limited oscillators on one wave, the extra three at
  intervals from the first (PCH2 to PCH4), with a chorus (CHRL, CHRW).

Pick them like any machine: the WAVE family in a zone's source picker.
Their controls are on the button pages (see
[Machines](03-machines.md#which-control-is-where)).

## Terms

- **Wave list**: the WAV files the channel's WAVE machines play, in order.
  A channel has one wave list, saved with the preset.
- **Slot**: a wave's place in the list. DP-WAVE has 32 slots, DP-DDRW and
  DP-DENS 64. The WAVE, WAV1 and WAV2 controls pick a slot: on DP-WAVE each
  slot takes 4 control values (1/32 of the range), on the others 2 values.
  A slot past the end of the list plays the last wave.
- A **file** can give more than one wave (see
  [How files become waves](a1-wave-files.md#how-files-become-waves)), and
  each wave takes a slot.

## The WAVE LIST row

On a WAVE zone, the MUTATE page shows a gold **WAVE LIST** row before the
machine's controls. Its field reads WAVES and the number of files in the
list, or WAVES - when the list is empty. Click DATA 1 on it to open the WAVES page.

![MUTATE on a DP-WAVE zone, with the WAVE LIST row](img/04-mutate.png)

SAMPLE also opens the WAVES page whenever the selected zone is a WAVE zone.

## The WAVES page

![WAVES: a DP-WAVE list of eight files](img/04-waves.png)

**Header.** The title, the channel column, and at the top right the slots
used out of 32 or 64. With an empty list it says BUILT-IN.

**FROM CARD...** (first row) opens the card browser (below).

**File rows.** One row per file, showing:

- the number of the first slot its waves take (00 to 63);
- the file's name, without `.wav`; a long name scrolls on the selected row;
- its state, at the right: OK when the file is ready, or a reason it
  can't play (see [Row states](a1-wave-files.md#row-states)).

**`++`.** The row after the last file adds a file at the end.

To leave the page, press another page button, such as MUTATE.

### Editing the list

- **Click DATA 1 on a file** to pick a different file for that row from the
  WAVE FILE list of the preset's folder. `- -` removes the row; `../` goes
  back.
- **Click DATA 1 on `++`** to add a file from the WAVE FILE list at the end.

![WAVE FILE: the preset folder's WAV files](img/04-wave-file.png)
- **Hold DATA 1 on a file** for two seconds to open its menu:
  - **MOVE** (with two or more files): DATA 1 carries the file up or down
    the list; a click drops it there. Any other button puts the list back as
    it was. The bottom line reads MOVE: CLICK DROPS.
  - **REMOVE**: takes the file out of the list.
  - **RELOAD WAVES**: reads every file of the list from the card again, for
    when you have changed a file on a computer.
  - **CLEAR LIST**: empties the list, back to the built-in waves.
- **Hold DATA 1 on `++`** for RELOAD WAVES and CLEAR LIST.

A full list (all slots used) says NO SLOTS LEFT when you try to add a file.
Replacing a file is still allowed.

![The menu of a file in the list](img/04-file-menu.png)

### The card browser

FROM CARD... opens a browser of the whole front card, for building a list
from another folder.

![The card browser at the top of the card](img/04-browser.png)

- Turn DATA 1 to move; the title shows the position as n/N. Click a folder
  to open it; `../` goes up. At the top level, `../` returns to the WAVES
  page.
- **FILL FROM FOLDER** (the row after `../` in each folder) takes the folder's
  WAV files, in natural name order (`Cycle 2` before `Cycle 10`), until the
  machine's slots are full. If the list isn't empty, it asks REPLACE LIST or
  APPEND TO LIST.
- **Click a file** to add it to the end of the list. The browser stays open
  on the same row and says ADDED and the list's new size. Files already in
  the list are marked `+`; clicking one adds it again.
- The browser remembers where it was: it reopens in the last folder, on the
  last file.

Files from another folder are copied into the preset's folder first, as a
sample import does. If some can't be copied, the page says how many (for
example 2 FILES NOT COPIED), and those rows show MISSING.

### Changing the list while it plays

Editing the list never silences the machine. Each change builds the new set
of waves beside the playing one and switches over when it is complete.
Files the playing set already holds are reused without reading the card, so
removing or moving files works even with the card out.

If the card is out when a file needs reading, the old waves keep playing,
the rows that failed show NO CARD, and the bottom line says KEEPING
PREVIOUS WAVES (or NO CARD: KEEPING WAVES). The page checks the card twice
a second; when a card is back, the list rebuilds by itself.

## Built-in waves

A channel with an empty wave list plays 8 built-in waves: sine, triangle,
saw, square, a quarter pulse and three additive waves. The WAVES page says
BUILT-IN at the top and 8 BUILT-IN WAVES at the bottom. A new WAVE machine
sounds at once.

![WAVES with an empty list: the built-in waves](img/04-waves-builtin.png)

## One wave list per channel

All WAVE zones on a channel share its list. DP-WAVE's list and
DP-DDRW/DP-DENS's list are built differently, so the list is built for the
kind of the channel's first WAVE zone, and a WAVE zone of the other kind on
the same channel is silent. Put DP-WAVE and DP-DDRW/DP-DENS on different
channels.

## In the preset file

The list is saved in the channel's `Waves` key, with file names relative to
the preset's folder, like samples. A list holds at most 64 names of at most
47 characters. A longer list or name is cut when the preset loads, and a
later SAVE says SAVED: WAVES CUT.

Importing a preset or channel from another folder copies its wave files,
as it copies samples; a file that can't be copied stays in the list and
shows MISSING.

Stock firmware ignores the `Waves` key and drops it when it saves the
preset.

For how files are cut into waves, what each row state means, and details
of the three machines' behaviour, see
[Appendix A1: Wave files](a1-wave-files.md).
