# 8. Zones

On stock firmware a channel's zones are samples laid out over a zone CV. In
A8M every zone is a **source**: a sample or a machine. A channel can hold up
to 8 zones and mix the two kinds freely, so one channel can switch from a
sampled pad to a synth voice to a drum machine voice as its zone CV moves.

The zones of a channel share the channel's settings: its pitch, envelope,
filter, EQ, compressor, mix level, pan and sends. Each zone has its own:

- source (a sample, or a machine and its control settings and CV routes);
- ZONE PITCH and ZONE LEVEL offsets;
- MinVoltage (the lowest zone CV that selects it);
- EQ and FILTER override (see [Channel effects](06-channel-effects.md)).

How the zones are chosen and how they sound together is set per channel on
the ZONE SETUP page (see [ZONE SETUP](09-zone-setup.md)).

A channel with no zones shows the stock sampler pages, as stock does.

## The ZONES page

Press ZONES to open the ZONES page for the selected channel. Press ZONES
again for ZONE SETUP, and once more to return to HOME.

![ZONES page with four zones: two samples and two machines](img/08-zones.png)

**Zone rows.** One row per zone, from zone 1 at the top. Each row shows:

- the zone's source: the sample's name (without `.wav`), or the machine's
  model name;
- a small orange **level meter** to the left of the name, showing how loud
  that zone is playing;
- the zone's **MinVoltage** on the right. The last zone always reaches down
  to -5.00 V, so its value is shown dim and can't be edited.

**`++`.** The row after the last zone adds a zone, up to 8.

**Zone bar.** The vertical bar at the left is the zone CV range, +5 V at the
top and -5 V at the bottom, divided at each zone boundary. The selected
zone's span is highlighted. A yellow tick on the right edge of the bar shows
the **zone voltage**: the live zone CV for GATE RISE and CONTINUOUS, or the
virtual voltage chosen by RANDOM and ADVANCE (see
[ZONE SETUP](09-zone-setup.md)).

**Summary line.** The bottom line sums up the channel's ZONE SETUP: SELECT
(GATE, CONT, RAND or ADV), its CV, BY or STEP, then HOLD and MIX. For
example, `GATE CV A NONE ONE` or `ADV +1.25 NONE ONE`. When the line would
be too long, the middle item is left out, as in `CONT PITCH XFADE`.

### Choosing a zone's source

Click DATA 1 on a zone's name (or on `++`) to open the source picker. It
works as on the CHANNELS page (see
[Machines](03-machines.md#picking-a-machine)), except that its first item
is **- -**, which removes the zone.

![The source picker opened from ZONES](img/08-source-picker.png)

A new zone (from `++`) starts as a copy of the last zone's settings with the
new source. Changing a zone's source to a machine starts the machine's
controls at their defaults. When zone 1 changes between a drum machine and
a sustaining voice, the channel's PLAY mode follows it.

### MinVoltage

Turn DATA 1 to a zone's voltage and edit it as on stock (-5.00 to +5.00 V).
Editing a boundary by hand switches the channel's RANGE to SPLIT. Hold DATA
1 on a boundary to spread the zones evenly again: the page says RANGES
EQUALISED and RANGE returns to +-5V. See [RANGE](09-zone-setup.md#range).

### Copying a zone

Hold DATA 1 on a zone's name (or on `++`) for two seconds to open COPY ZONE
FROM. It lists every sample zone in the preset as *channel:zone name*.
Picking one copies that zone, sample and settings, into this row (or adds it
at the end, from `++`). The destination keeps its own MinVoltage.

![COPY ZONE FROM: the preset's sample zones](img/08-copy-zone.png)

### Zone Lock

Zone Lock is a two-second hold of ZONES (ZONE LOCKED, ZONE UNLOCKED); stock
uses a double-click of ZONES.

## Zone parameters on the button pages

There is no separate machine page. The button pages show the channel's
settings first, with blue titles, then the selected zone's own settings,
with gold titles:

- **PITCH** ends with ZONE PITCH (-96.00 to +60.00 semitones, as stock's
  zone offset), then any machine controls tagged for pitch.
- **LEVEL** ends with ZONE LEVEL (-90.0 to +6.0 dB), then any machine
  controls tagged for level.
- **MUTATE, PHASE MOD, ENVELOPE** end with the machine controls tagged for
  them.

The zone indicator at the top right tells you which zone the gold fields
belong to. See [Machines](03-machines.md) for the controls.

## Sample zones and machine zones together

- **Samples** in zones behave as on stock: start, end and loop points,
  LOOP MODE and the position buttons act on the selected sample zone.
- **Machines** ignore the sample-only fields. On a machine zone, MUTATE hides
  REVERSE, REV CV and SMOOTH, and PHASE MOD shows its source and index only
  if the channel also has a sample zone.
- **GRAIN and TIME LOCK** work on every sample zone of a channel that has
  one; machine zones pass through untouched.
- A machine can be a **phase-mod source** for another channel, but only a
  channel with a sample zone can be phase-modulated.

## Zones in the preset file

Sample zones are saved as stock `Zone` sections, so stock firmware still
loads them. Machine zones and the ZONE SETUP settings are saved in keys of
A8M's own, which stock ignores. See [Compatibility](13-compatibility.md).
