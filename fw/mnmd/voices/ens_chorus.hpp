#pragma once
// SW-ENS's and DP-DENS's chorus: the Monomachine's ENS/DENS stage as its
// OS 1.32B code computes it (static decode, not yet oracle-confirmed), folded
// to mono: the stage runs with L = R = the voice sample and the centre pan
// gain 0x5a7917 (0.707), and the output is the mean of its two sides. Words
// are the Q31 sample >> 8 (SW-ENS) or floor(sample x 2^22) (DP-DENS).
// - Setup happens at the first trigger after the machine is set; later notes
//   keep the LFO phase, smoother, counter and line. The line is cleared at
//   init (the Monomachine's never is; the mute hides it).
// - Blocks are 16 samples, in this order: wet gate, CHRL smoother, gains,
//   LFO, taps, line write, mix.
// - Wet mute: the wet is zero for the first 64 blocks (one lap of the line)
//   after setup.
// - CHRL: a dry/wet crossfade through a one-pole smoother (0.95 a block),
//   one block late: dry = 1 - y, wet = y x pan x gate. CHRL 0 is not bit
//   transparent (a positive word loses one LSB).
// - CHRW: the cross-feed u = 1 - CHRW/256 between the two taps. In mono the
//   wet sums to G y (1 + u)/2 (A + B), so CHRW only trims the wet level
//   (1.0 at 0, 0.752 at 127); the stereo width is lost.
// - LFO: an integer sine/cosine pair (coefficient 0xef a sample, 5.0 s,
//   220,532 samples) from sine = -1, cosine = 0; it runs every block once set
//   up, on silence too.
// - Taps: two linear-interpolated reads of a 1024-word line, 400 - 340 x LFO
//   samples behind the write (60 to 740). Only the dry input is written.
#include "md_dsp.hpp"

