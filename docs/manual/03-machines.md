# 3. Machines

A machine is a DSP voice that a channel plays in place of a sample: a drum
voice, a synth voice or a wavetable oscillator. Any channel can play any
machine. A channel can also hold several machines and samples at once, in
its zones (see [Zones](08-zones.md)).

## The families

| Family | What they are |
|--------|---------------|
| TRX | Drum voices in the style of the Machinedrum's TRX machines (bass drums, snares, toms, clap, rim, cowbell, hats, cymbal, maracas, claves) |
| EFM | FM drum voices in the style of the Machinedrum's EFM machines |
| PI | Physically modelled drums and cymbals in the style of the Machinedrum's PI machines |
| GND | Voices in the style of the Machinedrum's GND machines: a sine with a pitch ramp (GND-SN), noise (GND-NS) and an impulse (GND-IM) |
| MNM | Synth voices in the style of the Monomachine: SW-SAW, SW-PULSE, SW-ENS, SID-6581, FM-STAT, FM-PAR, FM-DYN, VO-6 (speech), GND-SIN and GND-NOIS |
| WAVE | Wavetable oscillators that play your own waves: DP-WAVE, DP-DDRW, DP-DENS. See [Wave machines](04-wave-machines.md) |

The TRX, EFM and PI voices come from the mdkit project; the GND, MNM and
WAVE voices from the MNMD project. Their controls start at the
Machinedrum's and Monomachine's own kit defaults.

UTILITY > ABOUT shows how many voices the running build has and lists the
families.

## Picking a machine

On the CHANNELS page, the first column, MACHINE, shows what each channel
plays: a sample's name or a machine's model.

