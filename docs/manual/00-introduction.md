# 0. Introduction

Assimil8or Machines (A8M) is a replacement firmware for the Rossum
Electro-Music Assimil8or. It keeps the stock sampler, its pages and its
preset format, and adds:

- **Machines**: DSP voices (drums, synth voices and wavetable
  oscillators) that play on any channel in place of a sample.
- **Zones as sources**: each of a channel's up to 8 zones plays a sample or
  a machine, and a new ZONE SETUP page decides how the zones are laid out,
  picked, held and mixed.
- **Effects**: a filter, EQ, compressor and sends on every channel, Grain
  and Time Lock on sample zones, and a reverb, delay and compressor on the
  mix. Most of these come from the Tallent Edition firmware; two extra
  reverb units, "70" and "80", are A8M's own.
- **Utilities**: an editable CALIBRATE, AUDIO HEALTH, a LOAD SOFTWARE that
  can install any firmware file on the card, and a watchdog that restarts
  the module if it hangs.

The Assimil8or was designed by Dave Rossum and Rossum Electro-Music. Its
hardware, its interface and the way it behaves are their work. A8M
deliberately follows that design so that it feels like an Assimil8or, and it
runs only on their hardware. Thank you to Dave Rossum and the Rossum
Electro-Music team.

A8M is an independent project. It is not made, endorsed or supported by
Rossum Electro-Music. Use it at your own risk.

## About this manual

This manual covers only what A8M adds or does differently. For everything
else (sampling, sample and loop points, play and loop modes, the Channels
page, folders and presets) the Assimil8or manual and Rossum's 2.0 New
Features Guide still apply, and this manual refers to them as "the
Assimil8or manual".

Read [Installing and updating](01-installing.md) first, then
[What's different](02-differences.md) for an overview. The chapters after
that go page by page.

## Conventions

- **Buttons** are named in capitals as printed on the panel: CHANNELS,
  ZONES, PITCH, MUTATE, PHASE MOD, ENVELOPE, PAN/MIX, LEVEL, UTILITY, LOAD,
  SAVE, SAMPLE, SAMPLING SETUP.
- **DATA 1** is the encoder. *Turn* DATA 1 to move between fields, *click*
  it to open a field for editing, and *hold* it (a long press) for a
  field's extra action, where one exists. **DATA 2** is the knob; it
  changes the value of the selected field and jumps through long lists.
- Names that appear on the screen are written as they appear: ZONE SETUP,
  GATE RISE, +-5V.
- A field's **CV route** is a CV source (OFF, the channel's own CV A, B or
  C, or any input 1A to 8C) and an amount from -2.00 to +2.00. It is set as
  on stock, in the row under the field.
- **Note:** paragraphs mark behaviour that is easy to miss.

## Colours on the parameter pages

On the button pages (PITCH, MUTATE, PHASE MOD, ENVELOPE, LEVEL) a field's
title colour says what it edits:

- **Blue** titles edit the channel: its pitch, level, envelope and so on.
- **Gold** titles edit the selected zone: its pitch and level offsets and,
  on a machine zone, the machine's own controls.

The selected zone is shown at the top right, as on stock.

![The HOME page](img/00-home.png)

The HOME page above shows a preset whose channels play a mix of samples and
machines: channel 1 a sample (its zone 1), channels 2 to 4 machines,
channels 5 and 6 a stereo sample pair, channel 7 a machine and channel 8 a
sample.
