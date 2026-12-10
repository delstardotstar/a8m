# 13. Compatibility and known limits

## Presets

**Stock presets on A8M.** A8M reads stock presets as stock writes them, and
they play the same. Their zones load with RANGE set to SPLIT, so every
boundary stays where it was. SELECT keeps the preset's zone mode, and HOLD
NONE and MIX ONE play as stock does.

**A8M presets on stock.** A8M saves sample zones as ordinary stock zones,
so stock firmware loads and plays them. Everything else A8M adds (machine
zones, ZONE SETUP, wave lists, Stereo/Right offsets, START DELAY, REV CV,
the effects) is saved in keys of its own, which stock firmware ignores. Don't
expect those settings to survive saving the preset on stock firmware.

**Tallent Edition presets.** A8M reads the Tallent Edition's effect
settings (EQ, filter, mix effects, Grain, Time Lock) and writes them back
when it saves.

## Known limits

- **No MIDI.** The Locutus link isn't supported. MIDI CLOCK appears as a
  tempo choice for the DELAY and TIME LOCK but receives nothing.
- **Card utilities.** Stock's Format SD Card, Make Boot Card and Load Boot
  Software are not in A8M.
- **Latency.** A gate reaches the outputs about 1.4 ms after it arrives
  (two 32-frame audio blocks, plus the converters' small delay), and GATE
  DELAY adds to it.
- **Zone overrides** only apply in MIX ONE (see
  [Channel effects](06-channel-effects.md#zone-eq-and-filter-overrides)).
- **HOLD ALL** holds pan, mix level, sends, EQ and filter per channel, not
  per note: the latest gate's values apply to every note still ringing.
- **ADVANCE** starts again at zone 1 after a preset load. STEP and BY
  LINEAR on uneven (SPLIT) layouts don't match stock's INDEX behaviour; use
  INDEX where a stock-identical result matters.
- **One wave list per channel.** DP-WAVE and DP-DDRW/DP-DENS zones on the
  same channel can't both sound (see
  [Wave machines](04-wave-machines.md#one-wave-list-per-channel)).
- **Mono chorus.** SW-ENS and DP-DENS fold their chorus to mono.
- **Stereo/Right.** A zone of the Right channel's own beyond the master's
  number of zones doesn't appear on the parameter pages.
- **Processor load.** Machines, especially the PI family, cost much more
  than samples. Eight PI voices pitched far up can exceed the processor;
  the overload guard then steps in (see
  [Signal flow](a2-signal-flow.md#the-overload-guard)).
- **LOAD SOFTWARE** installs more slowly than stock's Load Software.
- **Sample picker.** The picker on a zone's row lists only the preset
  folder's WAV files; use the SAMPLE browser for subfolders.
- **Preset CV and the sample picker.** With INC/DEC PRESET CVs set, the
  sample picker can misbehave.
- **Old machine channels.** When a preset saved by an earlier A8M build is
  saved again, never-played sample zones, zone 1's EQ/FILTER overrides and
  the own keys of a machine master's Stereo/Right channel are not kept.