namespace md {
namespace chorus {
typedef long long i64;
const unsigned length = 1024, step = 16;
const i32 pan_gain = 0x5a7917;

struct Line {
    i32 ring[length];
    i32 sine, cosine, smooth;
    u32 count, at;
    bool armed;
};

inline i32 word_of(i64 acc) {
    const i64 w = acc >> 24;
    return w > 0x7fffff ? 0x7fffff : w < -0x800000 ? -0x800000 : static_cast<i32>(w);
}
inline i32 product(i32 x, i32 y) { return static_cast<i32>((static_cast<i64>(x) * y) >> 23); }
inline i32 saturate(i64 x) { return x > 0x7fffff ? 0x7fffff : x < -0x800000 ? -0x800000 : static_cast<i32>(x); }
inline unsigned level_of(i32 q31) { return q31 >= 0x7fffffff ? 127u : q31 <= 0 ? 0u : static_cast<unsigned>(q31) / 16909320u; }

// MM's ring survives a machine change; ours is cleared, which the 64-block mute makes unobservable.
inline void reset(Line& c) {
    for (unsigned i = 0; i < length; ++i) c.ring[i] = 0;
    c.armed = false;
}

// The first trigger after a reset is the stage's setup; later ones change nothing.
inline void trigger(Line& c) {
    if (c.armed) return;
    c.armed = true;
    c.sine = -0x800000;
    c.cosine = 0;
    c.smooth = 0;
    c.count = 0;
    c.at = 0;
}

// x: 16 words in and out (the voice's mono sample; no pan, so L = R = x).
inline void stage(Line& c, i32* x, unsigned chrl, unsigned chrw) {
    const i32 gate = c.count < 64 ? 0 : 0x7fffff;
    if (c.count < 64) ++c.count;
    const i32 before = c.smooth;
    c.smooth = word_of((static_cast<i64>(0x066666) * (static_cast<i32>(chrl) << 16) + static_cast<i64>(0x79999a) * before) << 1);
    const i32 dry = 0x7fffff - before;
    const i32 sp = product(0x7fffff, before);
    const i32 u = static_cast<i32>(((static_cast<i64>(0x7fffff) << 24) - (static_cast<i64>(chrw) << 16 << 23)) >> 24);
    const i32 q = product(before, u);
    const i32 g0 = product(pan_gain, gate), g1 = product(gate, pan_gain);
    const i32 c0 = product(g1, sp), c1 = product(g0, q), c2 = product(g1, q), c3 = product(g0, sp);

    i32 sn[step], cs[step];
    i64 sa = static_cast<i64>(c.sine) << 24, ca = static_cast<i64>(c.cosine) << 24;
    i32 lag = c.sine;
    for (unsigned n = 0; n < step; ++n) {
        cs[n] = word_of(ca);
        ca -= 2 * 0xef * static_cast<i64>(lag);
        sn[n] = word_of(sa);
        sa += 2 * 0xef * static_cast<i64>(cs[n]);
        lag = sn[n];
    }
    c.sine = word_of(sa);
    c.cosine = word_of(ca);

    const unsigned base = (c.at + length - 400) & (length - 1);
    i32 tap[2][step];
    for (unsigned t = 0; t < 2; ++t) {
        const i32* v = t ? cs : sn;
        for (unsigned i = 0; i < step; ++i) {
            const i64 p = 2 * static_cast<i64>(v[i]) * 0x154;
            const i32 n = static_cast<i32>(p >> 24);
            const i32 f = static_cast<i32>(p & 0xffffff);
            const i32 d0 = c.ring[(base + i + n) & (length - 1)], d1 = c.ring[(base + i + n + 1) & (length - 1)];
            tap[t][i] = d0 + static_cast<i32>((static_cast<i64>(d1 - d0) * f) >> 24);
        }
    }
    for (unsigned i = 0; i < step; ++i) c.ring[(c.at + i) & (length - 1)] = x[i];
    c.at = (c.at + step) & (length - 1);
    for (unsigned i = 0; i < step; ++i) {
        const i32 l = saturate((static_cast<i64>(dry) * x[i] + static_cast<i64>(c0) * tap[0][i] + static_cast<i64>(c2) * tap[1][i]) >> 23);
        const i32 r = saturate((static_cast<i64>(dry) * x[i] + static_cast<i64>(c1) * tap[0][i] + static_cast<i64>(c3) * tap[1][i]) >> 23);
        x[i] = (l + r) >> 1;
    }
}

// Q31 voice samples (SW-ENS): the stage works on 24-bit words.
inline void process(Line& c, i32* x, unsigned frames, i32 amount, i32 width) {
    if (!c.armed) return;
    const unsigned chrl = level_of(amount), chrw = level_of(width);
    for (unsigned at = 0; at + step <= frames; at += step) {
        i32 w[step];
        for (unsigned i = 0; i < step; ++i) w[i] = x[at + i] >> 8;
        stage(c, w, chrl, chrw);
        for (unsigned i = 0; i < step; ++i) x[at + i] = static_cast<i32>(static_cast<u32>(w[i]) << 8);
    }
}

// Float voice samples (DP-DENS), 1.0 = 2^22 words.
inline void process(Line& c, float* x, unsigned frames, i32 amount, i32 width) {
    if (!c.armed) return;
    const unsigned chrl = level_of(amount), chrw = level_of(width);
    for (unsigned at = 0; at + step <= frames; at += step) {
        i32 w[step];
        for (unsigned i = 0; i < step; ++i) {
            float f = x[at + i] * 4194304.0f;
            f = f > 8388607.0f ? 8388607.0f : f < -8388608.0f ? -8388608.0f : f;
            i32 n = static_cast<i32>(f);
            if (static_cast<float>(n) > f) --n;
            w[i] = n;
        }
        stage(c, w, chrl, chrw);
        for (unsigned i = 0; i < step; ++i) x[at + i] = static_cast<float>(w[i]) * (1.0f / 4194304.0f);
    }
}

// Asleep: the stage runs on silence.
inline void idle(Line& c, unsigned frames, i32 amount, i32 width) {
    if (!c.armed) return;
    const unsigned chrl = level_of(amount), chrw = level_of(width);
    for (unsigned at = 0; at + step <= frames; at += step) {
        i32 w[step] = {};
        stage(c, w, chrl, chrw);
    }
}
}
}
