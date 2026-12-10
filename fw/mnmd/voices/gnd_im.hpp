#pragma once
// GND-IM: the sound, a module any engine can hold (docs/VOICES.md).
#include <opxy/audio.hpp>
#include "md_dsp.hpp"

// An impulse in the manner of the Machinedrum's GND-IM, written from scratch in
// fixed point. The controls:
//   UP    UVAL  DOWN  DVAL
// Two steps, then zero: the first lasts UP's length at UVAL's depth, the second
// DOWN's at DVAL's. A length is its control in samples to 64,
// then 64 + (v - 64)^2 (exact at every step measured): 92 ms at 127, so UP 127 is
// heard as a second hit where the step ends. A depth goes as its control squared.
// The four controls are copied at the hit's first render and the hit plays from
// the copies. The Machinedrum's output is AC-coupled, so a 10 Hz high-pass stands in
// for it: each falling edge swings negative by nearly the step's height and a long
// step droops (to about 0.3 % by the end of UP 127). It runs on across hits and is cleared only when the machine is set up.
namespace md {
namespace gnd_im {
struct State {
    u32 count;      // samples since the hit
    u32 up, down;   // the captured step ends, in samples
    i32 first, second; // the captured step levels
    i32 last, high; // the DC blocker's input a sample ago and its output
    u32 fresh;      // a note has started and render has not yet run
};
namespace {
using md::multiply;

enum { UP, UVAL, DOWN, DVAL };

// A 10 Hz DC blocker's pole, e^(-2 pi 10 / 44100), Q31.
const i32 blocker = 0x7fd158c5;
// The depth at 127: the Machinedrum's 0.2615, 2 dB up as the TRX machines are.
const i32 depth = 0x2a238536;

// A length control as samples, 0 .. 4033.
inline u32 samples(i32 control) {
    const u32 v = static_cast<u32>(md::positive(control)) >> 24;
    return v <= 64 ? v : 64 + (v - 64) * (v - 64);
}
}

// A hit is in progress from its trigger until its second step has been rendered; the
// engine keeps the voice awake through a silent first step.
inline int busy(const State& voice) {
    return voice.fresh || voice.count < voice.down;
}

inline void trigger(State& voice, Common&) {
    voice.fresh = 1;
}
inline void reset(State& voice, Common& shared, u32) {
    voice.count = 0xffffffffu;
    voice.up = voice.down = voice.first = voice.second = 0;
    trigger(voice, shared);
    voice.fresh = 0;
}

inline void render(State& voice, Common&, opxy::Output output, const i32* parameters, opxy::Pitch) {
    if (voice.fresh) {
        voice.count = 0;
        voice.up = samples(parameters[UP]);
        voice.down = voice.up + samples(parameters[DOWN]);
        voice.first = multiply(md::squared(parameters[UVAL]), depth);
        voice.second = multiply(md::squared(parameters[DVAL]), depth);
        voice.fresh = 0;
    }
    for (unsigned i = 0; i != opxy::block_frames; ++i) {
        const i32 x = voice.count < voice.up ? voice.first : voice.count < voice.down ? voice.second : 0;
        if (voice.count < voice.down) ++voice.count;
        voice.high = multiply(voice.high + x - voice.last, blocker);
        voice.last = x;
        output[i] = md::finish(voice.high);
    }
}
}
}
