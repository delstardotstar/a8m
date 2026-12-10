# 11. Sampling and import

Folders, presets, saving and sampling work as on stock. This chapter covers
what changes with zones and machines.

## LOAD, SAMPLE and WAVES

Three buttons or pages bring files from the card:

- **LOAD** loads folders and presets, and imports presets or channels from
  another folder, as on stock.
- **SAMPLE** opens the sample browser: it puts a WAV file from anywhere on
  the card into the selected channel or zone.
- **WAVES** is the wave list of a channel's WAVE machine (see
  [Wave machines](04-wave-machines.md)). SAMPLE opens it when the selected
  zone is a WAVE zone.

## The SAMPLE browser

![The SAMPLE browser (IMPORT) at the top of the card](img/11-sample-browser.png)

Press SAMPLE to open the IMPORT browser. It opens in the folder you last
browsed; the title shows the position as n/N and the target channel. Turn DATA 1 to move; after a short pause the
highlighted file is placed in the target so you can hear it (with
AUTO-AUDITION on, it plays). Click a folder to open it; `../` goes up.

- **Click a file** to open a menu: IMPORT places the file in the target and
  closes the browser; LOAD AND ADVANCE places it and moves the target on.
- **Double-click a file** to load and advance at once.

Advancing moves to the next sample zone when you started from the ZONES
page, or to the next channel (skipping a Stereo/Right channel) otherwise.
After the last target the browser says NO MORE TARGETS.

Files from other folders are copied into the preset's folder when you
import them, as on stock.

### Which zone is the target

With zones and machines, the target depends on where you press SAMPLE:

- **On ZONES, on a sample zone**: that zone.
- **On ZONES, on `++`**: a new zone at the end of the list.
- **On ZONES, on a machine zone**: if zone 1 is a sample, that machine zone
  becomes a sample zone with the file you pick; otherwise the channel's
  first sample zone.
- **On other pages**: zone 1 if it is a sample (or the channel is empty),
  otherwise the channel's first sample zone.
- **On a WAVE zone**: SAMPLE opens the WAVES page instead.

A channel whose zones are all machines has no target, and the browser says
SAMPLER CHANNEL ONLY.

**Note:** the sample picker on a zone's row (click DATA 1 on the name, then
SAMPLE) lists only the WAV files in the preset's own folder, not its
subfolders. Use the SAMPLE browser for files elsewhere on the card.

## SAMPLING SETUP

Sampling works as on stock. SAMPLING SETUP adds the input monitor's level
and sends (see [Mix bus](07-mix-bus.md#input-monitor)).

## Preferences

UTILITY > PREFERENCES has stock's preferences plus A8M's BROWSE PREVIEW and
PRESET LOAD. See [Utilities](12-utilities.md#preferences).
