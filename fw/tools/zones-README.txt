A8M ZONES: zones as sources, every setting in one folder.

The grid presets (1-36) carry three four-zone lists on channels 1-3; every
source sustains while a gate is held:
  1  four samples:  Sine, Pad, Sine +7 semitones (zone offset), Pad -6 dB
                    (Sine plays four octaves up so it is a tone; Sine.wav is one
                    cycle. Pad.wav is generated: a looped 110 Hz drone. LoopMode on)
  2  four machines: SW-SAW, SW-PULSE, SW-ENS, GND-SIN
  3  mixed:         Sine, SW-SAW, Pad, SW-ENS
Routes from CV B besides the pitch: channels 1 and 3 pan; channel 2 SW-SAW UNIW,
SW-PULSE PW and SW-ENS CHRL; channel 3 SW-SAW UNIW and SW-ENS CHRL. So HOLD PITCH
(PIT) lets the timbre and pan follow CV B and HOLD ALL freezes them at the gate
(pan is per channel: it takes the latest gate's value, moving every ringing note).
Channels 4-8 are empty. Zones are spread over +-5 V (+2.50 / 0.00 / -2.50 /
-5.00) unless a preset says otherwise.

The step, width, range, RANDOM BY LINEAR and range-variant presets (37-47, 59,
67-70) use channel 1 alone with the mixed list (channel 3 above): Sine, SW-SAW,
Pad, SW-ENS, four sources you can tell apart by ear. CV A selects the zone and
nothing else is routed. Their ZONE SETUP rows can all be changed live.

Patch
  gates 1-3     fire channels 1-3 (ZONE SETUP rules: a gate fires what the CV
                points at; nothing fires from CV alone)
  CV A          zone select on channels 1-3: mult it to inputs 1A, 2A and 3A
                (the relative source reads the channel's own A; GATE RISE reads
                it at the gate, CONTINUOUS live); RANDOM and ADVANCE ignore it
  CV B          pitch (0.50) and the routes above on the grid presets (mult it
                to 1B, 2B and 3B); the filter cutoff on 71; the EQ and filter
                of 61; the pitch of the chord on 50
  CV C          the XFADE width on 44: input 1C; nothing else
Use a slow LFO or a stepped sequence on A and a different one on B. Hold a
gate (do not retrigger) for the CONTINUOUS, XFADE, WIDTH and RANGE sweeps.

ZONES page marker
  The yellow tick on the voltage bar is the zone voltage: the CV for GATE RISE
  and CONTINUOUS, the virtual voltage for RANDOM and ADVANCE. It lands inside
  a zone, or between two zone centres while XFADE blends them.

ZONE SETUP summary line (bottom of ZONES, SELECT CV/STEP/BY HOLD MIX)
  GATE / CONT / RAND / ADV     SELECT
  CV A, CV B ...               the zone CV (GATE, CONT); INDEX, LINEAR (RAND's BY);
                               INDEX or +1.25 (ADV's STEP, LINEAR shows its step)
  NONE / PITCH / ALL           HOLD
  ONE / XFADE / ALL            MIX
  The CV / STEP / BY token drops when the line would not fit.

Presets (name = SEL HOLD MIX; names are at most 12 characters)

Grid: SELECT x HOLD x MIX, 36 presets, SEL-major (GAT, CON, RND, ADV), then HOLD
(NON, PIT, ALL), then MIX (ONE, XFD, ALL). The first, GAT NON ONE, is stock's
behaviour on these zones.
  1 GAT NON ONE  GATE RISE, HOLD NONE, MIX ONE
  2 GAT NON XFD  GATE RISE, HOLD NONE, MIX XFADE
  3 GAT NON ALL  GATE RISE, HOLD NONE, MIX ALL
  4 GAT PIT ONE  GATE RISE, HOLD PITCH, MIX ONE
  5 GAT PIT XFD  GATE RISE, HOLD PITCH, MIX XFADE
  6 GAT PIT ALL  GATE RISE, HOLD PITCH, MIX ALL
  7 GAT ALL ONE  GATE RISE, HOLD ALL, MIX ONE
  8 GAT ALL XFD  GATE RISE, HOLD ALL, MIX XFADE
  9 GAT ALL ALL  GATE RISE, HOLD ALL, MIX ALL
 10 CON NON ONE  CONTINUOUS, HOLD NONE, MIX ONE
 11 CON NON XFD  CONTINUOUS, HOLD NONE, MIX XFADE
 12 CON NON ALL  CONTINUOUS, HOLD NONE, MIX ALL
 13 CON PIT ONE  CONTINUOUS, HOLD PITCH, MIX ONE
 14 CON PIT XFD  CONTINUOUS, HOLD PITCH, MIX XFADE
 15 CON PIT ALL  CONTINUOUS, HOLD PITCH, MIX ALL
 16 CON ALL ONE  CONTINUOUS, HOLD ALL, MIX ONE
 17 CON ALL XFD  CONTINUOUS, HOLD ALL, MIX XFADE
 18 CON ALL ALL  CONTINUOUS, HOLD ALL, MIX ALL
 19 RND NON ONE  RANDOM BY INDEX, HOLD NONE, MIX ONE
 20 RND NON XFD  RANDOM BY INDEX, HOLD NONE, MIX XFADE
 21 RND NON ALL  RANDOM BY INDEX, HOLD NONE, MIX ALL
 22 RND PIT ONE  RANDOM BY INDEX, HOLD PITCH, MIX ONE
 23 RND PIT XFD  RANDOM BY INDEX, HOLD PITCH, MIX XFADE
 24 RND PIT ALL  RANDOM BY INDEX, HOLD PITCH, MIX ALL
 25 RND ALL ONE  RANDOM BY INDEX, HOLD ALL, MIX ONE
 26 RND ALL XFD  RANDOM BY INDEX, HOLD ALL, MIX XFADE
 27 RND ALL ALL  RANDOM BY INDEX, HOLD ALL, MIX ALL
 28 ADV NON ONE  ADVANCE STEP INDEX, HOLD NONE, MIX ONE
 29 ADV NON XFD  ADVANCE STEP INDEX, HOLD NONE, MIX XFADE
 30 ADV NON ALL  ADVANCE STEP INDEX, HOLD NONE, MIX ALL
 31 ADV PIT ONE  ADVANCE STEP INDEX, HOLD PITCH, MIX ONE
 32 ADV PIT XFD  ADVANCE STEP INDEX, HOLD PITCH, MIX XFADE
 33 ADV PIT ALL  ADVANCE STEP INDEX, HOLD PITCH, MIX ALL
 34 ADV ALL ONE  ADVANCE STEP INDEX, HOLD ALL, MIX ONE
 35 ADV ALL XFD  ADVANCE STEP INDEX, HOLD ALL, MIX XFADE
 36 ADV ALL ALL  ADVANCE STEP INDEX, HOLD ALL, MIX ALL

Step, width and range (channel 1, the mixed list)
 37 ADV STP+1.25  ADVANCE, STEP +1.25 V (half steps on four even zones, 2.50 V
                  between centres), MIX XFADE: every other gate blends two
                  zones; MIX ONE plays each zone twice
 38 ADV STP-2.5   STEP -2.50 V: ADVANCE walks backwards (1, 4, 3, 2)
 39 ADV STP+5.0   STEP +5.00 V: two zones a gate, so ADVANCE skips (1, 3, 1, 3)
 40 ADV UNEV+2.5  STEP LINEAR +2.50 V (span / zones) on uneven zones (SPLIT,
                  widths 2.0 / 0.5 / 4.5 / 3.0 V): steps 2.50 V from zone 1's centre,
                  so the narrow zone 2 is jumped over: 1, 3, 3, 4 (STEP INDEX
                  plays 1, 2, 3, 4)
 41 XFD WID 0     CONTINUOUS + XFADE, WIDTH 0 % (the same as MIX ONE)
 42 XFD WID 60    WIDTH 60 %: each zone stays pure longer
 43 XFD WID 100   WIDTH 100 %: blend across the whole gap
 44 XFD WID CV    WIDTH 50 % with CV C (0C) on the WIDTH row: -2.5 V narrows
                  it to 0 %, +2.5 V widens it to 100 %
 45 RNG +-5V      CONTINUOUS, RANGE +-5 V
 46 RNG 0-5V      RANGE 0..5 V: zones over the positive half (+3.75 / +2.50 /
                  +1.25 / -5.00; the last also takes everything negative)
 47 RNG SPLIT     RANGE SPLIT with placed boundaries 0.00 / -2.50 / -3.75 / -5.00

Sources
 48 KIT ALL       channel 1: eight TRX zones (BD SD CP RS CB CH OH CY), GATE RISE,
                  MIX ALL: a drum kit; CV A picks the drum
 49 MORPH XFADE   channel 1: Sine (looped), SW-SAW, Sine +7 st, SW-ENS, CONTINUOUS +
                  XFADE 100 %: sweep CV A to morph between sources; release
                  1.5 s
 50 CHORD ADV     channel 1: four SW-SAW zones at 0 / +4 / +7 / +12 semitones,
                  ADVANCE STEP LINEAR +2.50 V, HOLD PITCH, MIX ALL, 1-SHOT: each gate adds
                  the next chord note at its held pitch; the notes drone until
                  the cycle restarts zone 1
 51 STEREO ZONES  1+2 Stereo/Right pair with the mixed list, hard left and right;
                  the right's zones mirror the master's with offsets Pitch
                  +7.00 (a fifth up), Level -6.0, Control 1 +10. 3+4 a sample
                  pair on 160-09 L/R, two zones each (the second an octave
                  up), the right zones its own

Stock-form (only stock keys; 56 is the legacy A8M form)
 52 STK GATE      channels 1-3: four sample zones on even boundaries (Pad,
                  Click, Pad, Click), GATE RISE
 53 STK CONT      CONTINUOUS
 54 STK RANDOM    RANDOM on stock's halved boundaries (0.00 / -2.50 / -3.75 / -5.00)
 55 STK ADVANCE   ADVANCE on the halved boundaries
 56 STK MACHINE   channel-level machines in the legacy `Machine :` form (TRX-BD,
                  PI-SD, SW-SAW, an EFM-BD pair with a +3.00 right pitch);
                  stock firmware ignores them (silent); compare with the
                  previous A8M build. This build re-saves them as machine zones
 57 STK PAIR      stereo sample pairs, stock keys only; 3+4 ADVANCE on two zones

Overload and edge
 58 KIT 8X8 ALL   channels 1-4, 5 and 7 an eight-zone TRX kit, ADVANCE STEP INDEX,
                  MIX ALL, 1-SHOT; 6 and 8 are the Right halves of 5 and 7 (gates
                  1-5 and 7 drive all eight): each gate starts the next zone while
                  the others ring, so up to 64 instances sound with no CV (the
                  guard case: STOLEN rises, OVERLD stays 0)
 59 RND LINEAR    channel 1: the mixed list on a skewed SPLIT layout (zone 1 is
                  7.5 V of the 10, zones 2-4 are 1.25 / 0.75 / 0.50 V), RANDOM
                  BY LINEAR, MIX ONE: zone 1 plays about three gates in four;
                  BY INDEX plays the four equally
 60 S&H PITCH     a CV sample-and-hold at the gate: channel 1 one Sine zone
                  (looping), channel 2 one SW-SAW zone; HOLD PITCH, pitch CV
                  on 0A (own channel's A input)
 61 S&H ALL       HOLD ALL on two SW-SAW channels: channel 1 a resonant 2 kHz
                  low pass whose cutoff follows CV B (one octave a volt), channel 2
                  an EQ bell (+12 dB) whose frequency follows CV B (one octave
                  a volt); both are held at the gate

More zone setups
 62 ALL ROUTES    ADVANCE, MIX ALL on four SW machine zones with per-zone routes
                  (UNIW, PW, CHRL, UNIX from CV B), a channel filter cutoff
                  route on CV B, and on channel 1 an EQ mid gain route. Channel
                  1 HOLD ALL, channel 2 HOLD PITCH, channel 3 HOLD NONE: the same
                  gates and CV B sound different on each
 63 STEREO MIXED  1+2 Stereo/Right, hard left and right: master [Sine, SW-SAW,
                  Pad, SW-ENS]; the right mirrors zones 1, 3 and 4, owns zone 2
                  (SW-PULSE) and a fifth zone (GND-SIN), so it is longer than
                  its master. Its own boundary (zone 4) is -3.00 V; no offsets
 64 ZOVR ONE      zone EQ / FILTER overrides, MIX ONE: channel 1 has four SW-SAW
                  zones at one pitch, so only the override tells them apart:
                  zone 1 plain, zone 2 a 200 Hz low pass, zone 3 a 2 kHz high
                  pass, zone 4 a +18 dB bell at 800 Hz. The overrides sound
 65 ZOVR XFD      the same in XFADE: the overrides are ignored (channel EQ and
                  filter, both off, apply); the EQ and FILTER pages show
                  OVR: MIX ONE ONLY
 66 ZOVR ALL      the same in MIX ALL: ignored
 67 GAT RNG 0-5   GATE RISE with RANGE 0..5 V
 68 GAT RNG SPL   GATE RISE with RANGE SPLIT (0.00 / -2.50 / -3.75 / -5.00)
 69 ADV RNG 0-5   ADVANCE, STEP +1.25 V over RANGE 0..5 V: the walk wraps in 5 V
                  (1, 2, 3, 4; over +-5 V it is 1, 1, 2, 2, 3, 3, 4, 4)
 70 RND RNG SPL   RANDOM BY LINEAR over RANGE SPLIT (wide zone 1 plays most often)
 71 HOLD LAB      channel 1: one SW-SAW zone, pitch on CV A (1.00), a resonant
                  2 kHz low pass whose cutoff follows CV B (one octave a volt),
                  GATE RISE, HOLD NONE (switch it on the panel)
 72 GRAIN MIX     channel 1: Pad (sample) and SW-SAW, GATE RISE, MIX ALL,
                  release 2 s, GRAIN on (detune 700 cents, spray 100 ms): the
                  pad is granulated, the saw is not

What to listen for
  Grid     GAT NON ONE is the stock sound; every other row changes what the
           gate plays: XFD blends two zones across the gap (one envelope), ALL
           sounds the zones together, PIT freezes the pitch CV at the gate,
           ALL also freezes every other CV. RND picks a zone per gate, ADV
           walks them in order.
  Step     the marker moves by the step, not by zone, on 37-40; 39 skips.
  Width    0 sounds like one zone at a time, 100 blends the whole gap.
  Range    the same CV sweep lands on different zones.
  Kit      each CV level plays one drum; ALL lets earlier drums ring.
  Stock    52-57 must sound the same on the previous firmware (ADVANCE starts
           at zone 1 after a load).