![CHANNELS: the MACHINE column shows each channel's source](img/03-channels.png)

Turn DATA 1 to a channel's MACHINE field and click to open the source
picker:

![Source picker: OFF, SAMPLE or a family](img/03-source-picker.png)

- **OFF** clears the channel.
- **SAMPLE** opens the list of the folder's WAV files, as on stock.
- **TRX, EFM, PI, GND, MNM, WAVE** open a family's models:

![A family's models](img/03-source-models.png)

**SWITCH...** at the top goes back to the families. Click DATA 1 on a model
to keep it. With BROWSE PREVIEW on (UTILITY > PREFERENCES), the channel
takes each model as you turn past it, and with AUTO-AUDITION on it also
plays it. Any other button cancels and puts the channel back as it was.

A new machine starts with its controls at their defaults. The channel's
PLAY mode follows the machine: GATED for the sustaining synth and wave
voices (MNM and WAVE families), 1 SHOT for the drums.

The machine becomes the channel's zone 1. The ZONES page offers the same
picker for every zone (see [Zones](08-zones.md#choosing-a-zones-source)).

## Controls on the button pages

Each machine has up to 8 controls, each 0 to 127 (some show a named choice
instead of a number). There is no separate machine page: each control
appears on the button page that suits it, in gold, after the channel's own
fields:

- **PITCH**: tuning and pitch-envelope controls (PTCH, TUNE, RAMP, the
  chorus voices' PCH2 to PCH4).
- **ENVELOPE**: decay and time controls (DEC, HOLD, CLEN, TIME).
- **MUTATE**: tone and timbre controls (TONE, SNAP, CLIP, WAVE).
- **PHASE MOD**: FM and modulation controls (MOD, MFRQ, FB, SYNC).
- **LEVEL**: a voice's internal levels (UVAL, CVOL, ST).

![PITCH on a TRX-BD channel: the channel's PITCH in blue, then ZONE PITCH and the machine's PTCH and RAMP in gold](img/03-pitch.png)

Each control shows its value with a bar, and its own CV route in the row
below: a source and an amount. At an amount of 1.00, 5 V sweeps the control
across its whole range.

A page with nothing to show for the machine says so. For example, PHASE MOD
on a TRX machine shows NO MOD PARAMS and the model's name.

![MUTATE on a TRX-BD channel](img/03-mutate.png)

![PHASE MOD on a SID-6581 channel: its modulation controls](img/03-phase-mod.png)

### Which control is where

The tables below list each model's controls by page. Choice controls are
described under [Voice notes](#voice-notes).

#### TRX

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| TRX-BD | PTCH RAMP RDEC | DEC | STRT NOIS HARM CLIP | – | – |
| TRX-SD | PTCH BUMP BENV | DEC | SNAP TONE TUNE CLIP | – | – |
| TRX-XT | PTCH RAMP RDEC | DEC | DAMP DIST DTYP | – | – |
| TRX-CP | – | – | CLPY TONE HARD RICH RATE ROOM RSIZ RTUN | – | – |
| TRX-RS | PTCH | DEC | DIST | – | – |
| TRX-CB | PTCH BUMP | DEC | ENH DAMP TONE | – | – |
| TRX-CH | – | DEC | GAP HPF LPF MTAL | – | – |
| TRX-OH | – | DEC | GAP HPF LPF MTAL | – | – |
| TRX-CY | – | DEC | RICH TOP TTUN SIZE PEAK | – | – |
| TRX-MA | – | ATT SUS REV | DAMP RATL RTYP TONE HARD | – | – |
| TRX-CL | PTCH | DEC | DUAL ENH TUNE CLIC | – | – |
| TRX-XC | PTCH RAMP RDEC | DEC | DAMP DIST DTYP | – | – |
| TRX-B2 | PTCH RAMP | DEC HOLD | TICK NOIS DIRT DIST | – | – |

#### EFM

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| EFM-BD | PTCH RAMP RDEC | DEC | – | MOD MFRQ MDEC MFB | – |
| EFM-SD | PTCH | DEC NDEC | NOIS HPF | MOD MFRQ MDEC | – |
| EFM-XT | PTCH RAMP RDEC | DEC | CLIC | MOD MFRQ MDEC | – |
| EFM-CP | PTCH | DEC CDEC | CLPS HPF | MOD MFRQ MDEC | – |
| EFM-RS | PTCH | DEC SDEC | HPF SNAR SPTC | MOD SMOD | – |
| EFM-CB | PTCH | DEC | SNAP | FB MOD MFRQ MDEC | – |
| EFM-HH | PTCH | DEC | – | TREM TFRQ MOD MFRQ MDEC FB | – |
| EFM-CY | PTCH | DEC | HPF | FB MOD MFRQ MDEC | – |

#### PI

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| PI-BD | PTCH | DEC | HAMR TENS DAMP | – | – |
| PI-SD | PTCH | DEC RDEC | HARD RING TENS RVOL | – | – |
| PI-MT | PTCH | DEC | HARD HAMR TUNE DAMP SIZE POS | – | – |
| PI-ML | PTCH | DEC | HARD TENS | – | – |
| PI-MA | – | DEC | GRNS GLEN SIZE HARD | – | – |
| PI-RS | PTCH | DEC RDEC | HARD RING RVOL | – | – |
| PI-RC | PTCH | DEC GRAB | HARD RING AG AU BR | – | – |
| PI-CC | PTCH | DEC GRAB | HARD RING AG AU BR | – | – |
| PI-HH | PTCH | DEC CLOS | CLSN RING AG AU BR | – | – |

#### GND

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| GND-SN | PTCH RAMP RDEC | DEC | – | – | – |
| GND-NS | – | DEC | – | – | – |
| GND-IM | – | UP DOWN | – | – | UVAL DVAL |

#### MNM

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| SW-SAW | TUNE | – | UNIL UNIW UNIX SUBX SUB1 SUB2 | – | – |
| SID-6581 | TUNE | – | PW WAVE | PWAD PWRS MOD MSRC MFRQ | – |
| SW-PULSE | TUNE | – | UNIL UNIW SUB1 SUB2 PW | PWAD PWRS | – |
| SW-ENS | PCH2 PCH3 PCH4 TUNE | – | WAVE PW | CHRL CHRW | – |
| FM-STAT | 1FIN TUNE | 1ENV | TONE | 1FRQ 1FB 2FRQ 2VOL | – |
| FM-PAR | TUNE | 1ENV 2ENV 3ENV | TONE | 1FRQ 2FRQ 3FRQ | – |
| FM-DYN | TUNE | 1FEN 1VEN 2ENV | – | 1FRQ 1VOL 2FRQ 2FB | – |
| VO-6 | TUNE | CLEN | VOC1 VOC2 VOIC CONS | VSW | CVOL |
| GND-SIN | TUNE | – | – | – | – |
| GND-NOIS | TUNE | – | RED RES | STON | ST |

#### WAVE

| Model | PITCH | ENVELOPE | MUTATE | PHASE MOD | LEVEL |
|---|---|---|---|---|---|
| DP-WAVE | TUNE | – | WAVE WP | WPM WPRS SYNC SFRQ | – |
| DP-DDRW | TUNE | TIME | WAV1 MIX WAV2 BR1 BR2 | WID | – |
| DP-DENS | PCH2 PCH3 PCH4 TUNE | – | WAVE | CHRL CHRW | – |

## The channel's fields on a machine

A machine uses the channel's PITCH, envelope (ATTACK and RELEASE),
LEVEL, BIT DEPTH and ALIASING, but some act differently from a sample.

### PITCH

The machine runs at 44.1 kHz and is resampled to the output rate at the
channel's pitch, so PITCH, its CV and ZONE PITCH transpose a drum voice as
they would a sample. Synth voices (the MNM and WAVE families) play the
pitch themselves and stay clean at any pitch; for them PITCH sets the note.

**Note:** PITCH CV at 0.50 is 1 V per octave, as on stock.

### LEVEL is drive

On a machine, LEVEL is not a volume control after the envelope as on a
sample. The level (the channel's LEVEL, plus ZONE LEVEL, plus the LEVEL CV)
drives the voice into a soft clipper:

- at 0.0 dB and below the voice stays clean;
- above 0.0 dB, up to +12.0 dB, the clipper saturates and then distorts, but
  the output gets no louder;
- at -60.0 dB and below the voice is silent.

The envelope comes after the clipper, as a clean VCA, so ATTACK and RELEASE
shape the driven sound without changing its colour.

**Note:** to make a machine quieter, turn LEVEL below 0 dB, or use PAN/MIX's
mix level. To make it louder in the mix, use the mix level; LEVEL above
0 dB only adds distortion.

Samples are unchanged: their LEVEL (-90.0 to +6.0 dB) is applied after the
envelope, as on stock.

![LEVEL on a machine channel](img/03-level.png)

### BIT DEPTH and ALIASING

Both are on MUTATE, as on stock.

- **BIT DEPTH** (1.0 to 32.0 bits; 32.0 is off) reduces the machine's output
  after the clipper.
- **ALIASING** picks the resampler's interpolation, as on a sample. At 0 a
  machine is resampled with a smooth interpolator; higher values use
  stock's interpolation steps. Its CV acts as on a sample.

### Fields machines don't use

On a machine, MUTATE hides REVERSE, REV CV and SMOOTH. LINEAR FM, EXP
FM, LINEAR AM and EXP AM are shown only when the channel also has a sample
zone, and act on the sample zones. LOOP MODE and the sample and loop point
buttons have no effect on a machine.

### Phase modulation

A machine can't be phase-modulated, but it can be the source for another
channel: set the other channel's PHASE MOD SOURCE to the machine's channel.
The machine is tapped after its clipper at 0 dB drive and after the
envelope.

## Voice notes

- **SID-6581**: WAVE picks TRI, SAW, PULS, MIX or NOIS. MIX is a pulse and
  saw combined. MOD is OFF, RING, SYNC or R+S (ring and sync), and MSRC
  picks the modulator's frequency: OWN (MFRQ), PREV (the pitch of the
  previous note on that voice; the first note uses its own pitch; on a
  channel with zones, each zone's voice keeps its own previous note) or
  CH1 to CH8.
- **DP-WAVE**: SYNC is OFF, OWN (sync to SFRQ) or CH1 to CH8.
- **CH1 to CH8** (MSRC, SYNC) follow that channel's playing zone, and only
  if it is a machine that plays a pitch (an MNM or WAVE voice). Otherwise,
  or if the channel picked is the voice's own, the voice falls back to its
  own frequency (MFRQ or SFRQ).
- **SW-ENS** and **DP-DENS**: PCH2, PCH3 and PCH4 set the extra
  oscillators' intervals from the first, from -12 to +12 semitones,
  including some just ratios (such as 3:2), or OFF. CHRL is the chorus
  level and CHRW its width. The chorus is mono, so CHRW only trims the
  chorus level.
- **DP-DENS** turns down as more oscillators sound, so a four-note chord is
  no louder than one note.
- **FM-STAT, FM-PAR**: the operator frequency controls (1FRQ, 2FRQ, 3FRQ)
  step through ratios from 1:64 to 4.
- **VO-6**: the Monomachine's formant (speech) voice. VOC1 and VOC2 are
  vowels, VOIC turns the voice from voiced to whispered, and CONS puts a
  consonant before the vowel (- for none, then B, D, F ... Z); CLEN and CVOL
  are the consonant's length and level. With VSW off the consonant plays
  nearly alone. VO-6 follows the channel's envelope.
- **GND-NOIS**: a continuous noise; a trigger doesn't restart it. RED fades
  white noise into pink (at 64) and brown (at 127). RES fades in a band-pass
  at the played note. ST raises the level by up to 3 dB.
- **PI-BD** has no HARD control (the Machinedrum ignores it). Its controls
  are PTCH, DEC, HAMR, TENS and DAMP.

## CPU

Machines cost far more processing than samples, and some more than others
(the PI voices most). AUDIO HEALTH shows the load. If the module runs out of time, the overload
guard steps in; see [Signal flow](a2-signal-flow.md#the-overload-guard).
