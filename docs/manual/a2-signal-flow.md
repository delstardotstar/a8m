# Appendix A2. Signal flow

This chapter follows the audio through A8M, from the zones to the jacks and
MIX L/R, for patching and programming. The engine works in blocks of 32
samples at 48 kHz (about 0.67 ms). In the diagrams, solid arrows are audio;
dashed arrows are control, sidechain or capture paths.

## The whole module

```mermaid
flowchart TB
  subgraph IN["Inputs"]
    TRIG["Gates, buttons, latch"]
    CVI["CV 1A-8C"]
    SIN["Sample input L/R"]
  end

  SMP[("Sample memory")]
  REC["Recording<br/>HPF + LEVEL"]

  subgraph CH["Channel x8"]
    ZONES["Zones: sample or machine<br/>MIX ONE / XFADE / ALL"]
    XG["XFADE group gain A-D"]
    FLT["Filter"]
    EQ["EQ"]
    CMP["Comp<br/>Drive, ratio, Mix"]
    LVL["Mix level, on/off"]
    PAN["Pan"]
    OVR["Zone EQ / FILTER override<br/>MIX ONE only"]
    ZONES --> XG --> FLT --> EQ --> CMP --> LVL --> PAN
    ZONES -.-> OVR
    OVR -.-> FLT
    OVR -.-> EQ
  end

  subgraph BUS["Mix bus"]
    SUMLR["Sum L/R"]
    SND["Send sums<br/>reverb, delay"]
    REV["Reverb<br/>DEP-5, 70 or 80"]
    DLY["Delay<br/>ping-pong"]
    RET["Add returns"]
    MC["Mix comp"]
    SUMLR --> RET
    SND --> REV --> RET
    SND --> DLY --> RET
    RET --> MC
  end

  JACK["Jacks 1-8"]
  MIXJ["MIX L / R"]
  MONADD["Add input monitor"]
  DCLK["Delay clock<br/>BPM or CV CLOCK"]

  TRIG -.-> ZONES
  CVI -.->|"routes, HOLD: see CV table"| CH
  SMP --> ZONES
  SIN -.-> REC -.-> SMP
  CMP --> JACK
  CMP -->|"send PRE"| SND
  LVL -->|"send POST"| SND
  PAN --> SUMLR
  SIN -->|"monitor sends"| SND
  SIN -->|"monitor"| MONADD
  CVI -.-> DCLK
  SIN -.->|"clock pulse, CV CLOCK on IN L/R"| DCLK
  DCLK -.-> DLY
  MC --> MONADD --> MIXJ
```

- **Jacks 1 to 8 carry the channel after the XFADE group gain, FILTER, EQ
  and COMP, and before mix level, on/off and pan.** Mix level, IN MIX and
  pan only shape what reaches MIX L/R and the POST sends. Each jack clips
  at full scale.
- **MIX L/R** is each channel's mix level and pan, summed per side. The pan
  law is about -2.5 dB per side at the centre. A Stereo/Right pair ignores
  PAN: the master is hard left and the Right channel hard right. The sum
  clips at full scale before the returns and MIX COMP, so MIX COMP can't
  pull back a sum that has already clipped.
- **Sends.** Each channel feeds a reverb send and a delay send, each summed
  to mono. PRE takes the channel after FILTER, EQ and COMP, before mix
  level and on/off; POST takes it after both. Neither sees pan. A
  Stereo/Right channel uses its master's sends. The reverb returns stereo.
  The delay takes the mono send into its left side; the two sides feed each
  other, and each repeat passes the LOW CUT and HIGH CUT again. Reverb and
  delay run side by side, and both returns are added after the mix sum and
  before MIX COMP.
- **Delay clock.** The delay time is the beat times the division. The beat
  is a set BPM, or a CV CLOCK from any CV input 1A to 8C or the sample input
  L or R, at the chosen pulses per beat. A stopped clock keeps the last
  time; before any clock the delay assumes 120 BPM.
- **Input monitor** is added after MIX COMP, so it is not compressed. Its
  gain is the recording LEVEL times MON LEVEL; its reverb and delay sends
  join the channels' sends before the effects.
- **Sample input.** The input is calibrated, brought to 48 kHz, and reaches
  the engine one block late. That copy has no high-pass and no recording
  LEVEL; it feeds phase mod, the COMP sidechain (INPUT), the delay clock
  and the monitor. Recording takes its own copy at 48, 96 or 192 kHz
  through the optional 4 Hz HIGH PASS and LEVEL. Recording captures the
  sample input only.
