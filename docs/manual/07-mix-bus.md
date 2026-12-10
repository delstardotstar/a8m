# 7. The mix bus

The MIX L/R outputs carry the sum of the channels, after each channel's mix
level and pan, plus three effects: a reverb and a delay fed by the
channels' sends, and a compressor on the whole mix. Their pages follow
CHANNELS: press CHANNELS repeatedly for CHANNELS > REVERB > DELAY > MIX
COMP > HOME.

Each channel's SENDS page sets how much it feeds the reverb and delay (see
[Channel effects](06-channel-effects.md#sends)). The reverb and delay run
side by side and their stereo returns are added to the mix, before MIX
COMP.

These settings belong to the preset.

## REVERB

![REVERB on the DEP-5 unit](img/07-reverb-dep5.png)

**UNIT** picks one of three reverb engines:

- **DEP-5**: the Tallent Edition's reverb and chorus.
- **70**: an A8M reverb unit with 11 algorithms and 84 factory programs.
- **80**: an A8M reverb unit with 5 algorithms (CHAMBER, PLATE, CONCERT
  HALL, INVERSE, CHORUS+RVB) and 121 factory programs.

**ALGO** picks the algorithm. **PROGRAM** (units 70 and 80) picks a program
from that algorithm's list. On DEP-5 PROGRAM is dim and unused.

### DEP-5

ALGO is one of 1 CHORUS, 2 REVERB, 3 REV MOD, 4 CHO REV, 5 REV+CHO,
6 SER/PAR, 7 NONLIN, 8 NL MOD, 9 NL CHORUS or 11 LD NL MOD. Below it:

- **DECAY** (or **GATE** on the gated algorithms) and **DAMP**, dim on the
  chorus-only algorithm;
- **RATE** and **DEPTH** of the chorus, dim on algorithms without one;
- **LEVEL**, the return level.

Each has a CV route.

### 70 and 80

![REVERB on unit 80: a program and its fields](img/07-reverb-80.png)

![REVERB on unit 70](img/07-reverb-70.png)

After PROGRAM come the program's own fields, which differ from program to
program, then **LEVEL**. Each field has a CV route; at an amount of 1.00, a
5 V swing crosses the field's whole range. When a field has a CV route, the
value it is playing at is shown next to the title.

Picking a new program clears your edits and starts from that program's
values.

**Note:** the 70 and 80 fields follow CV at control rate, so fast CV on
them is smoothed. The DEP-5's routes are read every 32 samples.

## DELAY

![DELAY with a BPM tempo](img/07-delay.png)

A stereo ping-pong delay. The send feeds one side, and the repeats
alternate between left and right.

**TEMPO** sets the beat the delay time is based on:

- **BPM**: 40 to 240 BPM. The default is 120.
- **CV CLOCK**: a clock from any CV input 1A to 8C, or from the sample input
  L or R, at 1 to 96 pulses per beat (PPQN, default 4). The measured tempo
  is shown at the top right, or NO CLOCK.
- **MIDI CLOCK**: listed, but A8M has no MIDI input, so it shows NO CLOCK.

If a clock stops, the delay keeps its last time. Before any clock has
arrived it runs at 120 BPM.

**TIME**: the delay as a note division: 1/16, 1/8T, 1/16D, 1/8, 1/4T, 1/8D,
1/4, 1/2T, 1/4D, 1/2 or 1/1. The resulting time in milliseconds is shown at
the bottom right.

**FEEDBACK**: 0 to 120.

**LOW CUT** and **HIGH CUT**: filters on the repeats; each repeat passes
them again.

**LEVEL**: the return level.

Each field has a CV route.

The delay's tempo is also the tempo DP-DDRW's TIME follows (see
[Wave machines](04-wave-machines.md)).

## MIX COMP

![MIX COMP](img/07-mix-comp.png)

A compressor on the whole mix, after the reverb and delay returns. Its rows
are the same as a channel's COMP (see
[Channel effects](06-channel-effects.md#comp)): RATIO, THRESH, ATTACK,
RELEASE, DRIVE, GAIN, MIX and SIDECH. It has no CV routes.

There is no separate master level: MIX COMP's GAIN and DRIVE are the last
level controls on MIX L/R.

**Note:** the channel sum clips at full scale before it reaches MIX COMP,
so MIX COMP can't recover a sum that has already clipped. Keep the channel
mix levels down if the sum is hot.

## Input monitor

On SAMPLING SETUP, the MON row has stock's L and R monitor switches, and A8M
adds a level, **MON LEVEL**, and a row of two sends, **REV** and **DLY**
(MON TO REVERB and MON TO DELAY). The monitored input is scaled by the
recording LEVEL times MON LEVEL and added to MIX L/R after MIX COMP, so it
is not compressed. Its sends feed the reverb and delay like a channel's.

![SAMPLING SETUP: the MON row and the REV and DLY sends at the bottom](img/07-sampling-setup.png)

The monitor is muted while CALIBRATE is open.

## Effect tails between presets

UTILITY > PREFERENCES > PRESET LOAD sets what happens to the reverb and
delay when you change preset:

- **CARRY** (the default, as stock): tails ring on into the new preset.
- **CLEAN**: the effects fade out and are cleared at each preset change.
