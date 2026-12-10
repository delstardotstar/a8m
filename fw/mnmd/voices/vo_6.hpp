#pragma once
// VO-6: the sound, a module any engine can hold (docs/VOICES.md).
#include <opxy/audio.hpp>
#include "md_dsp.hpp"
#include "mdkit.h"
#include "vo_6_tables.hpp"

// MNM VO-6: the Monomachine's formant voice, in fixed point.
// Top row on the encoders, bottom row as their alternates:
//   VOC1  VOC2  V-SW  VOIC
//   CONS  CLEN  CVOL  TUNE
// Glottal pulses (band-limited impulses at the played pitch) and noise, as
// VOIC turns from voiced to whispered, through four resonators in cascade
// (50, 75, 100 and 150 Hz wide, each with the same peak gain wherever it
// sits), a level follower, the vowel's envelope and a fixed output EQ. CONS
// puts one of twenty consonants before the vowel: three envelopes, formant
// offsets, and noise (or the source) through a filter and four parallel
// resonators; CLEN and CVOL are its length and level. With V-SW off the
// consonant plays nearly alone. TUNE is +-2 semitones.
// Controls and envelopes step every 16 frames, as the Monomachine's do. The Monomachine
// leaves the unipolar glottal pulses' DC in; a 10 Hz high-pass of ours takes it out.
namespace md {
namespace vo_6 {
using opxy::i64;
typedef __UINT64_TYPE__ u64;

struct Res {
    i32 y1, y2, a1, g, a1_target, g_target, a1_step, g_step;
    i32 index;             // the word index the table values come from, -1: none
    i32 a1_tab, g_tab;
};
struct Biquad {
    i32 x1, x2, y1, y2;
};
struct Pitch {
    u32 increment;
    u32 whole;             // floor(log2(increment))
    i32 inverse;           // 1 / increment, as a mantissa
    i32 rate;              // the follower's r, Q24
    i32 k;                 // log2 of the follower's K, Q16 octaves
};
struct State {
    u32 phase;
    Pitch cycle;           // the pitch the glottal cycle in progress began at
    i32 tail[32];          // the glottal pulses' kernels, past the last block
    u32 noise[2];
    u32 pulsed;
    Pitch pitch, latched;
    i32 latch_word[4];
    u32 latch_set;
    Res cascade[4];
    Res parallel[4];
    Biquad filter;         // the consonant's input filter
    Biquad eq;
    i64 follow[2];         // the level follower's two trackers (mean square, Q40)
    i32 vowel_gain;        // follower gain x vowel level x switch, at the last block's end
    i32 e_last;
    u32 fresh;
    u32 standin;
    i32 trig_a;            // A at the trigger (-1: not said)
    u32 wait;              // the wait's blocks, 137 x A at the trigger
    u32 played;            // the played pitch and tune the increment comes from
    i32 tuned;
    u32 cons, clen, vsw;
    u32 e_stage, e_count;
    i32 e;
    u32 v_stage, v_count;
    i32 v;
    i32 s, s_count;
    u32 active;
    i32 lfo;
    u32 lfo_stage, lfo_count;
    i32 dc_in, dc_out;     // the output DC blocker's input a sample ago and its output
};
namespace {
using md::multiply;

enum { VOC1, VOC2, VSW, VOIC, CONS, CLEN, CVOL, TUNE };

constexpr i32 q(double x, int bits) { return static_cast<i32>(x * static_cast<double>(1LL << bits) + (x < 0 ? -0.5 : 0.5)); }
constexpr i32 q29(double x) { return q(x, 29); }
constexpr i32 q31(double x) { return x >= 1.0 ? 0x7fffffff : q(x, 31); }
constexpr i32 index_q16(double x) { return q(x, 16); }

// A 10 Hz DC blocker's pole, e^(-2 pi 10 / 44100), Q31.
const i32 blocker = 0x7fd158c5;
const i32 one = md::one;
const i32 high = q31(0.99), low = q31(0.01);
const i32 radius2[4] = {q29(0.99286), q29(0.98937), q29(0.98585), q29(0.97885)};
const i32 two_radius[4] = {q29(1.992843), q29(1.989342), q29(1.985800), q29(1.978740)};
const i32 last_index = 1555;
// Per formant: (1 - r)^2 and 1 - r^2 (Q36), and the peak gain (Q10): its input gain is
// peak x |1 - 2r cos(t) e^-jt + r^2 e^-2jt|, which is hypot((1 - r)^2 cos(t), (1 - r^2) sin(t)).
const i64 narrow[4] = {878964, 1951659, 3464350, 7767301};
const i64 wide[4] = {490657064, 730488038, 972380596, 1453416933};
const i32 peak[4] = {17818, 14592, 12646, 10342};
const u32 word_zero = 376457;   // the phase increment of word index 0, 3.8654 Hz

// Word indices (1556 x word), Q16.
const i32 f1_low = index_q16(730.000512), f1_span = index_q16(230.986644 / 128);
const i32 f2_low = index_q16(898.996116), f2_span = index_q16(311.999784 / 128);
const i32 f3_fixed = index_q16(1197.001236), f3_above_f2 = index_q16(19.999268);
const i32 f4_fixed = index_q16(1259.000056);
const i32 tenth = index_q16(50.00984);

// The output EQ (Q29: b1 b2 a1 a2, with b0 = 1).
const i32 eq_b1 = q29(-1.686400), eq_b2 = q29(0.725550), eq_a1 = q29(1.819500), eq_a2 = q29(-0.861830);

const i32 fade_step = q31(0.00726);
const i32 switch_step = q31(0.018143);
const i32 switch_floor = q31(0.01);
const i32 vowel_full = 0x7fffac00;     // V once it passes 0.99
const i32 switch_on = 0x7ffff800;
const i32 lfo_step = q31(0.02);
const u32 wait_blocks = 137;

// The level follower: gain = K / sqrt(tracked mean square), K = sqrt(r), r = (8389 + whole Hz) / 2^23;
// the gain stops at 2^11.5 (a tracker never counts below 2^-23 of its unit).
const i32 gain_ceiling = 15 * 65536 + 32768;   // log2 of the ceiling plus the 4 octaves of scale in `octaves`
const u32 default_pitch = 9739155;     // the setup's latched pitch, 100 Hz

struct Bq { i32 b0, b1, b2, a1, a2; };
constexpr Bq bq(double b0, double b1, double b2, double a1, double a2) { return {q29(b0), q29(b1), q29(b2), q29(a1), q29(a2)}; }
const Bq filters[] = {
    {0, 0, 0, 0, 0},
    bq(0.177245, 0.354490, 0.177245, -0.508718, 0.217698),    // 1 D
    bq(0.066606, 0, -0.066606, 0.258490, 0.866788),           // 2 F
    bq(0.015166, 0.030331, 0.015166, -1.622674, 0.683337),    // 3 G
    bq(0.047766, 0.095532, 0.047766, -1.293727, 0.484792),    // 4 H
    bq(0.006507, 0.013014, 0.006507, -1.759197, 0.785225),    // 5 K
    bq(0.965592, -1.853310, 0.965592, -1.853310, 0.931184),   // 6 L
    bq(0.933394, -1.847873, 0.933394, -1.847873, 0.866788),   // 7 M
    bq(0.874548, -1.719179, 0.874548, -1.719179, 0.749096),   // 8 N
    bq(0.004604, 0.009208, 0.004604, -1.799096, 0.817513),    // 9 P
    bq(0.600745, -1.201491, 0.600745, -1.035171, 0.367811),   // 10 S
    bq(0.463426, 0, -0.463426, -0.582233, 0.073149),          // 11 SJ, TH
    bq(0.069781, 0.139562, 0.069781, -1.126429, 0.405552),    // 12 T
    bq(0.084539, -0.169078, 0.084539, 1.026109, 0.364265),    // 13 TJ
    bq(0.035810, -0.071620, 0.035810, 1.397955, 0.541195),    // 14 V
    bq(0.950874, -1.901748, 0.950874, -1.899333, 0.904163),   // 15 Z
};

enum { noise_input, source_input, noise_and_source };
enum { source_plain, source_mixed, source_trilled };
enum { until_never, until_vowel, until_finished };

struct Cons {
    i32 attack;
    u32 hold_clen;
    u32 decay_blocks;
    i32 decay;
    i32 release;
    u32 vowel_delay, vowel_delay_clen;
    i32 vowel_attack;
    u32 holds, waits;
    i32 switch_delay;      // blocks; -1: V-SW is ignored
    u32 switch_clen;
    i32 level, level_span;
    u32 filter, input, source, until;
};

// An attack step for a time to 0.99, in ms (0.00726 is 49.5 ms).
constexpr i32 ms(double t) { return q31(0.00726 * 49.5 / t); }

const Cons cons[21] = {
    // attack, hold, decay blocks, decay, release, vowel delay, +clen, vowel attack, holds, waits, switch delay, +clen, level, span, filter, input, source, until
    {ms(99.0), 0, 220, q31(0.0023), q31(0.00036), 0, 0, ms(49.5), 0, 0, -1, 0, 0, 0, 0, noise_input, source_plain, until_never},                                // -
    {ms(1.0), 0, 0, 0, q31(0.00363), 0, 0, ms(19.8), 1, 1, 124, 0, 0, 0, 0, noise_input, source_plain, until_vowel},                                            // B
    {ms(1.0), 0, 24, q31(0.0322), q31(0.00726), 2, 0, ms(19.8), 1, 1, 0, 0, q31(0.010), q31(0.070), 1, noise_input, source_plain, until_never},                 // D
    {ms(49.5), 1, 55, q31(0.0091), q31(0.00363), 192, 1, ms(49.5), 1, 1, 0, 0, q31(0.100), q31(0.900), 2, noise_input, source_plain, until_never},              // F
    {ms(1.0), 0, 24, q31(0.0322), q31(0.00726), 27, 0, ms(19.8), 1, 1, 0, 0, q31(0.050), q31(0.300), 3, noise_input, source_plain, until_vowel},               // G
    {ms(49.5), 1, 55, 0, q31(0.3628), 143, 1, ms(29.7), 1, 0, 0, 0, q31(0.010), q31(0.080), 4, noise_input, source_plain, until_vowel},                         // H
    {ms(49.5), 1, 13, 0, q31(0.00363), 137, 0, ms(19.8), 0, 0, 275, 1, 0, 0, 0, noise_input, source_plain, until_never},                                        // J
    {ms(1.0), 0, 55, 0, q31(0.00726), 57, 0, ms(49.5), 1, 1, 0, 0, q31(0.010), q31(0.500), 5, noise_input, source_plain, until_vowel},                          // K
    {ms(49.5), 1, 137, 0, q31(0.01037), 137, 0, ms(19.8), 0, 0, 234, 1, 0, 0, 6, source_input, source_mixed, until_never},                                      // L
    {ms(49.5), 1, 137, 0, q31(0.01037), 137, 0, ms(19.8), 0, 0, 234, 1, 0, 0, 7, source_input, source_mixed, until_never},                                      // M
    {ms(49.5), 1, 137, 0, q31(0.01037), 137, 0, ms(19.8), 0, 0, 234, 1, 0, 0, 8, source_input, source_mixed, until_never},                                      // N
    {ms(5.0), 0, 13, q31(0.0290), q31(0.00218), 27, 0, ms(19.8), 1, 1, 0, 0, q31(0.050), q31(0.300), 9, noise_input, source_plain, until_finished},            // P
    {ms(49.5), 1, 13, 0, q31(0.00363), 82, 0, ms(29.7), 0, 0, 192, 1, 0, 0, 0, noise_input, source_plain, until_never},                                         // R
    {ms(19.8), 1, 137, 0, q31(0.01037), 55, 0, ms(19.8), 0, 0, 179, 1, 0, 0, 0, noise_input, source_trilled, until_finished},                                    // RR
    {ms(49.5), 1, 55, q31(0.0091), q31(0.00363), 192, 1, ms(49.5), 1, 1, 0, 0, q31(0.005), q31(0.050), 10, noise_input, source_plain, until_never},           // S
    {ms(29.7), 1, 110, 0, q31(0.00726), 192, 1, ms(19.8), 1, 0, 0, 0, q31(0.010), q31(0.085), 11, noise_input, source_plain, until_never},                      // SJ
    {ms(1.0), 0, 82, q31(0.0097), q31(0.00145), 85, 0, ms(69.3), 1, 1, 0, 0, q31(0.010), q31(0.400), 12, noise_input, source_plain, until_never},              // T
    {ms(49.5), 1, 55, q31(0.0091), q31(0.00363), 192, 1, ms(49.5), 1, 1, 0, 0, q31(0.100), q31(0.800), 13, noise_input, source_plain, until_never},           // TJ
    {ms(1.0), 1, 24, q31(0.0081), q31(0.0029), 57, 1, ms(30.7), 1, 1, 0, 0, q31(0.010), q31(0.085), 11, noise_input, source_plain, until_never},               // TH
    {ms(49.5), 1, 55, 0, q31(0.00726), 55, 0, ms(29.7), 0, 0, 124, 1, q31(0.2), 0, 14, noise_input, source_plain, until_never},                                 // V
    {ms(49.5), 1, 55, q31(0.0091), q31(0.00363), 192, 1, ms(49.5), 1, 1, 0, 0, q31(0.005), q31(0.050), 15, noise_and_source, source_mixed, until_never},       // Z
};

enum { e_attack, e_hold, e_decay, e_release, e_done };
enum { v_fade, v_wait, v_delay, v_attack, v_sustain };
enum { lfo_rise, lfo_high, lfo_fall, lfo_low };

// CLEN's blocks: 1378 x (CLEN / 128)^4.
inline u32 clen_blocks(u32 value) {
    const u64 c2 = static_cast<u64>(value) * value;
    return static_cast<u32>((c2 * c2 * 1378u) >> 28);
}

inline u32 value_of(i32 parameter) { return static_cast<u32>(md::positive(parameter)) >> 24; }
inline i32 clamp_index(i32 x) { return md::clamp(x >> 16, 0, last_index); }
inline i32 mul(i32 a, i32 b) { return multiply(a, b); }

inline i32 log2_of(u32 x) {
    if (!x) return 0;
    i32 whole = 31;
    while (!(x & 0x80000000u)) { x <<= 1; --whole; }
    const i32 mantissa = static_cast<i32>(x >> 1);
    u32 lo = 0, hi = 256;
    while (hi - lo > 1) {
        const u32 mid = (lo + hi) >> 1;
        if (md::exp2_table[mid] <= mantissa) lo = mid; else hi = mid;
    }
    return whole * md::octave + static_cast<i32>(lo << 8);
}
inline i32 log2_wide(u64 x) {
    if (!x) return 0;
    const int top = 63 - __builtin_clzll(x);
    const int shift = top > 31 ? top - 31 : 0;
    return log2_of(static_cast<u32>(x >> shift)) + shift * md::octave;
}

// Where a formant sits for each bank, in Q16 word indices.
struct Words {
    i32 cascade[4], parallel[4];
};

inline void vowel_words(i32* x, u32 voc1, u32 voc2) {
    x[0] = f1_low + static_cast<i32>(voc1) * f1_span;
    x[1] = f2_low + static_cast<i32>(voc2) * f2_span;
    const i32 above = x[1] + f3_above_f2;
    x[2] = above > f3_fixed ? above : f3_fixed;
    x[3] = f4_fixed;
}
inline i32 toward(i32 x, i32 target, i32 e) { return mul(index_q16(target) - x, e); }

inline void offsets(Words& w, u32 index, const i32* x, i32 e, i32 v, i32 lfo) {
    for (u32 k = 0; k < 4; ++k) w.cascade[k] = w.parallel[k] = x[k];
    const i32 not_v = one - v;
    const i32 not_e = one - e;
    i32 d;
    switch (index) {
    case 1: {   // B
        const i32 f = one - mul(q31(0.1), not_v);
        w.cascade[0] = mul(x[0], f);
        w.cascade[1] = mul(x[1], f);
        break;
    }
    case 2:     // D
        d = toward(x[1], 1300, e);
        w.parallel[1] += d;
        w.cascade[1] += d >> 1;
        break;
    case 3:     // F
        d = toward(x[0], 806, e); w.cascade[0] += d; w.parallel[0] += d;
        d = toward(x[1], 1062, e); w.cascade[1] += d; w.parallel[1] += d;
        break;
    case 4:     // G
        w.cascade[2] += mul(index_q16(986.0372), not_v);
        break;
    case 5:     // H
        for (u32 k = 0; k < 4; ++k) {
            w.cascade[k] += mul(tenth, not_v);
            w.parallel[k] += mul(tenth, e);
        }
        break;
    case 6:     // J
        w.cascade[0] += toward(x[0], 783, e);
        w.cascade[1] += toward(x[1], 1174, e);
        w.cascade[2] += toward(x[2], 1231, e);
        break;
    case 7:     // K
        w.cascade[2] += mul(tenth, not_v);
        w.parallel[2] += mul(tenth, not_e);
        break;
    case 8: case 10:   // L, N
        w.cascade[0] += toward(x[0], 730, e);
        w.cascade[1] += toward(x[1], 1121, e);
        break;
    case 9:     // M
        w.cascade[0] -= mul(index_q16(329.99648), e);
        break;
    case 11: {  // P
        const i32 f = mul(q31(0.3), not_v);
        d = -mul(x[0], f); w.parallel[0] += d; w.cascade[0] += d >> 1;
        d = -mul(x[1], f); w.parallel[1] += d; w.cascade[1] += d >> 1;
        break;
    }
    case 12:    // R
        w.cascade[0] -= mul(index_q16(730.000512), e);
        w.cascade[2] += toward(x[2], 1102, e);
        break;
    case 13:    // RR
        w.cascade[0] -= mul(mul(index_q16(730.000512), e), lfo);
        w.cascade[2] += toward(x[2], 1102, e);
        break;
    case 14:    // S
        d = toward(x[1], 1330, e);
        w.parallel[1] += d;
        w.cascade[1] += d >> 1;
        break;
    case 15: case 18:   // SJ, TH
        d = toward(x[0], 783, e); w.cascade[0] += d; w.parallel[0] += d;
        d = toward(x[1], 1174, e); w.cascade[1] += d; w.parallel[1] += d;
        w.parallel[2] += toward(x[2], 1231, e);
        break;
    case 16:    // T
        d = toward(x[1], 1197, e);
        w.parallel[1] += d;
        w.cascade[1] += d;
        break;
    case 17:    // TJ
        d = toward(x[1], 1250, e);
        w.parallel[1] += d;
        w.cascade[1] += mul(q31(0.99), d);
        break;
    case 19:    // V
        w.cascade[0] += toward(x[0], 806, e);
        w.cascade[1] += toward(x[1], 1062, e);
        break;
    case 20:    // Z
        w.cascade[0] += toward(x[0], 783, e);
        w.cascade[1] += toward(x[1], 1174, e);
        break;
    default:
        break;
    }
}

inline u32 sqrt64(u64 x) {
    u64 bit = 1ull << 62, root = 0;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= root + bit) { x -= root + bit; root = (root >> 1) + bit; }
        else root >>= 1;
        bit >>= 2;
    }
    return static_cast<u32>(root);
}

// The coefficients for formant k at a word index: a1 = 2r cos(t), and the input gain.
inline void coefficients(i32 k, i32 i, i32& a1, i32& g) {
    const u32 phase = md::transpose(word_zero, i * 512);
    const i32 c = md::sine(phase + 0x40000000u), s = md::sine(phase);
    // 2r cos(t) = 2r - 4r sin^2(t / 2): cos is too flat near 0 for the table's resolution.
    const i32 h = md::sine(phase >> 1);
    a1 = two_radius[k] - 2 * mul(static_cast<i32>((static_cast<i64>(h) * h) >> 31), two_radius[k]);
    const i64 x = (static_cast<i64>(c) * narrow[k]) >> 31, y = (static_cast<i64>(s) * wide[k]) >> 31;
    g = static_cast<i32>((static_cast<i64>(sqrt64(static_cast<u64>(x * x + y * y))) * peak[k]) >> 17);
}

inline void aim(Res& r, u32 k, i32 word) {
    const i32 i = clamp_index(word);
    if (i != r.index) {
        r.index = i;
        coefficients(static_cast<i32>(k), i, r.a1_tab, r.g_tab);
    }
    r.a1_target = r.a1_tab;
    r.g_target = r.g_tab;
    r.a1_step = (r.a1_target - r.a1) >> 4;
    r.g_step = (r.g_target - r.g) >> 4;
}

inline i32 resonate(Res& r, i32 x, i32 a2) {
    const i64 acc = static_cast<i64>(r.g) * x + static_cast<i64>(r.a1) * r.y1 - static_cast<i64>(a2) * r.y2;
    const i32 y = md::clamp(static_cast<i32>(acc >> 29) & ~127, -(1 << 30), (1 << 30) - 128);   // a 24-bit word, floored
    r.y2 = r.y1;
    r.y1 = y;
    r.a1 += r.a1_step;
    r.g += r.g_step;
    return y;
}

inline i32 filter_sample(Biquad& s, const Bq& c, i32 x) {
    const i64 acc = static_cast<i64>(c.b0) * x + static_cast<i64>(c.b1) * s.x1 + static_cast<i64>(c.b2) * s.x2
                    - static_cast<i64>(c.a1) * s.y1 - static_cast<i64>(c.a2) * s.y2;
    const i32 y = static_cast<i32>(acc >> 29);
    s.x2 = s.x1; s.x1 = x; s.y2 = s.y1; s.y1 = y;
    return y;
}

inline i32 saturate(i64 x, i32 limit) { return x > limit ? limit : x < -limit ? -limit : static_cast<i32>(x); }

inline i32 draw(u32* n) {
    const u32 x = (n[0] + n[1]) & 0xffffffu;
    n[0] = n[1];
    n[1] = x;
    return static_cast<i32>(x << 8);
}

inline Pitch make_pitch(u32 increment) {
    Pitch p;
    const i32 l = log2_of(increment);
    const u32 hz = static_cast<u32>((static_cast<u64>(increment) * 44100u) >> 32);
    p.increment = increment;
    p.whole = static_cast<u32>(l) >> 16;
    p.inverse = md::exp2_table[256 - ((static_cast<u32>(l) >> 8) & 255u)];
    p.rate = static_cast<i32>(2 * (8389 + hz));
    p.k = (log2_of(8389 + hz) - 23 * md::octave) >> 1;
    return p;
}

// A, the channel envelope's level (Q31); a host that never says stands in 1 if the vowel sounded at the trigger, else 0.
inline i32 amp_level(const State& v, i32 env) { return env >= 0 ? env : v.standin ? one : 0; }

inline void start_program(State& v) {
    const Cons& c = cons[v.cons];
    v.v_stage = v_delay;
    v.v_count = c.vowel_delay + (c.vowel_delay_clen ? v.clen : 0);
    v.e_stage = e_attack;
    v.e = 0;
    v.e_count = 0;
    v.active = 1;
    v.lfo = 0;
    v.lfo_stage = lfo_rise;
    v.lfo_count = 0;
    v.s = switch_on;
    v.s_count = -1;
    if (c.switch_delay >= 0 && !v.vsw)
        v.s_count = c.switch_delay + (c.switch_clen ? static_cast<i32>(v.clen) : 0);
    if (v.cons == 1 && !v.vsw) v.s = q31(0.93);
}

// A trigger touches no oscillator, filter or noise state: only the envelopes restart.
inline void start_note(State& v, const i32* p) {
    v.cons = (value_of(p[CONS]) * 21u) >> 7;
    v.clen = clen_blocks(value_of(p[CLEN]));
    v.vsw = value_of(p[VSW]) >= 64 ? 1 : 0;
    v.follow[0] *= 2;
    v.active = 0;
    v.standin = v.v > low;
    v.wait = static_cast<u32>((static_cast<i64>(wait_blocks) * amp_level(v, v.trig_a)) >> 31);
    if (cons[v.cons].holds) {
        v.s = switch_on;
        v.v_stage = v_fade;
    } else {
        start_program(v);
    }
}

inline void step_envelopes(State& v, i32 env) {
    const Cons& c = cons[v.cons];
    if (v.v_stage == v_fade) {
        const i32 a = amp_level(v, env);
        const i32 faded = mul(v.v, a);
        if (faded > low) {
            v.v = faded - fade_step;
        } else {
            v.v = 0;
            if (c.waits && v.wait) {
                v.v_stage = v_wait;
                v.v_count = v.wait;
            } else {
                start_program(v);
            }
        }
    } else if (v.v_stage == v_wait) {
        if (v.v_count) --v.v_count;
        if (!v.v_count) start_program(v);
    }
    if (v.v_stage < v_delay) return;

    switch (v.e_stage) {
    case e_attack:
        v.e += c.attack;
        if (v.e > high || v.e < 0) { v.e = one; v.e_stage = e_hold; v.e_count = c.hold_clen ? v.clen : 0; }
        break;
    case e_hold:
        if (v.e_count) --v.e_count;
        else { v.e_stage = e_decay; v.e_count = c.decay_blocks; }
        break;
    case e_decay:
        if (v.e_count) { --v.e_count; v.e -= c.decay; }
        else v.e_stage = e_release;
        break;
    case e_release:
        v.e -= c.release;
        if (v.e < low) { v.e = 0; v.e_stage = e_done; }
        break;
    default:
        break;
    }
    if (v.v_stage == v_delay) {
        if (v.v_count) --v.v_count;
        if (!v.v_count) v.v_stage = v_attack;
    } else if (v.v_stage >= v_attack) {
        if (v.v > high) { v.v = vowel_full; v.v_stage = v_sustain; }
        else v.v = static_cast<i64>(v.v) + c.vowel_attack > one ? one : v.v + c.vowel_attack;
    }
    if (v.s_count >= 0) {
        if (v.s_count) --v.s_count;
        else v.s = v.s >= switch_floor ? (v.s > switch_step ? v.s - switch_step : 0) : 0;
    }
    if (v.cons == 13) {
        switch (v.lfo_stage) {
        case lfo_rise:
            v.lfo += lfo_step;
            if (v.lfo >= one || v.lfo < 0) { v.lfo = one; v.lfo_stage = lfo_high; v.lfo_count = 15; }
            break;
        case lfo_high:
            if (v.lfo_count) --v.lfo_count;
            else v.lfo_stage = lfo_fall;
            break;
        case lfo_fall:
            v.lfo -= lfo_step;
            if (v.lfo <= 0) { v.lfo = 0; v.lfo_stage = lfo_low; v.lfo_count = 15; }
            break;
        default:
            if (v.lfo_count) --v.lfo_count;
            else v.lfo_stage = lfo_rise;
        }
    }
    if ((c.until == until_vowel && v.v_stage >= v_sustain) || (c.until == until_finished && v.e_stage == e_done)) v.active = 0;
}

// One glottal pulse into buf, `frac` of a sample (Q31) before the sample that follows it.
inline void add_pulse(i32* buf, i32 frac, i32 amplitude) {
    const i32 sub = frac >> 20;
    for (i32 k = 0; k < 32; ++k) {
        i32 a = (k - 16) * 2048 + sub;
        if (a < 0) a = -a;
        const u32 i = static_cast<u32>(a) >> 6;
        if (i >= 512) continue;
        const i32 lo = tables::kernel[i];
        const i32 h = lo + static_cast<i32>((static_cast<i64>(tables::kernel[i + 1] - lo) * (a & 63)) >> 6);
        buf[k] += static_cast<i32>((static_cast<i64>(h) * amplitude) >> 30);
    }
}

// The glottal pulses (one band-limited impulse a period; a pitch change starts with the next one) and
// noise: one block of source, and the noise itself in n.
__attribute__((noinline)) void source(State& v, const Pitch& p, i32* s, i32* n, u32 voic) {
    i32 buf[48];
    for (u32 i = 0; i < 32; ++i) buf[i] = v.tail[i];
    for (u32 i = 32; i < 48; ++i) buf[i] = 0;
    const i32 amplitude = -static_cast<i32>((128u - voic) * 419430u);
    const i32 noise_gain = static_cast<i32>(voic << 15);
    u32 phase = v.phase;
    Pitch cycle = v.cycle;
    for (u32 i = 0; i < 16; ++i) {
        i32 frac = -1;
        if (!v.pulsed) {
            v.pulsed = 1;
            frac = one;
            cycle = p;
            phase = p.increment;
        } else {
            const u32 before = phase;
            phase += cycle.increment;
            if (__builtin_expect(phase < before, 0)) {
                frac = md::clamp(static_cast<i32>(static_cast<u32>(multiply(static_cast<i32>((phase << (30 - cycle.whole)) & 0x7fffffffu), cycle.inverse)) * 2u), 0, one);
                phase = static_cast<u32>((static_cast<u64>(frac) * p.increment) >> 31);
                cycle = p;
            }
        }
        if (frac >= 0) add_pulse(buf + i, frac, amplitude);
        n[i] = draw(v.noise);
        if (voic) buf[i] += multiply(n[i], noise_gain) >> 1;
    }
    v.phase = phase;
    v.cycle = cycle;
    for (u32 i = 0; i < 16; ++i) s[i] = buf[i];
    for (u32 i = 0; i < 32; ++i) v.tail[i] = buf[16 + i];
}

// The consonant path (the input through its filter and four parallel resonators, scaled by
// C x E, into `cs` at Q28) and the cascade's input.
__attribute__((noinline)) void consonant(State& v, const Cons& c, const i32* s, const i32* n, i32* cascade_in, i32* cs, i32 e0, i32 e1, i32 level) {
    const i32 estep = (e1 - e0) >> 4;
    const bool moving = e0 || e1;
    const bool path = level != 0 && moving;
    const bool filtering = moving && (path || c.source == source_mixed);
    i32 e = e0;
    const Bq& f = filters[c.filter];
    const i32 scale0 = mul(level, e0), scale1 = mul(level, e1);
    const i32 scale_step = (scale1 - scale0) >> 4;
    i32 scale = scale0;
    for (u32 i = 0; i < 16; ++i) {
        i32 out = 0;
        i32 x = 0;
        if (filtering) {
            i32 input;
            if (c.input == source_input) input = s[i];
            else if (c.input == noise_and_source) input = (n[i] >> 5) + s[i];
            else input = n[i] >> 4;
            x = c.filter ? filter_sample(v.filter, f, input) : input;
            if (path) {
                i32 sum = 0;
                for (u32 k = 0; k < 4; ++k) sum += resonate(v.parallel[k], x, radius2[k]);
                out = static_cast<i32>((static_cast<i64>(sum) * scale) >> 33);
            }
        }
        cs[i] = out;
        if (c.source == source_mixed) cascade_in[i] = static_cast<i32>((static_cast<i64>(x) * e + static_cast<i64>(s[i]) * (e - one)) >> 31);
        else if (c.source == source_trilled) cascade_in[i] = mul(s[i], one - mul(q31(0.7), e));
        else cascade_in[i] = s[i];
        e += estep;
        scale += scale_step;
    }
}

__attribute__((noinline)) void run_cascade(State& v, i32* x) {
    Res& r0 = v.cascade[0];
    Res& r1 = v.cascade[1];
    Res& r2 = v.cascade[2];
    Res& r3 = v.cascade[3];
    for (u32 i = 0; i < 16; ++i) {
        i32 y = resonate(r0, x[i], radius2[0]);
        y = resonate(r1, y, radius2[1]);
        y = resonate(r2, y, radius2[2]);
        x[i] = resonate(r3, y, radius2[3]);
    }
}

__attribute__((noinline)) void follow(State& v, const i32* x, i32 rate) {
    i64 t1 = v.follow[0], t2 = v.follow[1];
    for (u32 i = 0; i < 16; ++i) {
        const i32 y = md::clamp(x[i], -(1 << 29), 1 << 29);
        const i64 xx = (static_cast<i64>(y) * y) >> 20;
        const i64 before = t1;
        t1 += ((xx - t1) * rate) >> 24;
        t2 += ((before - t2) * rate) >> 24;
    }
    v.follow[0] = t1;
    v.follow[1] = t2;
}

__attribute__((noinline)) void mix(State& v, const i32* x, const i32* cs, i32* out, i32 m0, i32 m1) {
    const i32 step = (m1 - m0) >> 4;
    i32 m = m0;
    Biquad& q = v.eq;
    for (u32 i = 0; i < 16; ++i) {
        const i32 vowel = saturate((static_cast<i64>(x[i]) * m) >> 21, 0x3fffffff);
        m += step;
        const i32 in = md::clamp(vowel + cs[i], -0x3fffffff, 0x3fffffff);
        const i64 acc = (static_cast<i64>(in) << 29) + static_cast<i64>(eq_b1) * q.x1 + static_cast<i64>(eq_b2) * q.x2
                        + static_cast<i64>(eq_a1) * q.y1 + static_cast<i64>(eq_a2) * q.y2;
        const i32 y = saturate(acc >> 29, 0x3fffffff);
        q.x2 = q.x1; q.x1 = in; q.y2 = q.y1; q.y1 = y;
        out[i] = md::clamp(y, -0x08000000, 0x08000000) * 8;
    }
}

__attribute__((noinline)) void block(State& v, const i32* p, i32 env, i32* out) {
    const u32 voic = value_of(p[VOIC]);
    const Cons& c = cons[v.cons];
    const bool hold = v.v_stage < v_delay;
    i32 x[4];
    vowel_words(x, value_of(p[VOC1]), value_of(p[VOC2]));
    if (!v.latch_set) {
        v.latch_set = 1;
        v.latch_word[0] = v.latch_word[2] = f3_fixed;
        v.latch_word[1] = x[1];
        v.latch_word[3] = f4_fixed;
        v.latched = make_pitch(default_pitch);
    }
    if (hold) {
        for (u32 k = 0; k < 4; ++k) x[k] = v.latch_word[k];
    } else {
        for (u32 k = 0; k < 4; ++k) v.latch_word[k] = x[k];
        v.latched = v.pitch;
    }
    const Pitch& pitch = hold ? v.latched : v.pitch;
    step_envelopes(v, env);
    if (v.v_stage >= v_delay && env >= 0) v.v = mul(v.v, env >= (1 << 23) ? one : env << 8);
    v.v = mul(v.v, v.s);
    Words w;
    if (v.active) {
        offsets(w, v.cons, x, v.e, v.v, v.lfo);
    } else {
        for (u32 k = 0; k < 4; ++k) w.cascade[k] = w.parallel[k] = x[k];
    }
    for (u32 k = 0; k < 4; ++k) aim(v.cascade[k], k, w.cascade[k]);

    const i32 e0 = v.e_last, e1 = v.active ? v.e : 0;
    const i32 cvol = static_cast<i32>(value_of(p[CVOL]) << 24);
    const i32 level = v.active ? c.level + mul(c.level_span, cvol) : 0;
    const bool parallel_on = level != 0 && (e0 || e1);
    if (parallel_on)
        for (u32 k = 0; k < 4; ++k) aim(v.parallel[k], k, w.parallel[k]);

    i32 s[16], n[16], x_in[16], cs[16];
    source(v, pitch, s, n, voic);
    if (v.active && (parallel_on || c.source != source_plain)) {
        consonant(v, c, s, n, x_in, cs, e0, e1, level);
    } else {
        for (u32 i = 0; i < 16; ++i) { x_in[i] = s[i]; cs[i] = 0; }
    }
    run_cascade(v, x_in);

    follow(v, x_in, pitch.rate);
    const i32 l = log2_wide(static_cast<u64>(v.follow[1]));
    const i32 octaves = md::clamp(pitch.k + 24 * md::octave - (l >> 1), -15 * md::octave, gain_ceiling);
    const i32 gain = static_cast<i32>(md::transpose(1u << 15, octaves));
    const i32 m1 = static_cast<i32>((static_cast<i64>(gain) * v.v) >> 31);
    mix(v, x_in, cs, out, v.vowel_gain, m1);
    v.vowel_gain = m1;
    v.e_last = e1;
    for (u32 k = 0; k < 4; ++k) {
        Res& r = v.cascade[k];
        r.a1 = r.a1_target; r.g = r.g_target; r.a1_step = r.g_step = 0;
        Res& q = v.parallel[k];
        if (parallel_on) { q.a1 = q.a1_target; q.g = q.g_target; }
        else q.y1 = q.y2 = 0;
        q.a1_step = q.g_step = 0;
    }
}
}

