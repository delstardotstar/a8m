# Assimil8or Machines

Replacement firmware for the Rossum Electro-Music Assimil8or. It keeps the
stock sampler and its preset format, and lets any channel play a DSP voice
(a "machine") instead of a sample. Every channel has up to 8 zones, and each
zone is a sample or a machine. It also carries the Tallent Edition's effects
and adds a few things of its own.

This is an independent project: not made, endorsed or supported by Rossum.
Use it at your own risk.

![ZONES with sample and machine zones](docs/manual/img/08-zones.png)

The full user manual is in [docs/manual](docs/manual/README.md).

## Install

The firmware is one file, `app`.

1. Copy `app` to the root of the front microSD card.
2. On the module (stock firmware): UTILITY > LOAD SOFTWARE, follow the
   screen, then restart when it asks.

Your folders and presets load unchanged. Stock's Load Software installs only
the file named exactly `app`.

### Updating

With A8M installed, use its own UTILITY > LOAD SOFTWARE. Put the new file on
the front card's root as `app` or `app.<anything>` (`app.new`, `app.og`).
DATA 1 steps through them and shows what each is: an A8M version, STOCK and
its version, or UNKNOWN APP. Click DATA 1 on the one you want and choose
INSTALL. The file is written, read back and checked, then the module
restarts by itself. The previous firmware stays on the boot card as
`app.bak`; nothing is written to the front card.

Details, refused files and recovery: [Installing](docs/manual/01-installing.md).

### Going back to stock

Put Rossum's `app` on the front card under another name (`app.og`, say) and
install it from LOAD SOFTWARE like any other file. To come back to A8M,
use stock's Load Software, which installs only `app`, so keep an A8M build
under that name on the card.

## What's different from stock

- [Machines](docs/manual/03-machines.md): six families (TRX, EFM, PI, GND,
  MNM, WAVE) as channel sources; on a machine, LEVEL drives a clipper.
- [Wave machines](docs/manual/04-wave-machines.md): the WAVE family plays
  waves cut from your own WAV files.
- [Zones as sources](docs/manual/08-zones.md): up to 8 zones per channel,
  samples and machines mixed, with a level meter per zone.
- [ZONE SETUP](docs/manual/09-zone-setup.md): RANGE, SELECT, HOLD and MIX
  set how zones are laid out, chosen, held and mixed.
- [Stereo pairs](docs/manual/10-stereo-pairs.md): a Right channel follows
  its master with offsets, and its gate or button fires the pair.
- [Zone EQ and FILTER overrides](docs/manual/06-channel-effects.md#zone-eq-and-filter-overrides)
  and the [channel effects](docs/manual/06-channel-effects.md): EQ, FILTER,
  COMP, SENDS, GRAIN and TIME LOCK on every channel.
- [Mix bus](docs/manual/07-mix-bus.md): REVERB (three units), DELAY, MIX
  COMP and an input monitor.
- [Channel pages](docs/manual/05-channel-pages.md): extra pages behind each
  page button, START DELAY, loading bars on HOME, clean single-cycle loops.
- [Sampling and import](docs/manual/11-sampling-and-import.md): a SAMPLE
  browser, SAMPLING SETUP and folder import (Zone Lock and import gestures
  differ from stock).
- [Installer picker](docs/manual/01-installing.md): LOAD SOFTWARE lists,
  identifies, verifies and installs firmware files.
- [Utilities](docs/manual/12-utilities.md): editable CALIBRATE, AUDIO
  HEALTH with a health log, ABOUT.
- [Signal flow](docs/manual/a2-signal-flow.md): where the audio goes, and
  the overload guard.

The overview is [What's different from stock](docs/manual/02-differences.md).

## Compatibility and known limits

Stock presets play unchanged. A8M saves sample zones as ordinary stock
zones, so stock loads its presets, but machine zones, ZONE SETUP and the
other additions are ignored by stock and lost if the preset is saved there.
Tallent Edition effect settings are read and written back.

There is no MIDI, stock's card utilities (format card, make boot card, load
boot software) are missing, and gate-to-sound latency is about 1.4 ms
(two 32-frame audio blocks, plus the converters' small delay). Everything else:
[Compatibility and known limits](docs/manual/13-compatibility.md).

## If something goes wrong

- **Hang recovery:** if the module freezes, it restarts by itself about 6
  seconds later and shows RECOVERED FROM HANG.
- **Crash screens:** a crash report screen stays up until you power-cycle.
- **Health log:** on UTILITY > AUDIO HEALTH, a click of DATA 1 writes a line
  to `A8M-HEALTH.JSONL` on the front card; overloads and hang recoveries are
  logged automatically.
- **Reporting:** open a GitHub issue with a photo of the crash screen and/or
  the health log.

See [Utilities](docs/manual/12-utilities.md#if-something-goes-wrong).

## Building

Needs the GNU Arm Embedded toolchain (`arm-none-eabi-gcc`), `make` and
Python 3.

    make -C fw            # fw/build/app
    make -C fw DEBUG=1    # fw/build-debug/app, with runtime checks

The version lives in `fw/VERSION`. A clean checkout at tag `v<version>`
builds as that version; anything else adds the commit (`-dev+<hash>`).
`emu/` holds the QEMU machine used to run the firmware on a computer.

## Credits and licenses

The Assimil8or was designed by Dave Rossum and Rossum Electro-Music. Its
hardware, its interface and the way it behaves are their work. A8M
deliberately follows that design so that it feels like an Assimil8or, and it
runs only on their hardware. Thank you to Dave Rossum and the Rossum
Electro-Music team.

A8M is released under the MIT license (`LICENSE`). Vendored code keeps its own license:

- [mdkit](https://github.com/soejrd/mdkit): the TRX, EFM and PI voices
  (CC0, `fw/mdkit`).
- [OP-XY-MNMD](https://github.com/mmockett/OP-XY-MNMD) and its
  [open-xy](https://github.com/etcetc000/open-xy) headers: the GND and MNM
  voices (MIT, `fw/mnmd`).
- [Assimil8or extended firmware](https://github.com/brandon-tallent/assimil8or-extended-firmware)
  (Tallent Edition) by Brandon Tallent: EQ, filter, mix effects, Grain and
  Time Lock DSP (MIT, `fw/tallent`).
- [FatFs](http://elm-chan.org/fsw/ff/) by ChaN (its BSD-style license,
  `fw/fatfs`).

Assimil8or is a trademark of Rossum Electro-Music. No Rossum code is
included.
