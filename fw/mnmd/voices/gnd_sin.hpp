#pragma once
// GND-SIN: the sound, a module any engine can hold (docs/VOICES.md), fitted to
// the Monomachine (reference/fit_mgnd.py). One slot, TUNE, at the page's end:
//   -     -     -     -     /  -     -     -     TUNE
// A pure sine at the played key; TUNE moves it +-2 semitones, as on SuperWave.
#include <opxy/audio.hpp>
#include "md_dsp.hpp"

namespace md {
namespace gnd_sin {
struct State {
    u32 phase;
};
namespace {
enum { TUNE = 7 };
const i32 tune_centre = 1082196480;   // 64/127 in Q31
// The Monomachine's sine peaks at 0.183 of its output; this engine's level is
// twice that, 0.366 of full scale (reference/fit_mgnd.py).
const i32 level = 0x2ed916f2;
}

// The sine runs freely across notes, as the Monomachine's: only a machine
// change starts it at zero.
inline void trigger(State&, Common&) {}
inline void reset(State& voice, Common&, u32) { voice.phase = 0; }

inline void render(State& voice, Common&, opxy::Output output, const i32* p, opxy::Pitch pitch) {
    const u32 increment = md::transpose(pitch[0], md::multiply(p[TUNE] - tune_centre, 21675));
    for (unsigned i = 0; i != opxy::block_frames; ++i) {
        output[i] = md::multiply(md::sine(voice.phase), level);
        voice.phase += increment;
    }
}
}
}
