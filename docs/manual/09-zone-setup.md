# 9. ZONE SETUP

The ZONE SETUP page sets how a channel's zones are laid out over the zone
CV, how a zone is chosen, what a note keeps from its CVs, and how zones
sound together. It is a channel setting: each channel has its own, and a
Stereo/Right channel uses its master's.

To open it, press ZONES on the ZONES page (press ZONES once to reach ZONES,
twice for ZONE SETUP). Press ZONES again to return to HOME.

![ZONE SETUP: CONTINUOUS select, MIX XFADE with WIDTH](img/09-zone-setup.png)

The page has four main rows, RANGE, SELECT, HOLD and MIX. SELECT and MIX
each have an indented row (or two) below them that changes with their
setting.

The defaults (GATE RISE, HOLD NONE, MIX ONE, STEP and BY INDEX) play as
stock does.

## RANGE

The span of zone CV that the zones are spread over.

- **+-5V**: the zones share -5 V to +5 V evenly. The default for new
  presets.
- **0-5V**: the zones share 0 V to +5 V evenly, and the last zone also takes
  everything below 0 V. Useful with unipolar sources such as envelopes and
  most sequencers.
- **SPLIT**: each zone keeps the MinVoltage you set on the ZONES page.
  Adding a zone halves the lowest zone, as stock does.

On +-5V and 0-5V, adding or removing a zone re-spreads the zones evenly.
Editing a boundary on the ZONES page switches RANGE to SPLIT.

When you leave SPLIT for +-5V or 0-5V, your hand-placed boundaries are
remembered for that channel. Coming back to SPLIT restores them, as long as
you haven't added or removed zones and haven't changed preset.

**Note:** presets made on stock firmware load as SPLIT, so their zones stay
exactly where stock put them.

## SELECT

How a zone is chosen. The four choices are stock's.

- **GATE RISE**: the zone CV is read when the gate rises, and that zone
  plays the note.
- **CONTINUOUS**: the zone CV is read all the time, and the playing zone
  changes as the CV moves, without a new gate.
- **RANDOM**: each gate picks a zone at random. The zone CV is ignored.
- **ADVANCE**: each gate moves to the next zone. The zone CV is ignored.

The indented row under SELECT depends on the choice:

### CV (GATE RISE and CONTINUOUS)