// The noise seeds as MM does (10, 1); a stereo pair's right voice (nonzero mdkit_noise_salt) skips
// further so the two differ. The init counter passed as owner is not used.
inline void reset(State& v, Common&, u32) {
    const u32 salt = mdkit_noise_salt;
    v = State();
    v.noise[0] = 10;
    v.noise[1] = 1;
    for (u32 i = salt ? 64 + salt % 4001 : 0; i; --i) draw(v.noise);
    v.e_stage = e_done;
    v.v_stage = v_sustain;
    v.s = switch_on;
    for (u32 k = 0; k < 4; ++k) {
        v.cascade[k].index = v.parallel[k].index = -1;
        v.cascade[k].a1 = v.cascade[k].a1_target = v.parallel[k].a1 = v.parallel[k].a1_target = mul(md::sine(md::transpose(word_zero, 800 * 512) + 0x40000000u), two_radius[k]);
    }
}

inline void trigger(State& v, Common& shared) {
    v.fresh = 1;
    v.trig_a = shared.env;
}

inline void render(State& v, Common& shared, opxy::Output out, const i32* p, opxy::Pitch pitch) {
    const i32 tune = multiply(md::positive(p[TUNE]) - 0x40810204, 21675);   // (TUNE - 64) / 32 semitones
    if (!v.pitch.increment || v.played != pitch[0] || v.tuned != tune) {
        v.played = pitch[0];
        v.tuned = tune;
        v.pitch = make_pitch(md::transpose(pitch[0], tune));
    }
    const u32 at = shared.trigger_at >> 4;
    for (u32 b = 0; b < opxy::block_frames / 16; ++b) {
        if (v.fresh && b >= at) {
            v.fresh = 0;
            start_note(v, p);
        }
        block(v, p, shared.env, out + 16 * b);
    }
    for (u32 i = 0; i < opxy::block_frames; ++i) {
        const i32 x = out[i];
        v.dc_out = static_cast<i32>(static_cast<i64>(v.dc_out + static_cast<i64>(x) - v.dc_in) * blocker >> 31);
        v.dc_in = x;
        out[i] = v.dc_out;
    }
}
}
}