- **Order of channels.** A channel that another reads (a phase-mod source,
  a Stereo/Right pair's master) is rendered first. If phase-mod sources form
  a loop, one channel in the loop hears the other's previous block.
- Output calibration is applied last, per jack. There is no master level:
  MIX COMP's GAIN and DRIVE are the last level controls on MIX L/R.

## Zones

How a channel's zones become one signal. Up to 8 zones per channel, each a
sample or a machine.

```mermaid
flowchart LR
  GATE["Gate"] --> SEL
  ZCV["Zone CV<br/>(SELECT CV row)"] --> SEL
  subgraph SEL["SELECT"]
    direction TB
    MODE["GATE RISE: CV at the gate<br/>CONTINUOUS: CV every block<br/>RANDOM: a zone or a voltage (BY)<br/>ADVANCE: step by STEP"]
    MAP["RANGE + MinVoltages<br/>voltage to zone"]
    MODE --> MAP
  end
  CVS["CV inputs"] --> HOLD["HOLD at the gate<br/>NONE / PITCH / ALL"]
  GATE -.-> HOLD
  SEL -->|"pick: zone, or XFADE pair + weight"| INST
  HOLD -.-> INST
  subgraph INST["Zone instances"]
    direction TB
    Z1["Zone 1 voice"]
    Z2["Zone 2 voice"]
    ZN["... zone 8"]
  end
  INST --> MIX{"MIX"}
  MIX -->|"ONE: one zone, cut on a new pick"| SUM["Channel sum"]
  MIX -->|"XFADE: the pair, equal power by WIDTH"| SUM
  MIX -->|"ALL: every ringing zone at unity"| SUM
  GUARD["Overload guard<br/>stops zones on XFADE/ALL channels,<br/>never the newest note"] -.-> INST
  SUM --> CHAIN["XFADE group, Filter, EQ, Comp<br/>(see the whole module)"]
```

| MIX | What sums |
|-----|-----------|
| ONE | One zone sounds. A new pick cuts the old one, smoothed with SMOOTH's splice. The new zone takes over the old envelope only with FROM LAST, or on a CONTINUOUS hand-over. |
| XFADE | The two zones either side of the zone voltage sound, blended with equal power by WIDTH (and its CV). A zone leaving the pair is stopped. |
| ALL | Each pick starts that zone's own note. Notes already sounding are not cut, and all sum at unity, each on its own envelope. With CONTINUOUS select, the sounding zone hands over to the new one instead. |

- **HOLD** snapshots the CV inputs at each gate. Per-note routes (pitch,
  machine controls, sample routes) are held per note; channel-wide ones
  (pan, mix level, sends, EQ, filter) take the latest gate's snapshot.
- **Stereo/Right**: the Right channel plays the master's pick. Its empty
  zones mirror the master's, with the Right's offsets; zones it owns keep
  their own source.

The channel sum then passes the **XFADE group** gain: channels in the same
group (A to D, set in the CHANNELS page's X column) share the group CV's
-5 to +5 V among themselves, in channel order, and hand over across the
group's width. A group with no CV sits at 0 V. This is stock's channel
crossfade, separate from the zones' MIX XFADE, and it sits before the
filter, so it also shapes what the jack carries.

**Zone EQ/FILTER override (MIX ONE only).** It doesn't add a stage: while
a zone with an override plays, the channel's EQ and filter take that
zone's settings. The swap happens at the first sample of the note that
picked the zone. In MIX XFADE or ALL the channel's own settings apply.

## Inside a zone

Every sounding zone is a voice: a sample or a machine. BIT DEPTH and
ALIASING belong to the voice, not to the channel sum.

```mermaid
flowchart LR
  DATA[("Sample data")] --> RS["Resampler<br/>pitch, PITCH CV, FM,<br/>ALIASING, loop, reverse"]
  RS --> GT["GRAIN or TIME LOCK<br/>one or neither"]
  GT --> BITS["BIT DEPTH"]

  CORE["Machine<br/>44.1 kHz, controls + CV"] --> RS2["Resampler to 48 kHz<br/>pitch, ALIASING"]
  RS2 --> DRV["x LEVEL (drive)<br/>LEVEL + ZONE LEVEL + CV"]
  DRV --> CLIP["Cubic clipper"]
  CLIP --> BITS

  BITS --> GAIN["x Envelope<br/>(samples: x LEVEL, AM)"]
  GAIN --> ZOUT["To the zone sum"]

  PMS["Phase mod source:<br/>channel, input, CV"] -.-> RS
  SRC["MSRC / SYNC channel<br/>(that channel's playing zone)"] -.->|"SID-6581, DP-WAVE"| CORE
  GAIN -.->|"tap, before LEVEL (machines: drive at 0 dB)"| PMT["Other channels' phase mod"]
```

- **Sample voice.** The resampler reads the sample at the voice's rate,
  which carries PITCH CV, EXP FM and LINEAR FM, plus the phase-mod offset.
  ALIASING picks the interpolation (its CV adds to it). GRAIN replaces the
  voice's output with grains that follow its playhead; TIME LOCK steers the
  read position. GRAIN on a channel turns TIME LOCK off. BIT DEPTH reduces
  after interpolation and before the envelope and LEVEL, with no dither.
- **Machine.** The voice runs at 44.1 kHz with its control values and is
  resampled to 48 kHz at the channel's pitch. Synth and wave voices play
  the pitch themselves and are resampled at unity. The level (LEVEL, ZONE
  LEVEL and the LEVEL CV) drives a cubic clipper: clean up to 0 dB,
  saturating above. BIT DEPTH follows the clipper, then the envelope, a
  clean VCA. A machine can't be phase-modulated, and GRAIN and TIME LOCK
  don't apply to it.
- **MSRC and SYNC.** SID-6581's MSRC and DP-WAVE's SYNC can follow another
  channel (CH1 to CH8). They read that channel's playing zone, if it is a
  machine that plays a pitch; otherwise the voice uses its own frequency.
  MSRC can also follow the voice's own previous note (PREV).
- **Phase mod.** Only a channel with a sample zone is a carrier. The source
  is another channel (tapped after its envelope and before its LEVEL; for a
  machine, the clipper's output at 0 dB drive), the sample input L or R,
  or a CV. A channel can modulate itself from its previous output sample.
- **Envelope and LEVEL.** The envelope is the attack and release on the gate
  or latch. On samples, LEVEL multiplies after the envelope; on machines it
  is the drive before the clipper. EXP AM and LINEAR AM act on sample
  voices only.

## CV and HOLD

CV isn't drawn in the diagrams; each route acts at its own stage.

| Stage | Routes | Rate |
|-------|--------|------|
| Sample voice | PITCH CV, EXP FM, LINEAR FM, LEVEL CV, EXP AM, LINEAR AM, ALIASING, phase-mod INDEX, PHASE MOD SOURCE CV | every sample |
| Sample voice | BIT DEPTH, ATTACK, RELEASE, START DELAY, sample and loop points, zone select (CONTINUOUS), WIDTH | once a block |
| Machine | controls, pitch, LEVEL, BIT DEPTH | once a block (pitch ramps across the block) |
| Machine | ALIASING | every sample |
| XFADE group | group CV | every sample |
| FILTER | CUTOFF | once a block |
| EQ, other FILTER fields, GRAIN | their routes | control rate, with a glide |
| PAN, mix level | their routes | once a block, ramped across it |
| SENDS | REVERB, DELAY | once a block, with a glide |
| DEP-5 reverb, DELAY | their routes | every 32 samples |
| 70 and 80 reverb | program field routes | control rate |
| Delay clock, TIME LOCK CV CLOCK | pulse input | every sample |

Zone select on a gate (GATE RISE, RANDOM, ADVANCE) reads the CV at the gate.

**HOLD** (ZONE SETUP) makes a note read the CV inputs as they were at its
gate. PITCH holds the pitch routes (PITCH CV, EXP FM, LINEAR FM and machine
controls on the PITCH page). ALL holds every route the channel reads:
voice routes, PAN, mix level, the XFADE group CV, and the EQ, FILTER,
GRAIN and send routes. The zone select CV is never held.

"Control rate" is the firmware's main loop, slower and less regular than
the audio blocks. Fast CV on those routes sounds stepped, then smoothed by
the glide.

## The overload guard

The engine has about 600 µs to render each 667 µs block. When a block
takes longer than that, the overload guard counts it:

1. From the fourth over-budget block in a row, it stops zone notes early,
   one or more per block (more when the overshoot is larger). Each stopped
   note fades out over one block. It picks:
   - only from channels whose MIX is XFADE or ALL and that have two or more
     zones (MIX ONE channels and single-zone channels are never touched);
   - notes in their release first, oldest first, then the quietest;
   - never a note started by its channel's latest gate;
   - a Stereo/Right pair's two sides together.
2. If sixteen blocks in a row are still over budget (about 10 ms), it
   stops every voice and ignores gates for about one second.

AUDIO HEALTH shows STOLEN (notes stopped early) and OVERLD (full stops).

**Note:** a stopped zone that is another channel's phase-mod source stops
without a fade, which the modulated channel can hear as a step.
