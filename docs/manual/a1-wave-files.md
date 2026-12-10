# Appendix A1. Wave files

Details behind [Wave machines](04-wave-machines.md): how the WAVE machines
turn WAV files into waves, what the WAVES page's row states mean, and how
the three machines behave.

## How files become waves

Any WAV the sampler reads works. Stereo files are mixed to mono. Each file
is cut into frames, and each frame becomes one wave:

1. A file with a `clm ` chunk (the wavetable format of several software
   synths) is cut at the frame size the chunk gives.
2. Otherwise, a file of up to 2048 points is one frame. Single-cycle
   waveform packs work as they are, whatever their cycle length.
3. Otherwise, the file is cut into frames of 2048 points.

When a file gives more frames than there are free slots, A8M takes frames
spread evenly across the whole file, first and last included.

DP-WAVE resamples each frame to 512 points without filtering, normalises
its peak, and plays it so that a single cycle sounds at the note played.
DP-DDRW and DP-DENS build band-limited copies of each frame for each
octave. Both remove any DC offset.

Conversion runs in the background and the panel stays responsive. A list of
64 waves takes about a third of a second.

## Row states

| State | Meaning |
|-------|---------|
| ... | Not converted yet |
| OK | Ready. OK x3 means the file gave three waves |
| MISSING | The preset names a file that isn't in the folder |
| BAD WAV | The file can't be read as a WAV, or gives no wave |
| TOO LONG | The file is longer than 1,048,576 points |
| NOMEM | There is no memory left for the list's waves |
| NO SLOT | Earlier files have used every slot; this file gives no wave |
| NO CARD | The file couldn't be read: the card is out, or was pulled during the read |

A MISSING, BAD WAV or TOO LONG file keeps its slot, silent, so the files
after it keep their slot numbers.

## Machine behaviour

- **DP-DDRW's TIME follows the tempo.** The crossfade between waves lasts
  TIME + 1 sixty-fourth notes at the DELAY's tempo (its BPM or the clock it
  follows; 120 BPM until a clock has run). At 120 BPM, TIME 15 is one beat
  and TIME 63 one bar.
- **DP-DENS level.** DP-DENS turns down as more of its oscillators sound,
  so a chord is about as loud as a single note.
- **DP-DENS chorus is mono.** CHRW only trims the chorus level; the
  Monomachine's stereo width is not reproduced.
- **SYNC** on DP-WAVE is OFF, OWN (sync to SFRQ) or CH1 to CH8, which
  follows that channel's playing zone if it is a pitched machine, and
  otherwise falls back to SFRQ.
- **Inverted output.** DP-DDRW and DP-DENS output inverted, as on the
  Monomachine.
- **BR 0 isn't a bypass.** DP-DDRW's bit reduction always runs: at BR 0 it
  is very slight, and it grows with each step.
- **DP-DENS mutes** an extra oscillator that would sound at 20 kHz or above,
  or on the same frequency as the first.
- **A silent voice keeps time.** The TIME crossfade, the WPM sweep and the
  DENS chorus keep running while the voice is silent.
