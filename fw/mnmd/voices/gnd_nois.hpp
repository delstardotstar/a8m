#pragma once
// GND-NOIS: the sound, a module any engine can hold (docs/VOICES.md):
//   ST    RED   STON  -     /  -     RES   -     TUNE
// The Monomachine's raw machine: one continuous noise stream (a trigger does
// nothing), the same on every key. RED fades white (at a quarter) into pink
// at 64, then pink into brown at 127. Pink is a third-order filter, -3 dB an
// octave from 30 Hz to 10 kHz, shelving flat below 15 Hz and above 14 kHz;
// brown is W / 64 into an integrator leaking at 0.7 Hz. Unlike the
// original's, the brown part passes a 10 Hz high-pass: its slow wander would
// otherwise thump through the envelope. ST raises the level by sqrt(1 + s^2),
// s = ST / 128 (the original's left output: +3 dB at 127), whatever STON is.
// RES, this machine's own, fades in a band-pass at the played note (TUNE
// moves it +-2 semitones) whose Q rises to 24, its level held near the
// noise's; at 0 it is out of the path.
#include <opxy/audio.hpp>
#include "md_dsp.hpp"

namespace md {
namespace gnd_nois {
struct State {
    u32 seed;
    i32 pink[3];   // the pink filter's one-poles
    i32 brown;     // the leaky integrator
    i32 last;      // its output a sample ago
    i32 high;      // the high-pass after it
    i32 svf[2];    // RES's filter: a Chamberlin filter's low and band
};
namespace {
enum { ST, RED, STON, RES = 5, TUNE = 7 };
// Pink: d W + sum g_k LP_k(W), LP_k one-poles with unity gain at DC at 34,
// 423 and 4261 Hz (1 - p, Q31), g in Q29.
const i32 pink_pole[3] = {0x009ef498, 0x077eab36, 0x3a408684};
const i32 pink_gain[3] = {0x643aa757, 0x1396433a, 0x07324e5b};
const i32 pink_direct = 0x00e9f914;
const i32 brown_leak = 214791;          // 1.0002e-4, Q31
const i32 high_pole = 0x7fd158c5;       // e^(-2 pi 10 / 44100), Q31
const i32 brown_most = 0x40000000;      // 4, Q28: an overflow guard; the integrator stays far inside it
// ST: sqrt(1 + s^2) at ST 0, 16, ..., 127 (Q30).
const i32 st_gain[9] = {0x40000000, 0x407d86e6, 0x41f08210, 0x444952d2, 0x47715637,
                        0x4b4e8347, 0x4fc68b5e, 0x54c0f328, 0x5a28248f};
const i32 tune_centre = 1082196480;     // 64/127 in Q31; TUNE +-2 semitones, as GND-SIN's
// RES at 0, 16, ..., 112, 127: half the damping, 1 / 2Q (Q31), Q from 0.71
// to 24 evenly in octaves. A filter without feedback, so it rings but never
// oscillates on its own.
const i32 damping_of[9] = {0x5a82799a, 0x3a420029, 0x257f9af6, 0x1822eb9c, 0x0f89260a, 0x09fff287, 0x066fbef8, 0x04249842, 0x02aaaaab};
const i32 sqrt_q_of[9] = {0x0d744fcd, 0x10c51e3e, 0x14e71a1c, 0x1a0dcffa, 0x20798088, 0x287a4209, 0x3273e745, 0x3ee2dcb1, 0x4e62384b};   // Q28
// The band's gain at Q 1 holding the noise's level (Q26, capped at 32), for
// each C from C0 to C8 (rows) and RED 0, 16, ..., 127.
const i32 res_level[9][9] = {
    {0x75447a2f, 0x1de891fb, 0x1198f56f, 0xd7e97bd, 0xbc07dee, 0x9d3f054, 0x83b450d, 0x74a6482, 0x6eb2816},
    {0x52f7a43f, 0x19d7ff9f, 0xf80b74e, 0xbf6894c, 0xa731b90, 0x982ad99, 0x8aeb328, 0x83b286c, 0x82f1cfa},
    {0x3abc2ecb, 0x17e6105d, 0xef54821, 0xbb6cf86, 0xa4e7125, 0x9f60024, 0x9cfef7b, 0xa05db8c, 0xa930a05},
    {0x29a109f7, 0x15c77bf9, 0xe980a0c, 0xbbc3267, 0xa76f6b3, 0xaa85adc, 0xb4f600a, 0xc94a38c, 0xe4a3242},
    {0x1d9303ee, 0x12d7574c, 0xda96d00, 0xb5e1b49, 0xa51d8d2, 0xafce190, 0xc8c8252, 0xf82384b, 0x13b23e23},
    {0x151c11a0, 0xfee5300, 0xcaa16c3, 0xb0544b7, 0xa3f3a8e, 0xb3b6fb3, 0xd8d5a38, 0x12891a5a, 0x1b5a7455},
    {0xf364900, 0xd287b6c, 0xba407b8, 0xacfa181, 0xa723195, 0xbafdd9a, 0xeae6381, 0x15e3a5a0, 0x2626988a},
    {0xb2d26b8, 0xa97e340, 0xa523619, 0xa57d86f, 0xa88cd55, 0xbfda60d, 0xf9860b0, 0x193e8d11, 0x357beca7},
    {0x88acf53, 0x8a690e3, 0x924c35f, 0x9eaa389, 0xac4e98a, 0xc6b2261, 0x109821ed, 0x1cda43e3, 0x4c1c2985},
};
const i32 hp_most = 0x30000000;         // the filter's half coefficient, capped near 5.4 kHz
// The Chamberlin filter's peak sits sharp by about 0.26 F d of its frequency;
// taking 1.04 hp^2 damping off its coefficient keeps it within 2 cents.
const i32 fix = 0x428f5c29;
const i32 middle_c_log2 = 1612525;      // log2_q16(md::kit::middle_c)

// A control's 0..127 value back from its Q31 word.
inline i32 value(i32 parameter) {
    return static_cast<i32>((static_cast<unsigned long long>(md::positive(parameter)) * 127u + (1u << 30)) >> 31);
}

// log2 of a phase increment, Q16, within 0.01 of an octave: the leading bit,
// then the mantissa m's log as m + 0.3466 m (1 - m).
inline i32 log2_q16(u32 increment) {
    if (!increment) return 0;
    u32 top = 31;
    while (!(increment >> top)) --top;
    const u32 m = (top >= 16 ? increment >> (top - 16) : increment << (16 - top)) & 0xffffu;
    const u32 bend = (m * (65536u - m)) >> 16;
    return static_cast<i32>((top << 16) + m + ((bend * 22714u) >> 16));
}
}

inline void trigger(State&, Common&) {}
inline void reset(State& voice, Common&, u32 owner) {
    voice.seed = 0x2545f491u * (owner + 1);
    voice.pink[0] = voice.pink[1] = voice.pink[2] = 0;
    voice.brown = voice.last = voice.high = 0;
    voice.svf[0] = voice.svf[1] = 0;
}

namespace {
// The block's samples, with the state on locals; W is Q28 (+-1). A nonzero
// seed never returns to 0, so md::noise's check is needed only before the
// first draw.
__attribute__((noinline)) inline void samples(opxy::Output output, State& voice, i32 white, i32 pink, i32 brown,
                                              i32 level) {
    u32 seed = voice.seed ? voice.seed : 0x9e3779b9u;
    i32 p0 = voice.pink[0], p1 = voice.pink[1], p2 = voice.pink[2];
    i32 b = voice.brown, last = voice.last, high = voice.high;
    for (unsigned i = 0; i != opxy::block_frames; ++i) {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        const i32 w = static_cast<i32>(seed >> 3) - 0x10000000;   // md::noise_eighth
        p0 += md::multiply(w - p0, pink_pole[0]);
        p1 += md::multiply(w - p1, pink_pole[1]);
        p2 += md::multiply(w - p2, pink_pole[2]);
        const i32 pk = (md::multiply(w, pink_direct) + md::multiply(p0, pink_gain[0]) + md::multiply(p1, pink_gain[1]) +
                        md::multiply(p2, pink_gain[2])) * 4;
        high = md::multiply(high + b - last, high_pole);
        last = b;
        b += (w >> 6) - md::multiply(b, brown_leak);
        b = md::clamp(b, -brown_most, brown_most);
        const i32 mixed = md::multiply(w, white) + md::multiply(pk, pink) + md::multiply(high, brown);
        output[i] = md::multiply(mixed, level) * 4;
    }
    voice.seed = seed;
    voice.pink[0] = p0; voice.pink[1] = p1; voice.pink[2] = p2;
    voice.brown = b; voice.last = last; voice.high = high;
}

// RES: the band at unity peak gain times `gain` (Q26), faded in by `wet` (Q31).
__attribute__((noinline)) inline void resonate(opxy::Output output, State& voice, i32 hp, i32 damping, i32 wet,
                                               i32 gain) {
    i32 low = voice.svf[0], band = voice.svf[1];
    for (unsigned i = 0; i != opxy::block_frames; ++i) {
        const i32 in = output[i];
        low += md::multiply(hp, band) * 2;
        const i32 high = in - low - md::multiply(damping, band) * 2;
        band += md::multiply(hp, high) * 2;
        const i32 peak = md::gain(md::multiply(md::multiply(band, damping) * 2, gain), 5);
        output[i] = md::finish(in + md::multiply(peak - in, wet));
    }
    voice.svf[0] = low; voice.svf[1] = band;
}
}

inline void render(State& voice, Common&, opxy::Output output, const i32* p, opxy::Pitch pitch) {
    // RED, r = v / 128: (1 - 2r) W / 4 + 2r P below 64, (2 - 2r) P + (2r - 1) B
    // from 64 (Q31 halved).
    const i32 red = value(p[RED]);
    i32 white = 0, pink, brown = 0;
    if (red < 64) {
        white = (64 - red) << 22;
        pink = red << 24;
    } else {
        pink = (128 - red) << 24;
        brown = (red - 64) << 24;
    }
    samples(output, voice, white, pink, brown, md::table9(st_gain, p[ST]));
    const i32 res = md::positive(p[RES]);
    if (!res) return;
    const u32 note = md::transpose(pitch[0], md::multiply(p[TUNE] - tune_centre, 21675));
    const i32 damping = md::table9(damping_of, res);
    // sin(pi fc / fs) ~ x - x^3 / 6 for x = pi fc / fs, less the fix for its peak.
    i32 hp = md::clamp(md::multiply(static_cast<i32>(note >> 1), 0x6487ed51), 0, hp_most / 4) * 4;
    hp -= md::multiply(md::multiply(md::multiply(hp, hp), hp), 0x15555555);
    hp -= md::multiply(md::multiply(md::multiply(hp, hp), damping), fix) * 2;
    // The band's level: by the key (C0 .. C8) and RED, then sqrt(Q) for its narrowing.
    const u32 key = static_cast<u32>(md::clamp(log2_q16(note) - middle_c_log2 + 4 * md::octave, 0, 8 * md::octave - 1));
    const i32 a = md::table9(res_level[key >> 16], p[RED]), b = md::table9(res_level[(key >> 16) + 1], p[RED]);
    const i32 level = a + md::multiply(b - a, static_cast<i32>((key & 0xffffu) << 15));
    const i32 gain = md::gain(md::multiply(level, md::table9(sqrt_q_of, res)), 3);
    const i32 wet = res >= 0x10000000 ? md::one : res << 3;   // in fully by 16
    resonate(output, voice, hp, damping, wet, gain);
}
}
}
