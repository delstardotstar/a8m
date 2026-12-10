# 12. Utilities and diagnostics

Press UTILITY to open the utilities list. Turn DATA 1 to an item and click
to open it. Press UTILITY again to return to the list, and from the list to
HOME.

![The UTILITIES list](img/12-utilities.png)

| Item | What it does |
|------|--------------|
| PREFERENCES | Module-wide settings (below) |
| INC/DEC PRESET | Preset selection by CV, as on stock |
| INIT PRESET | Resets the current preset to an empty one. Click twice: the first click arms it |
| CALIBRATE | The calibration table, editable (below) |
| NEW FOLDER, FOLDER UTILITIES | As on stock |
| LOAD SOFTWARE | Installs firmware from the front card (see [Installing](01-installing.md)) |
| MEMORY USAGE, SD CARD USAGE | As on stock |
| AUDIO HEALTH | Processor load and audio statistics (below) |
| CV MONITOR | The CV inputs' readings |
| ABOUT | Firmware version and module information (below) |

## PREFERENCES

![PREFERENCES](img/12-preferences.png)

| Preference | Values | Default |
|------------|--------|---------|
| SCREEN BRIGHTNESS | 1 to 11 | 8 |
| SCREEN SAVER | 2 to 60 MINUTES, or NEVER | 2 MINUTES |
| GATE DELAY | 0.0 to 5.0 ms | 0.0 ms |
| AUTO-AUDITION | ON, OFF | ON |
| LOAD FOLDER WARN | ALWAYS, DIRTY, NEVER | ALWAYS |
| BROWSE PREVIEW | ON, OFF | ON |
| PRESET LOAD | CARRY, CLEAN | CARRY |

BROWSE PREVIEW and PRESET LOAD are A8M's; the others are as on stock.

- **BROWSE PREVIEW**: when ON, moving through a sample list or the source
  picker puts each item in the channel as you pass it, so you hear it. When
  OFF, nothing changes until you click.
- **PRESET LOAD**: CARRY lets reverb and delay tails ring on into a new
  preset, as on stock; CLEAN fades and clears them at each preset change.

A8M keeps its preferences on the front card, in `A8M-PREFS.YML`.

## CALIBRATE

CALIBRATE shows the module's calibration (the `cal.bin` file on the boot
card, which stock's calibration writes) as a table you can edit, with live
readings. Edits take effect at once, so you can trim a value and hear or
measure the result before saving.

![CALIBRATE: the CV table with live readings](img/12-calibrate.png)

The rows, top to bottom:

- **0 V CAPTURE: ALL** and **+-4 V CAPTURE: ALL**: measure every CV input at
  once (see the steps below).
- **The CV table**: one row per input, 1A to 8C. MV is the offset, GAIN
  the scale, and LIVE V the input's reading now, with the table applied.
  Click DATA 1 on an input's name for a menu that captures that input
  alone (0 V CAPTURE or +-4 V CAPTURE).
- **SAMPLE IN: 0 V**, then IN L and IN R: the sample input offsets.
- **OUTPUTS: LOOPBACK**, then OUT 1 to OUT 8 and MIX L and MIX R: the output
  offsets.
- **SAVE TO BOOT CARD**.

Select a value and edit it as usual. Hold DATA 1 on a value to go back to
the value last loaded from the card (LOADED VALUE). EDITED appears at the
top right once anything has changed.

### Capture steps

Each capture shows instructions, a grid of the inputs taking part, and
CLICK: MEASURE. Click DATA 1 to measure; press UTILITY to cancel.

- **CAL: 0 V**: apply 0 V to the inputs (or leave them unpatched where
  that reads 0 V), then click. Green inputs read near 0 V; their offsets
  are updated. Red ones were not near 0 V and keep their values.
- **CAL: +-4 V**: apply +4 V or -4 V to each input, click, then apply the
  opposite voltage to each and click again. The gains are updated from
  the two readings. On the grid, green is +4 V and blue -4 V.
- **CAL: OUTPUTS**: patch each output *n* to CV input *n*A, and MIX L and R
  to the sample inputs L and R, then click. The outputs are muted while it
  measures. It repeats until the readings settle, then shows the residual
  offset of each output in millivolts. Remove the patch cables afterwards.
- **CAL: SAMPLE IN**: unplug the sample inputs (or feed them 0 V), then
  click.

### Saving

**SAVE TO BOOT CARD** writes `cal.bin` to the boot card, reads it back to
check it, and keeps the previous file as `cal.bak`. The page says CAL SAVED
(or CAL SAVE FAILED). Leaving CALIBRATE with unsaved edits asks whether to
SAVE or DISCARD them.

**Note:** the input monitor is muted while CALIBRATE is open (MONITOR MUTED
HERE), so it can't disturb the measurements.

## AUDIO HEALTH

AUDIO HEALTH shows how hard the processor is working and whether audio has
been interrupted. It is meant for checking a heavy preset and for bug
reports.

![AUDIO HEALTH](img/12-audio-health.png)

The upper block shows statistics since power-on. Counts that should stay
at 0 turn yellow when they don't.

- **CPU %**: the share of each audio block's time spent rendering the last
  block. **RENDER** and **MAX** are the same in microseconds, last and
  worst, out of 667 per block.
- **OVERLD**: how many times the overload guard had to stop all sound (see
  [Signal flow](a2-signal-flow.md#the-overload-guard)).
- **LATE, REP, UNDER, MISS**: audio timing: the worst lateness, and blocks
  repeated, under-run or missed.
- **ISR, SLOW, LOOP MS**: the worst audio interrupt time, the main loop's
  slow passes, and its worst pass in milliseconds.
- **IN LOST, M1 RST, FAIL**: sample input data lost, and restarts (and
  failed restarts) of the audio port.

**STOLEN** counts zones the overload guard has stopped early. The digits 1
to 8 next to it light green for channels that are currently awake, and the
number at the right is the most voices that have sounded at once.

The lower table shows, for each stage of the audio engine, its worst and
average time per block in microseconds (MAX in orange above 300).

**Logging.** Click DATA 1 to add a line to `A8M-HEALTH.JSONL` on the front
card (HEALTH LOGGED). The top right shows how many lines have been logged.
A8M also logs a line on its own after an overload (OVERLOAD LOGGED) and
after a hang recovery. Each line records the build, the preset, the
timings, the stage table, the channels, the effect settings and the voice
counts (`voices`, `voices_max` and `stolen`). Attach the file to a bug
report.

## ABOUT

![ABOUT](img/12-about.png)

ABOUT shows:

- the firmware version, and its build tag at the right;
- MACHINES: how many voices this build has, and the families;
- CV CAL: where the CV calibration came from;
- FOLDER: the loaded folder, how many of its presets are loaded and how long
  the folder took to load;
- MPU: the processor clock.

Turn DATA 1 to scroll if the page is longer than the screen.

## If something goes wrong

- **Hang recovery.** If the firmware stops responding, a watchdog restarts
  the module about 6 seconds later, and it shows RECOVERED FROM HANG for a
  few seconds. The hang is counted in the preferences file and logged to
  `A8M-HEALTH.JSONL`.
- **Crash screen.** If the firmware crashes, it shows a fault report (the
  type of fault, registers and what was running) with the LEDs blinking,
  and stays there until you power-cycle. A photo of it helps a bug report.
- **IMAGE DAMAGED** at power-on means the firmware file on the boot card is
  corrupt (see [Installing](01-installing.md)).

## Reporting a problem

Open a GitHub issue with a photo of the crash screen and/or the
`A8M-HEALTH.JSONL` file.
