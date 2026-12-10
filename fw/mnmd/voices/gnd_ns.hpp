#pragma once
// GND-NS: the sound, a module any engine can hold (docs/VOICES.md).
#include <opxy/audio.hpp>
#include "md_dsp.hpp"
#include "mdkit_laws.h"

// White noise in the manner of the Machinedrum's GND-NS, written from scratch
// in fixed point. The control:
//   DEC
// DEC is the level's decay, as GND-SN's: a 0.5 ms tick at 0, 216 ms at 64, 82 s at 127.
// The noise is the Machinedrum's: s(n+1) = s(n) + s(n-1) modulo 2^24 from (0, 1),
// seeded once per voice and not by hit. A Stereo/Right voice (nonzero salt) starts
// further along so a pair's noise decorrelates.
namespace md {
namespace gnd_ns {
struct State {
    i32 level;      // amplitude envelope, Q31
    u32 previous, current;  // two terms, each a multiple of 256: the 24-bit sum's low bits are Q31
    u32 seeded;
    u32 fresh;      // a note has started and render has not yet run
};
namespace {
using md::multiply;

enum { DEC };

// The level: the Machinedrum's -19 dB RMS, 2 dB up as the TRX machines are.
const i32 level = 0x1e523b24;
// The first terms grow from 1, so the Machinedrum's first hit after assignment fades
// in and is near silent at short DEC. Seeding skips this many terms: the smallest
// for which a DEC 0 first hit is within 0.5 dB of later hits' mean energy.
const unsigned warmup = 31;
}

inline void trigger(State& voice, Common&) {
    voice.fresh = 1;
}
inline void reset(State& voice, Common& shared, u32 owner) {
    voice.level = 0;
    if (!voice.seeded) {
        voice.seeded = 1;
        voice.previous = 0;
        voice.current = 256;
        // owner is the salt here: seeding runs in init, before any hit counts.
        const unsigned skip = warmup + (owner ? 64 + owner % 4001 : 0);
        for (unsigned i = 0; i != skip; ++i) {
            const u32 next = voice.previous + voice.current;
            voice.previous = voice.current;
            voice.current = next;
        }
    }
    trigger(voice, shared);
    voice.fresh = 0;
}

inline void render(State& voice, Common&, opxy::Output output, const i32* parameters, opxy::Pitch) {
    const i32 decay_step =
        static_cast<i32>(mdkit_law_decay[4 * (static_cast<u32>(md::positive(parameters[DEC])) >> 24)] << 8);
    if (voice.fresh) {
        voice.level = 0x7ffcb900;
        voice.fresh = 0;
    }
    for (unsigned i = 0; i != opxy::block_frames; ++i) {
        const u32 next = voice.previous + voice.current;
        voice.previous = voice.current;
        voice.current = next;
        output[i] = md::finish(multiply(static_cast<i32>(next), multiply(voice.level, level)));
        voice.level = multiply(voice.level, decay_step);
    }
}
}
}
