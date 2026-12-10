# 10. Stereo pairs

A Stereo/Right channel (channel mode STER on the CHANNELS page) plays as the
right half of the channel above it, its master, as on stock. A8M keeps
stock's behaviour for stereo samples and extends the pair to machines and
mixed zones.

## Offsets

A Stereo/Right channel plays its master's settings plus offsets of its own.
Select the Right channel and edit a field on its pages to set an offset
from the master's value. The offset stays when you change the master.

Offsets are available for PITCH, LEVEL, mix level, BIT DEPTH, ATTACK,
RELEASE, ALIASING, the phase-mod INDEX, START DELAY, the three EQ band
gains, and the machine's controls. Use them for small left/right
differences that widen the image: a few cents of detune, a slightly
different decay, a short START DELAY on one side.

The pair is panned hard left and right; PAN has no effect on a pair.

**Note:** the master and Right channel share one ZONE SETUP, one
compressor and one set of sends (the master's). Opening one of those pages
from the Right channel selects the master, and the top line says so (for
example STEREO: CH 1 SELECTED).

## Zones on a pair

The Right channel's zone list can follow the master's or have zones of its
own.

- **Mirrored zones.** Where the Right channel has no zone of its own, it
  plays the master's zone with the Right's offsets: the same machine, or the
  other side of a stereo sample. A new pair mirrors everything.
- **Own zones.** Pick a source on a zone of the Right channel's ZONES
  page, and that zone plays its own source, as on stock. Choose `- -` in the
  source picker to make it mirror the master again.
- If the Right channel has fewer zones than the master, the rest are
  mirrored from the master.

The Right channel is selected with the master's zone CV and the master's
zone boundaries, until it has more zones than the master or you edit one of
its boundaries.

## ZONES (R)

On a Right channel the ZONES page is titled **ZONES (R)**.

![ZONES (R): zone 2 (SW-PULSE) is the Right channel's own; the dim zones mirror the master](img/10-zones-r.png)

- Mirrored zones are shown dim; zones of the Right channel's own are white.
- A mirrored boundary is dim too. Editing it gives the Right channel its own
  copy of the boundaries; the master's list and RANGE don't change.
- Hold DATA 1 on a boundary of the Right channel's own to reset it to the
  master's (BOUNDARY RESET).

## Gates and buttons on the Right channel

A gate into the Right channel's gate input, or a press of its channel
button, fires the pair, exactly as the master's gate would. If both gates
rise together, the pair fires once. A held button holds the pair's gate.

This lets you audition the pair while editing the Right channel's
settings. Stock firmware ignores the Right channel's gate.
