# 6. Channel effects

Every channel has a filter, an EQ and a compressor, and two sends to the
mix effects. Channels with a sample zone also have Grain and Time Lock.
These effects come from the Tallent Edition firmware for the Assimil8or;
A8M adds zone overrides, CV routes in more places, and its own screens.

In a channel, the zones' sum passes through the FILTER, then the EQ, then
the COMP. The channel's output jack carries the result. See
[Signal flow](a2-signal-flow.md).

Where to find them:

| Page | Reached from |
|------|--------------|
| FILTER | ENVELOPE, pressed twice |
| EQ, EQ CV | MUTATE, pressed twice and three times |
| COMP, SENDS | PAN/MIX, pressed twice and three times |
| GRAIN, GRAIN CV | PHASE MOD, pressed twice and three times |
| TIME LOCK | PITCH, pressed twice |

A Stereo/Right channel shows and edits its master's COMP and SENDS.

## FILTER

![FILTER in ZONE mode: zone 2's override, a 24 dB low pass](img/06-filter.png)

The graph at the top draws the filter's response.

**TYPE**: OFF, LP 24, LP 12, BP 24, BP 12, HP 24, HP 12, NOTCH 24,
NOTCH 12, BAND STOP or DUAL L/BP. The numbers are the slope in dB per
octave. TYPE has its own CV route (2 types per volt at 1.00).

**CUTOFF**: the cutoff frequency. On a stereo pair it reads CUTOFF L on the
master and CUTOFF R on the Right channel. Its CV route moves it 2 octaves
per volt at 1.00.

**RES**: resonance, with a CV route.

**SPREAD** (BAND STOP) or **OFFSET** (DUAL L/BP): the second band's
distance from the cutoff, with a CV route.

When a CV route's amount is selected, the bottom line shows what one volt
does at that amount, for example +2.00 OCT/V.

Hold DATA 1 on TYPE to clear the filter to its defaults (HOLD: CLEAR); hold
it again to restore what you cleared (HOLD: RESTORE).

**EDIT** (bottom right, shown when the channel has zones) picks whether the
page edits the channel's filter (CHAN) or the selected zone's override
(ZONE). See [Zone overrides](#zone-eq-and-filter-overrides).

## EQ and EQ CV

![EQ: three bands, high-pass and EDIT](img/06-eq.png)

Three bands, **LOW**, **MID** and **HIGH**. Each column has the band's
frequency, its gain (up to +-18 dB), and its shape: SHELF for the low and
high bands or AUTO for the middle band (the width follows the gain), or a
bell with a Q from 0.5 to 16. The graph draws the curve, and the band being
edited is marked in yellow. The bottom line shows the selected frequency in
full.

**HPF**: a high-pass filter before the bands, OFF or a frequency.

**EQ**: ON or OFF for the whole EQ.

Hold DATA 1 on EQ to flatten the EQ (HOLD: CLEAR), and again to restore it.

**EDIT**: CHAN or ZONE, as on FILTER.

![EQ CV: seven routes](img/06-eqcv.png)

**EQ CV** (MUTATE pressed three times) gives the EQ seven CV routes: LO FRQ,
LO GN, MD FRQ, MD GN, HI FRQ, HI GN and HPF. At an amount of 1.00 a
frequency moves 1 octave per volt and a gain 2 dB per volt.

**Note:** the EQ, and the filter fields other than CUTOFF, follow CV at
control rate with a short glide, not at audio rate. Fast CV on them
sounds stepped and smoothed. CUTOFF follows its CV once per audio block.

## Zone EQ and FILTER overrides

A zone can have its own EQ and filter settings. While that zone is playing,
they replace the channel's.

**Note:** overrides only apply when the channel's MIX (ZONE SETUP) is ONE.
With XFADE or ALL several zones sound at once through the channel's single
EQ and filter, so the channel's settings apply. The overrides stay stored
and return when MIX is ONE again.

### The EDIT field

On a channel with zones, the EQ and FILTER pages each have an **EDIT**
field:

- **CHAN**: the page shows and edits the channel's settings. Titles are blue.
- **ZONE**: the page shows and edits the selected zone's override. Titles
  are gold. Until the zone has an override, the page shows the channel's
  settings; editing any field creates the override from what is shown.

![EQ in ZONE mode: gold titles, editing zone 2's override](img/06-eq-zone.png)

EDIT sets itself each time you open the page or change channel or zone: it
opens on ZONE when MIX is ONE and the selected zone has an override,
otherwise on CHAN. You can flip it by hand, and your choice holds until the
next page open or zone or channel change.

To remove a zone's override, set EDIT to ZONE and hold DATA 1 on EDIT: the
page says ZONE FOLLOWS CHANNEL. (On EQ the EDIT title reads HOLD:CLR as a
reminder when the field is selected; FILTER shows HOLD: FOLLOW CHANNEL on
the bottom line.)

When the selected zone has an override but MIX isn't ONE, both pages show
**OVERRIDE OFF (MIX)** in red.

![OVERRIDE OFF (MIX): the zone's override is stored but not playing](img/06-override-off.png)

The switch to a zone's settings happens at the first sample of the note
that picked the zone, so a new zone doesn't start through the previous
zone's filter.

## COMP

![COMP: the channel compressor](img/06-comp.png)

A compressor at the end of the channel, before its output jack and mix
level. The top row is a gain-reduction meter.

- **RATIO**: OFF, 1.5:1, 2:1, 3:1, 4:1, 6:1, 10:1, 20:1 or LIMIT.
- **THRESH**: 0 to 40 dB.
- **ATTACK** and **RELEASE**, in steps.
- **DRIVE**: 0 to 100 %, saturation into the compressor.
- **GAIN**: make-up gain, 0 to 24 dB.
- **MIX**: 0 to 100 %, the blend of compressed and dry signal (parallel
  compression).
- **SIDECH**: what the compressor listens to: SELF, CH 1 to CH 8 (another
  channel, for ducking), or INPUT (the sample input).

COMP has no CV routes.

## SENDS

![SENDS: reverb and delay send levels](img/06-sends.png)

- **REVERB** and **DELAY**: 0 to 100 %, each with a CV route.
- **SEND POINT**: POST (after the channel's mix level and on/off, the
  default) or PRE (after COMP, before the mix level). With PRE, a channel
  switched out of the mix still feeds the effects.

The sends are summed to mono before the effects. Pan doesn't affect them.

## GRAIN and GRAIN CV

![GRAIN on a channel with a sample zone](img/06-grain.png)

GRAIN replaces a sample voice's output with a cloud of short grains that
follow its playhead. Its rows are GRAIN (on/off), SIZE, OVERLAP, SPRAY,
DETUNE, SLIDE, SCAN, PAN (stereo pairs only), SHAPE, SKEW, OCT and RVRS.
GRAIN CV gives eight of them a CV route.

In A8M, GRAIN works on any channel with a sample zone: each sounding sample
zone gets its own grains, and machine zones on the same channel play
without grains. On a channel with no sample zone the page says SAMPLER
ONLY and CHANNEL RUNS, with the machine's name.

**Note:** GRAIN on a channel turns its TIME LOCK off.

## TIME LOCK

![TIME LOCK](img/06-time-lock.png)

TIME LOCK plays a sample in time with a tempo: it finds the hits in the
sample and plays it as slices that follow the tempo. Rows:

- **TIME LOCK**: OFF or ON, with its state: NO SAMPLE, NOT IN REVERSE,
  GRAIN MODE (GRAIN is on), FINDING HITS or LOCKED.
- **TEMPO**: CH 1, OWN, SPEED (25 % to 400 %), MIDI CLOCK, or CV CLOCK with
  its input and pulses per beat (1 to 96, default 4).
- **BEATS**: the loop's length in beats, or AUTO.

As with GRAIN, TIME LOCK works on every sample zone of a channel that has
one, and shows SAMPLER ONLY on a channel without. MIDI CLOCK can be chosen but receives nothing (A8M has no MIDI).