The zone CV: OFF, CV A, CV B, CV C (the channel's own inputs) or any input
1A to 8C. It is always read live: HOLD never freezes it.

### BY (RANDOM)

![ZONE SETUP with RANDOM BY LINEAR on a SPLIT layout](img/09-random-linear.png)

- **INDEX**: every zone is equally likely, as on stock. The default.
- **LINEAR**: each gate draws a random voltage over the RANGE span, and the
  zone under it plays. Wider zones play more often, so you can weight the
  choice by moving boundaries. With MIX XFADE, a draw can land between two
  zones and blend them.

The yellow tick on the ZONES page shows the voltage drawn.

**Note:** one random generator serves all channels, and it is not reset
when a preset loads, so a sequence of picks doesn't repeat.

### STEP and AMOUNT (ADVANCE)

![ZONE SETUP with ADVANCE STEP LINEAR and its AMOUNT](img/09-advance-linear.png)

- **INDEX**: each gate plays the next zone, wrapping from the last to the
  first, as on stock. The default.
- **LINEAR**: ADVANCE keeps a virtual voltage and moves it by AMOUNT on each
  gate, wrapping around within the RANGE span. The zone under the voltage
  plays. This allows half steps, skips and walking backwards.

**AMOUNT** (LINEAR only) is the step: -10.00 V to +10.00 V in 0.01 V steps.
It can't be 0.00: turning through zero jumps to the other side. The first
default is +1.00 V. A positive AMOUNT walks towards higher zone numbers
(down the zone bar). Switching back to INDEX keeps the AMOUNT for next
time.

Some examples on four even zones over +-5V (2.50 V apart):

| AMOUNT | Order on successive gates |
|--------|---------------------------|
| +2.50 | 1, 2, 3, 4 (the same as INDEX) |
| +1.25 | each zone twice; with MIX XFADE, every other gate blends two zones |
| -2.50 | 1, 4, 3, 2 |
| +5.00 | 1, 3, 1, 3 |

The walk starts at zone 1's centre. The first RANDOM or ADVANCE gate after
a preset load (or anything that silences the module) plays zone 1.

## HOLD

What a note keeps from its CV inputs. At each trigger the channel takes a
snapshot of the CVs it reads, and HOLD says which routes use the snapshot
instead of the live CV.

- **NONE**: every route follows the live CV, as on stock.
- **PITCH**: the pitch routes are frozen at the trigger: PITCH CV, LINEAR
  FM, EXP FM, and machine controls on the PITCH page.
- **ALL**: every route the channel reads is frozen at the trigger: the
  pitch routes, the other machine controls and sample routes, pan, mix
  level, the channel crossfade (XFADE group) CV, EQ, filter, sends and
  Grain.

The zone CV (SELECT's CV row) is never held.

With one zone, HOLD is a sample-and-hold of the CVs at the gate. With MIX
XFADE or ALL, each sounding note keeps its own snapshot, so overlapping
notes can sit at different pitches.

**Note:** pan, mix level, sends, EQ and filter are one setting for the whole
channel. Under HOLD ALL they take the snapshot of the latest trigger, which
moves every note still ringing on that channel. Grain settings are likewise
per channel.

## MIX

How the channel's zones sound together.

- **ONE**: one zone at a time, as on stock. A new pick cuts the zone that
  was playing, using the channel's SMOOTH splice, machines included.
- **XFADE**: the two zones on either side of the zone voltage play together
  under one envelope, blended by an equal-power crossfade. Moving the CV
  from one zone's centre to the next fades smoothly from one source to the
  other.
- **ALL**: each pick starts a new note on that zone, with its own envelope,
  and notes already sounding are not cut. With ADVANCE or RANDOM, each gate
  adds a zone over the ones still ringing; with GATE RISE, the CV picks which
  zone each gate adds. All notes are summed at full level.

XFADE and ALL need at least two zones; with one zone they act as ONE.

**Note:** zone EQ and FILTER overrides only apply in MIX ONE (see
[Channel effects](06-channel-effects.md)).

**Note:** MIX ALL can stack several notes at full level. Leave headroom, or
use the channel's COMP.

### WIDTH (XFADE)

How much of the gap between two zone centres is blended, 0 to 100 %. The
default, 100 %, blends across the whole gap. Lower values keep each zone
pure around its centre and blend only near the boundary. 0 % sounds like
MIX ONE.

The row under WIDTH is its CV route: a source and an amount. At 1.00, each
volt adds 20 % (so +2.5 V takes 50 % to 100 %).

## Combinations

SELECT, HOLD and MIX combine freely. Some useful starting points:

| SELECT | HOLD | MIX | Result |
|--------|------|-----|--------|
| GATE RISE | NONE | ONE | Stock behaviour |
| GATE RISE | NONE | ALL | A drum kit on one channel: the CV picks the drum, earlier hits ring on |
| CONTINUOUS | NONE | XFADE | A morph: sweep the CV to blend between sources |
| ADVANCE (LINEAR) | PITCH | ALL | An arpeggio or chord that builds one note per gate, each at the pitch it was played |
| RANDOM (LINEAR) | NONE | ONE | Weighted random variation between samples |
| GATE RISE | ALL | ONE | A sample-and-hold of every CV route at the gate |

## Test presets

`fw/tools/zones.sh` writes **A8M ZONES**, a folder of 72 test presets that
cover the SELECT, HOLD and MIX grid, STEP, BY, WIDTH, RANGE, kits, chords
and Stereo/Right (see `fw/tools/zones-README.txt`).
