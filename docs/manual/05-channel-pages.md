# 5. Changes to the channel pages

This chapter covers the fields A8M adds to stock's PITCH, MUTATE,
ENVELOPE and LEVEL pages. The effect pages that follow them in each
button's cycle are in [Channel effects](06-channel-effects.md), and the
machine controls that appear in gold are in [Machines](03-machines.md).

## Page cycles

Each press of a page button steps to the next page in its cycle, and the
press after the last page returns to HOME. Pressing a different page
button jumps to the first page of its cycle. The cycles are listed in
[What's different](02-differences.md#new-pages-and-fields).

## MUTATE: REV CV

![MUTATE on a sample zone: REVERSE and REV CV share a row](img/05-mutate.png)

**REV CV** sits beside REVERSE. It is a CV source (OFF, CV A to C, or 1A to
8C) that flips the playback direction while it is high:

- above 1.7 V the channel plays the opposite way to its REVERSE setting;
- below 1.5 V it returns to the REVERSE setting.

The gap between the two thresholds keeps a noisy CV from flickering. The
input is read once per audio block (about 0.67 ms). A gate makes a good
source: patch a sequencer gate to reverse chosen steps.

**Note:** REVERSE, REV CV and SMOOTH are hidden on a machine zone. They
apply to sample zones only.

## ENVELOPE: START DELAY

![ENVELOPE with START DELAY as its first row](img/05-envelope.png)

**START DELAY** is the first row on ENVELOPE. It waits a set time between a
trigger and the start of the note: 0 to 500 ms, in steps of 0.1 ms up to
10 ms, 1 ms up to 100 ms, and 10 ms above that. The default is 0.

Its CV route moves it by 100 ms per volt at an amount of 1.00, within
0 to 500 ms. Triggers that arrive during a delay are queued and play in
order.

Uses:

- flams and drags, by layering two channels with different delays;
- shifting one channel's rhythm against the others;
- stereo width, with a few milliseconds of START DELAY offset on the Right
  channel of a stereo pair (see [Stereo pairs](10-stereo-pairs.md)).

The rest of the page (ATTACK with FROM ZERO / FROM LAST, RELEASE, PLAY,
LOOP and TRIG) is as on stock. LOOP is not shown on a channel with no
sample zone.

## PITCH and LEVEL

On a channel with zones, PITCH and LEVEL end with the selected zone's
offsets in gold, ZONE PITCH and ZONE LEVEL, followed by any machine
controls for that page. LINEAR FM, EXP FM, LINEAR AM and EXP AM appear only
when the channel has a sample zone.

On a channel with a machine zone, LEVEL reaches +12.0 dB, and on a machine
it is drive into a clipper rather than a volume (see
[Machines](03-machines.md#level-is-drive)).

## Lists and long names

- **DATA 2 in lists.** In a long list (samples, folders, the source picker,
  the card browser), DATA 2 jumps through the whole list and reaches both
  ends.
- **Long names scroll.** A name too long for its row scrolls on the
  selected row, after a second's pause, and on the CHANNELS page.

## Loading

While a folder loads, HOME shows a loading bar for each channel and LOADING
with a percentage. The preset you asked for is made ready first, and the
rest of the folder loads behind it.
