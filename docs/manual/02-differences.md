# 2. What's different from stock

This chapter lists what A8M adds and where it behaves differently from the
stock firmware, with a pointer to the chapter that covers each item.

## New sound sources

- **Machines.** Any channel can play a machine (a DSP voice) instead of a
  sample, from six families: TRX, EFM, PI, GND, MNM and WAVE. See
  [Machines](03-machines.md).
- **Wave machines.** The WAVE family plays single-cycle waves cut from your
  own WAV files. See [Wave machines](04-wave-machines.md).
- **Zones as sources.** Every channel has up to 8 zones, and each zone is a
  sample or a machine. See [Zones](08-zones.md).
- **ZONE SETUP.** A new page, reached by pressing ZONES a second time, sets
  how a channel's zones are laid out (RANGE), chosen (SELECT), held (HOLD)
  and mixed (MIX). See [ZONE SETUP](09-zone-setup.md).

## New pages and fields

- **More pages per button.** Pressing a page button again steps through its
  extra pages, and the press after the last one returns to HOME:

  | Button    | Pages                                  |
  |-----------|----------------------------------------|
  | CHANNELS  | CHANNELS > REVERB > DELAY > MIX COMP   |
  | PITCH     | PITCH > TIME LOCK                      |
  | MUTATE    | MUTATE > EQ > EQ CV                    |
  | PHASE MOD | PHASE MOD > GRAIN > GRAIN CV           |
  | ENVELOPE  | ENVELOPE > FILTER                      |
  | PAN/MIX   | PAN/MIX > COMP > SENDS                 |
  | LEVEL     | LEVEL                                  |
  | ZONES     | ZONES > ZONE SETUP                     |
  | UTILITY   | UTILITY (its list holds the other pages) |

- **Machine controls on the button pages.** A machine's controls appear in
  gold on PITCH, MUTATE, PHASE MOD, ENVELOPE or LEVEL, each with its own CV
  route. See [Machines](03-machines.md).
- **START DELAY** on ENVELOPE and **REV CV** on MUTATE. See
  [Channel pages](05-channel-pages.md).
- **Per-channel effects:** FILTER, EQ and EQ CV, COMP and SENDS, plus GRAIN
  and TIME LOCK on channels with a sample zone. A zone can override the
  channel's EQ and FILTER. See [Channel effects](06-channel-effects.md).
- **Mix effects:** REVERB (three units: DEP-5, 70 and 80), DELAY and MIX
  COMP. See [Mix bus](07-mix-bus.md).
- **Utilities:** CALIBRATE as an editable table, AUDIO HEALTH, ABOUT,
  and LOAD SOFTWARE with a file picker. See
  [Utilities](12-utilities.md) and [Installing](01-installing.md).

## Changed behaviour

- **Stereo pairs.** A Stereo/Right channel's zones can mirror the master's
  or be its own, and a gate or button on the Right channel fires the pair.
  See [Stereo pairs](10-stereo-pairs.md).
- **Machine LEVEL is drive.** On a machine, LEVEL pushes the voice into a
  clipper before the envelope. Samples keep stock's LEVEL. See
  [Machines](03-machines.md).
- **Clean single-cycle loops.** Loops whose start and end don't meet at
  zero no longer click: the interpolator reads across the loop point.
- **Overload guard.** When the processor runs out of time, A8M first stops
  older zones on channels that layer zones, and only then stops all sound.
  See [Signal flow](a2-signal-flow.md).
- **Latency.** A gate reaches the output about 1.4 ms after it arrives
  (two 32-frame audio blocks, plus the converters' small delay), and GATE
  DELAY adds to it.

## Gestures that differ from stock

| Action | Stock | A8M |
|--------|-------|-----|
| Zone Lock | double-click ZONES | hold ZONES for 2 seconds |
| Import from another folder | double-click LOAD | on the LOAD page, double-click DATA 1 on the folder |

## What A8M doesn't do

- **No MIDI.** The Locutus link is not supported. MIDI CLOCK can be chosen
  as a tempo source but receives nothing.
- **Missing card utilities.** Stock's Format SD Card, Make Boot Card and
  Load Boot Software are not in A8M's UTILITY menu.

See [Compatibility and known limits](13-compatibility.md) for the full list.
