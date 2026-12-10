#pragma once
// SWAVE-SAW, SWAVE-PULSE and SWAVE-ENS: the sound, modules any engine can hold.
// Written from scratch in fixed point to the Monomachine's
// raw machines: band-limited steps (16 taps) summed into a block buffer, the
// integrator and high-passes after them, the subs' sines added last.
// Played chromatically: the pitch is the played key, TUNE moves it +-2 semitones.
//
//   SWAVE-SAW    UNIL  UNIW  UNIX  -     /  SUBX  SUB1  SUB2  TUNE
//   SWAVE-PULSE  UNIL  UNIW  SUB1  SUB2  /  PW    PWAD  PWRS  TUNE
//   SWAVE-ENS    PCH2  PCH3  PCH4  WAVE  /  PW    CHRL  CHRW  TUNE
//
// Oscillators free-run: a trigger restarts nothing (PULSE's PWRS clears the
// PW sweep). SAW stacks the main saw, a pair detuned either side by UNIW at
// UNIL's level and an inner pair at half the detune at UNIX x UNIL; SUB1 and
// SUB2 are sines one and two octaves down, SUBX alternates the main saw's step
// heights. ENS plays the main oscillator and up to three more at PCH2..4's
// intervals, with a delay-line chorus on the sum (ens_chorus.hpp).
#include <opxy/audio.hpp>
#include "md_dsp.hpp"
#include "ens_chorus.hpp"

namespace md {
namespace swave {
using md::multiply;

// A step's unit height: the saws' drop per cycle, the pulses' height.
const i32 unit = 1 << 25;

// TUNE: +-2 semitones about 64, continuous (the Monomachine's 127 is +1.97).
const i32 tune_centre = 1082196480;   // 64/127 in Q31
inline i32 tune(i32 slot) { return multiply(slot - tune_centre, 21675); }   // Q16 octaves
// UNIW: the outer pair's detune, 0 .. +-53.7 cents, linear (Q16 octaves at full control).
const i32 width_most = 2933;

// The base pitch of a block: the played key moved by TUNE.
inline u32 base(opxy::Pitch pitch, const i32* slots, int slot) { return md::transpose(pitch[0], tune(slots[slot])); }

// A control as the Monomachine reads it: 0..127, and v / 128 in Q31.
inline u32 step127(i32 slot) { return static_cast<u32>(md::positive(slot)) >> 24; }
inline i32 of128(i32 slot) { return static_cast<i32>(step127(slot) << 24); }

const unsigned taps = 16, phase_bits = 9, phases = 1u << phase_bits, block = opxy::block_frames;

// The band-limited step's kernel (the impulse the integrator turns into a
// level change): a Kaiser-windowed sinc, 16 taps at 512 sub-sample positions
// (each row at its cell's centre), every row summing to exactly 1.
namespace kernel_ {
const double pi = 3.14159265358979323846, cutoff = 0.4125, beta = 5.0;   // cutoff: cycles per sample at -6 dB
inline double root(double x) {
    if (x <= 0) return 0;
    double r = x > 1 ? x : 1;
    for (int i = 0; i < 24; ++i) r = 0.5 * (r + x / r);
    return r;
}
inline double sinc(double x) {   // sin(pi x) / (pi x), by its series about the nearest integer
    if (x > -1e-9 && x < 1e-9) return 1.0;
    double y = x - 2.0 * static_cast<double>(static_cast<long>((x + 1.0 + 2048.0) / 2.0) - 1024);
    if (y > 0.5) y = 1.0 - y;
    if (y < -0.5) y = -1.0 - y;
    const double t = pi * y, t2 = t * t;
    double term = t, sum = t;
    for (int k = 1; k < 12; ++k) { term *= -t2 / ((2 * k) * (2 * k + 1)); sum += term; }
    return sum / (pi * x);
}
inline double bessel0(double x) {
    double term = 1, sum = 1;
    for (int k = 1; k < 26; ++k) { term *= (x * x / 4) / (k * k); sum += term; }
    return sum;
}
}
// The firmware builds it at boot (init_tables), hosts at first use.
inline const i32 (*kernel())[taps] {
    static i32 table[phases][taps];
    static bool built = false;
    if (built) return table;
    const double norm = kernel_::bessel0(kernel_::beta);
    for (unsigned j = 0; j < phases; ++j) {
        double row[taps], total = 0;
        for (unsigned m = 0; m < taps; ++m) {
            const double t = static_cast<double>(m) - 8.0 + (j + 0.5) / phases, r = t / 8.0;
            row[m] = kernel_::sinc(2.0 * kernel_::cutoff * t) * 2.0 * kernel_::cutoff
                   * kernel_::bessel0(kernel_::beta * kernel_::root(1.0 - r * r)) / norm;
            total += row[m];
        }
        long long sum = 0;
        unsigned top = 0;
        for (unsigned m = 0; m < taps; ++m) {
            const double v = row[m] / total * 2147483648.0;
            table[j][m] = static_cast<i32>(v < 0 ? v - 0.5 : v + 0.5);
            sum += table[j][m];
            if (table[j][m] > table[j][top]) top = m;
        }
        table[j][top] += static_cast<i32>(2147483648LL - sum);
    }
    built = true;
    return table;
}
inline void init_tables() { kernel(); }

// 2^50 / increment, for the step's position in its sample: (phase past the
// step) x this >> (50 - phase_bits) is that position in 512ths. Below 2.7 Hz it saturates.
inline u32 reciprocal(u32 increment) {
    if (increment < 0x40000u) return 0xffffffffu;
    return static_cast<u32>((1ull << 50) / increment);
}
// `past` is the phase gone by since the step, less than one increment (a step
// found late, after a control moved, takes the earliest position).
inline const i32* row(const i32 (*k)[taps], u32 past, u32 rec) {
    const u32 j = static_cast<u32>((static_cast<unsigned long long>(past) * rec) >> (50 - phase_bits));
    return k[j < phases ? j : phases - 1];
}
// A step of height h at sample `acc`, spread over the 16 taps.
inline void put(i32* acc, i32 h, const i32* k) {
    for (unsigned m = 0; m < taps; ++m) acc[m] += multiply(h, k[m]);
}
// The block's buffer: the previous block's tail, then zeros.
inline void open(i32* acc, const i32* tail) {
    for (unsigned i = 0; i < taps; ++i) acc[i] = tail[i];
    for (unsigned i = taps; i < block + taps; ++i) acc[i] = 0;
}
inline void close(const i32* acc, i32* tail) {
    for (unsigned i = 0; i < taps; ++i) tail[i] = acc[block + i];
}

// Octaves from middle C (Q16) of a phase increment.
const i32 middle_c_octaves = 1612369;   // log2 of middle C's increment, Q16
inline i32 octaves(u32 increment) {
    if (!increment) return -16 * md::octave;
    const unsigned e = 31 - static_cast<unsigned>(__builtin_clz(increment));
    unsigned long long m = static_cast<unsigned long long>(increment) << (31 - e);
    u32 fraction = 0;
    for (unsigned b = 0; b < 16; ++b) {
        m = (m * m) >> 31;
        fraction <<= 1;
        if (m >= (1ull << 32)) { fraction |= 1; m >>= 1; }
    }
    return static_cast<i32>((e << 16) | fraction) - middle_c_octaves;
}
// octs (Q16) times a slope (Q16).
inline i32 slope(i32 octs, i32 per_octave) { return static_cast<i32>((static_cast<long long>(octs) * per_octave) >> 16); }

// c = 1 - exp(-2 pi f / fs) for the corner at phase increment `corner`, Q31.
inline i32 coefficient(u32 corner) {
    const unsigned long long x31 = (static_cast<unsigned long long>(corner) * 3373259426ull) >> 30;   // 2 pi f / fs
    if (x31 < 0x20000000ull) {
        const i32 x = static_cast<i32>(x31), x2 = multiply(x, x), x3 = multiply(x2, x), x4 = multiply(x3, x);
        return x - x2 / 2 + multiply(x3, 0x2aaaaaab) - multiply(x4, 0x0aaaaaab);
    }
    const u32 q16 = static_cast<u32>(x31 >> 15);
    return md::one - md::exp_neg(static_cast<i32>(q16 > 0x7ffffu ? 0x7ffffu : q16));
}
// The one-pole high-pass y' = (1 - c) y + (1 - c / 2) (x - x_before): unity at Nyquist.
inline i32 unity(i32 c) { return md::one - c / 2; }

// The output: x at a Q31 level, then 2^3.
inline i32 out(i32 x, i32 level) { return md::finish(md::gain(multiply(x, level), 3)); }

// The integrator, and the second high-pass's input and state.
struct Chain {
    i32 integral, held, high;
};
}

namespace swave_saw {
struct State {
    u32 phase[5];      // main, outer pair, inner pair
    u32 sub[2];        // an octave and two octaves down
    u32 odd;           // which of SUBX's two step heights the main saw is on
    i32 tail[swave::taps];
    swave::Chain chain;
};
namespace {
enum { UNIL, UNIW, UNIX, SPARE, SUBX, SUB1, SUB2, TUNE };
const i32 subx_most = 270247395;            // 8.054 units: the alternating step's extra height at SUBX 128
const i32 sub_most = 0x75c28f5c;            // the subs' peak, 0.919 drops, Q31
// The leaky integrator's corner: 85.8 Hz at middle C, rising as f0^1.0466. The
// second high-pass: 423.6 Hz at middle C, 2^1.4 per octave up to note 84, then
// the measured corners' octaves above 423.6 Hz (notes 84, 90 .. 114).
const u32 corner1 = 8356195u, corner2 = 41255060u;
const i32 corner1_slope = 68592, corner2_slope = 91750;   // Q16
const i32 corner2_node[6] = {182854, 226908, 269229, 306493, 335820, 349926};
const i32 out_level = 0x18000000;           // Q31
}

inline void trigger(State&, Common&) {}
inline void reset(State& voice, Common&, u32) {
    for (unsigned i = 0; i < 5; ++i) voice.phase[i] = 0xffffffffu;   // a step on the first sample
    voice.sub[0] = voice.sub[1] = 0;
    voice.odd = 0;
    for (unsigned i = 0; i < swave::taps; ++i) voice.tail[i] = 0;
    voice.chain.integral = voice.chain.held = voice.chain.high = 0;
}

namespace {
inline u32 second_corner(i32 oct) {
    i32 o = swave::slope(oct, corner2_slope);
    const i32 note84 = 2 * md::octave;
    if (oct >= note84) {
        const i32 position = (oct - note84) * 2;   // the nodes are 6 notes, half an octave, apart
        const unsigned k = static_cast<unsigned>(position >> 16);
        o = k >= 5 ? corner2_node[5]
                   : corner2_node[k] + multiply(corner2_node[k + 1] - corner2_node[k], (position & 0xffff) << 15);
    }
    return md::transpose(corner2, o);
}
// A saw's downward steps over the block.
__attribute__((noinline)) void steps(i32* acc, u32& ph, u32 inc, i32 h, const i32 (*k)[swave::taps]) {
    const u32 rec = swave::reciprocal(inc);
    u32 p = ph;
    for (unsigned i = 0; i != swave::block; ++i) {
        const u32 n = p + inc;
        if (n < p) swave::put(acc + i, -h, swave::row(k, n, rec));
        p = n;
    }
    ph = p;
}
// The main saw's steps alternate between two heights.
__attribute__((noinline)) void main_steps(i32* acc, State& voice, u32 inc, i32 even, i32 odd, const i32 (*k)[swave::taps]) {
    const u32 rec = swave::reciprocal(inc);
    u32 p = voice.phase[0], flip = voice.odd;
    for (unsigned i = 0; i != swave::block; ++i) {
        const u32 n = p + inc;
        if (n < p) {
            swave::put(acc + i, -(flip ? odd : even), swave::row(k, n, rec));
            flip ^= 1;
        }
        p = n;
    }
    voice.phase[0] = p;
    voice.odd = flip;
}
__attribute__((noinline)) void tone(opxy::Output output, const i32* acc, State& voice, i32 l1, i32 c2, i32 sub1, i32 sub2, u32 main) {
    const i32 g2 = swave::unity(c2);
    i32 integral = voice.chain.integral, held = voice.chain.held, high = voice.chain.high;
    u32 s0 = voice.sub[0], s1 = voice.sub[1];
    const u32 half = main >> 1, quarter = main >> 2;
    for (unsigned i = 0; i != swave::block; ++i) {
        integral += acc[i] - multiply(integral, l1);
        high += multiply(g2, integral - held) - multiply(c2, high);
        held = integral;
        const i32 v = high + multiply(md::sine(s0), sub1) + multiply(md::sine(s1), sub2);
        s0 += half;
        s1 += quarter;
        output[i] = swave::out(v, out_level);
    }
    voice.chain.integral = integral; voice.chain.held = held; voice.chain.high = high;
    voice.sub[0] = s0; voice.sub[1] = s1;
}
}

namespace {
inline u32 increments(const i32* p, opxy::Pitch pitch, u32* inc) {
    const u32 main = swave::base(pitch, p, TUNE);
    const i32 outer = multiply(md::positive(p[UNIW]), swave::width_most);
    inc[0] = main;
    inc[1] = md::transpose(main, outer);
    inc[2] = md::transpose(main, -outer);
    inc[3] = md::transpose(main, outer / 2);
    inc[4] = md::transpose(main, -(outer / 2));
    return main;
}
}

// Time passing while the voice is not rendered: the oscillators keep running.
inline void idle(State& voice, const i32* p, opxy::Pitch pitch, unsigned frames) {
    u32 inc[5];
    const u32 main = increments(p, pitch, inc);
    voice.odd ^= static_cast<u32>((static_cast<unsigned long long>(voice.phase[0]) + static_cast<unsigned long long>(inc[0]) * frames) >> 32) & 1;
    for (unsigned o = 0; o < 5; ++o) voice.phase[o] += inc[o] * frames;
    voice.sub[0] += (main >> 1) * frames;
    voice.sub[1] += (main >> 2) * frames;
}

inline void render(State& voice, Common&, opxy::Output output, const i32* p, opxy::Pitch pitch) {
    const i32 (*k)[swave::taps] = swave::kernel();
    u32 inc[5];
    const u32 main = increments(p, pitch, inc);
    const i32 unil = swave::of128(p[UNIL]);
    const i32 unix = multiply(swave::of128(p[UNIX]), unil);
    const i32 odd_h = swave::unit, even_h = swave::unit + multiply(swave::of128(p[SUBX]), subx_most);
    const i32 heights[4] = {multiply(unil, swave::unit), multiply(unil, swave::unit),
                            multiply(unix, swave::unit), multiply(unix, swave::unit)};
    const i32 sub1 = multiply(multiply(swave::of128(p[SUB1]), sub_most), swave::unit);
    const i32 sub2 = multiply(multiply(swave::of128(p[SUB2]), sub_most), swave::unit);
    const i32 oct = swave::octaves(main);
    const i32 l1 = swave::coefficient(md::transpose(corner1, swave::slope(oct, corner1_slope)));
    const i32 c2 = swave::coefficient(second_corner(oct));
    i32 acc[swave::block + swave::taps];
    swave::open(acc, voice.tail);
    main_steps(acc, voice, main, even_h, odd_h, k);
    for (unsigned o = 1; o < 5; ++o) {
        if (heights[o - 1]) steps(acc, voice.phase[o], inc[o], heights[o - 1], k);
        else voice.phase[o] += inc[o] * swave::block;
    }
    tone(output, acc, voice, l1, c2, sub1, sub2, main);
    swave::close(acc, voice.tail);
}
}

namespace swave_pulse {
struct State {
    u32 phase[3];      // main and the detuned pair
    u32 sub[2];
    u32 high_now;      // bit k: pulse k is in its high part
    i32 sweep;         // PWAD's sweep of PW / 128, Q31 of +-1 (wraps)
    u32 fresh;
    u32 lag;           // idle frames not yet a whole block of sweep
    i32 tail[swave::taps];
    swave::Chain chain;
};
namespace {
enum { UNIL, UNIW, SUB1, SUB2, PW, PWAD, PWRS, TUNE };
// The duty is 1% + 98% of w, w the triangle of PW / 128 + sweep (period 2).
// PWAD adds PWAD / 65536 to the sweep per 16 frames; PWRS clears it at a note.
// The pair is detuned half as far as SAW's.
const u32 duty_low = 42949673u;             // 1% of 2^32
const unsigned long long duty_span = 4209067950ull;   // 98% of 2^32
const u32 sweep_per_block = 131072u;        // 4 x 2^31 / 65536, per step of PWAD
const i32 sub_most = 1220844454;            // 4.548 / 8 in Q31: the subs' peak, 4.548 pulse heights
// The high-pass: 0.388 of the fundamental.
const i32 corner_ratio = 104152957;         // Q28
const i32 out_level = 0x28000000;
// A pulse that stops while high leaves its step in the integrator; the bound keeps that from wrapping.
const i32 integral_limit = 1 << 30;
}

inline void trigger(State& voice, Common&) { voice.fresh = 1; }
inline void reset(State& voice, Common&, u32) {
    voice.phase[0] = voice.phase[1] = voice.phase[2] = 0xffffffffu;
    voice.sub[0] = voice.sub[1] = 0;
    voice.high_now = 0;
    voice.sweep = 0;
    voice.fresh = 0;
    voice.lag = 0;
    for (unsigned i = 0; i < swave::taps; ++i) voice.tail[i] = 0;
    voice.chain.integral = voice.chain.held = voice.chain.high = 0;
}

namespace {
// Pulses: a step up at each wrap, down at the duty's edge.
__attribute__((noinline)) void pulses(i32* acc, u32& ph, u32& high_now, unsigned bit, u32 inc, u32 edge, i32 h,
                                      const i32 (*k)[swave::taps]) {
    const u32 rec = swave::reciprocal(inc);
    u32 p = ph, high = (high_now >> bit) & 1;
    for (unsigned i = 0; i != swave::block; ++i) {
        const u32 n = p + inc;
        if (n < p) {
            if (high) swave::put(acc + i, -h, swave::row(k, n - edge, rec));
            swave::put(acc + i, h, swave::row(k, n, rec));
            high = 1;
        }
        if (high && n >= edge) {
            swave::put(acc + i, -h, swave::row(k, n - edge, rec));
            high = 0;
        }
        p = n;
    }
    ph = p;
    high_now = (high_now & ~(1u << bit)) | (high << bit);
}
}

namespace {
inline u32 pulse_edge(const State& voice, const i32* p) {
    const i32 x = static_cast<i32>((swave::step127(p[PW]) << 24) + static_cast<u32>(voice.sweep));
    const i32 w = x < 0 ? (x == static_cast<i32>(0x80000000u) ? 0x7fffffff : -x) : x;
    return duty_low + static_cast<u32>((static_cast<unsigned long long>(w) * duty_span) >> 31);
}
inline u32 increments(const i32* p, opxy::Pitch pitch, u32* inc) {
    const u32 main = swave::base(pitch, p, TUNE);
    const i32 pair = multiply(md::positive(p[UNIW]), swave::width_most) / 2;
    inc[0] = main;
    inc[1] = md::transpose(main, pair);
    inc[2] = md::transpose(main, -pair);
    return main;
}
}

inline void idle(State& voice, const i32* p, opxy::Pitch pitch, unsigned frames) {
    u32 inc[3];
    const u32 main = increments(p, pitch, inc);
    for (unsigned o = 0; o < 3; ++o) voice.phase[o] += inc[o] * frames;
    voice.sub[0] += (main >> 1) * frames;
    voice.sub[1] += (main >> 2) * frames;
    voice.lag += frames;
    const u32 blocks = voice.lag / swave::block;
    voice.lag %= swave::block;
    voice.sweep = static_cast<i32>(static_cast<u32>(voice.sweep) + blocks * swave::step127(p[PWAD]) * sweep_per_block);
    const u32 e = pulse_edge(voice, p);
    voice.high_now = 0;
    if (swave::of128(p[UNIL]))
        for (unsigned o = 0; o < 3; ++o) voice.high_now |= static_cast<u32>(voice.phase[o] < e) << o;
}

inline void render(State& voice, Common&, opxy::Output output, const i32* p, opxy::Pitch pitch) {
    if (voice.fresh) {
        voice.fresh = 0;
        if (p[PWRS] >= 0x40000000) voice.sweep = 0;
    }
    const i32 (*k)[swave::taps] = swave::kernel();
    u32 inc[3];
    const u32 main = increments(p, pitch, inc);
    const i32 unil = multiply(swave::of128(p[UNIL]), swave::unit);
    const i32 height[3] = {swave::unit, unil, unil};
    const u32 edge = pulse_edge(voice, p);
    voice.sweep = static_cast<i32>(static_cast<u32>(voice.sweep) + swave::step127(p[PWAD]) * sweep_per_block);
    const i32 sub1 = multiply(multiply(swave::of128(p[SUB1]), sub_most), swave::unit) * 8;
    const i32 sub2 = multiply(multiply(swave::of128(p[SUB2]), sub_most), swave::unit) * 8;
    const i32 c = swave::coefficient(md::scale(main, corner_ratio)), g = swave::unity(c);
    i32 acc[swave::block + swave::taps];
    swave::open(acc, voice.tail);
    for (unsigned o = 0; o < 3; ++o) {
        if (height[o]) pulses(acc, voice.phase[o], voice.high_now, o, inc[o], edge, height[o], k);
        else { voice.phase[o] += inc[o] * swave::block; voice.high_now &= ~(1u << o); }
    }
    i32 level = voice.chain.integral, held = voice.chain.held, high = voice.chain.high;
    u32 s0 = voice.sub[0], s1 = voice.sub[1];
    const u32 half = main >> 1, quarter = main >> 2;
    for (unsigned i = 0; i != swave::block; ++i) {
        level += acc[i] - (level >> 16);
        level = level > integral_limit ? integral_limit : level < -integral_limit ? -integral_limit : level;
        high += multiply(g, level - held) - multiply(c, high);
        held = level;
        const i32 v = high + multiply(md::sine(s0), sub1) + multiply(md::sine(s1), sub2);
        s0 += half;
        s1 += quarter;
        output[i] = swave::out(v, out_level);
    }
    voice.chain.integral = level; voice.chain.held = held; voice.chain.high = high;
    voice.sub[0] = s0; voice.sub[1] = s1;
    swave::close(acc, voice.tail);
}
}

namespace swave_ens {
// Each of the four voices is one oscillator, summed and then chorused.
struct State {
    u32 phase[4];      // each at half its voice's pitch
    u32 armed;         // bit v: the second step of the cycle is still to come
    i32 tail[swave::taps];
    swave::Chain chain;
    chorus::Line chorus;
};
namespace {
enum { PCH2, PCH3, PCH4, WAVE, PW, CHRL, CHRW, TUNE };
// PCH2..4: 33 steps of an interval from the main oscillator, sorted, about 4
// values each: -12 .. +12 semitones with the just 6:5, 5:4, 4:3 and 3:2 either
// way beside the tempered ones, and off at 61..63.
const unsigned char step_of[128] = {
    0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8,
    8, 9, 9, 9, 9, 10, 10, 10, 10, 11, 11, 11, 11, 12, 12, 12, 12, 13, 13, 13, 13, 14, 14, 14, 14, 15, 15, 15, 15, 16, 16, 16,
    17, 17, 17, 17, 18, 18, 18, 18, 19, 19, 19, 19, 20, 20, 20, 20, 21, 21, 21, 21, 22, 22, 22, 22, 23, 23, 23, 23, 24, 24, 24, 25,
    25, 25, 25, 26, 26, 26, 26, 27, 27, 27, 27, 28, 28, 28, 28, 29, 29, 29, 29, 30, 30, 30, 30, 31, 31, 31, 31, 32, 32, 32, 32, 32,
};
const unsigned off_step = 16;
const i32 interval[33] = {   // Q16 octaves
    -65536, -60075, -54613, -49152, -43691, -38336, -38229, -32768, -27307, -27200, -21845, -21098, -17238, -16384, -10923, -5461,
    0, 5461, 10923, 16384, 17238, 21098, 21845, 27200, 27307, 32768, 38229, 38336, 43691, 49152, 54613, 60075, 65536,
};
// Each voice is one oscillator at half its pitch with two steps per cycle: B
// at the start (height b), A at the duty's fraction (height a), both of them
// the saw's direction at WAVE 0 and opposed at 127 (a pulse an octave down).
// PW sets the duty, 1% + 98% of PW / 128, so it shapes the saw too.
const u32 duty_low = 42949673u, duty_step = 32883343u;   // 1%, and 0.98 / 128 a step
const i32 a_slope = 10145518, b_slope = 57491493;        // 0.30236 and 1.71338 units
// The leaky integrator's corner: 82.9 Hz at middle C, rising as f0^1.0466;
// then a fixed high-pass at 5.66 Hz.
const u32 corner1 = 8073759u;
const i32 corner1_slope = 68592;
const i32 corner2 = 1731061;                  // Q31
const i32 out_level = 0x1c000000;
}

inline void trigger(State& voice, Common&) { chorus::trigger(voice.chorus); }
inline void reset(State& voice, Common&, u32) {
    for (unsigned v = 0; v < 4; ++v) voice.phase[v] = 0xffffffffu;
    voice.armed = 0;
    chorus::reset(voice.chorus);
    for (unsigned i = 0; i < swave::taps; ++i) voice.tail[i] = 0;
    voice.chain.integral = voice.chain.held = voice.chain.high = 0;
}

namespace {
__attribute__((noinline)) void two_steps(i32* acc, u32& ph, u32& armed, unsigned bit, u32 inc, u32 edge, i32 a, i32 b,
                                         const i32 (*k)[swave::taps]) {
    const u32 rec = swave::reciprocal(inc);
    u32 p = ph, wait = (armed >> bit) & 1;
    for (unsigned i = 0; i != swave::block; ++i) {
        const u32 n = p + inc;
        if (n < p) {
            if (wait) swave::put(acc + i, -a, swave::row(k, n - edge, rec));
            swave::put(acc + i, -b, swave::row(k, n, rec));
            wait = 1;
        }
        if (wait && n >= edge) {
            swave::put(acc + i, -a, swave::row(k, n - edge, rec));
            wait = 0;
        }
        p = n;
    }
    ph = p;
    armed = (armed & ~(1u << bit)) | (wait << bit);
}
}

namespace {
// Every voice's increment (one that is off at the main pitch, so its phase
// keeps moving); on[v] says whether voice v plays.
inline void increments(const i32* p, opxy::Pitch pitch, u32 inc[4], bool* on) {
    const u32 main = swave::base(pitch, p, TUNE);
    for (unsigned v = 0; v < 4; ++v) {
        u32 at = main;
        on[v] = true;
        if (v) {
            const unsigned s = step_of[swave::step127(p[PCH2 + v - 1])];
            if (s == off_step) on[v] = false;
            else at = md::transpose(main, interval[s]);
        }
        inc[v] = at >> 1;
    }
}
}

inline void idle(State& voice, const i32* p, opxy::Pitch pitch, unsigned frames) {
    u32 inc[4];
    bool on[4];
    increments(p, pitch, inc, on);
    for (unsigned v = 0; v < 4; ++v) voice.phase[v] += inc[v] * frames;
    const u32 edge = duty_low + swave::step127(p[PW]) * duty_step;
    voice.armed = 0;
    for (unsigned v = 0; v < 4; ++v) voice.armed |= static_cast<u32>(voice.phase[v] < edge) << v;
    chorus::idle(voice.chorus, frames, p[CHRL], p[CHRW]);
}

inline void render(State& voice, Common&, opxy::Output output, const i32* p, opxy::Pitch pitch) {
    const i32 (*k)[swave::taps] = swave::kernel();
    u32 inc[4];
    bool on[4];
    const u32 main = swave::base(pitch, p, TUNE);
    increments(p, pitch, inc, on);
    const u32 edge = duty_low + swave::step127(p[PW]) * duty_step;
    const i32 wave = swave::of128(p[WAVE]);
    const i32 a_h = swave::unit - multiply(wave, a_slope), b_h = swave::unit - multiply(wave, b_slope);
    const i32 oct = swave::octaves(main);
    const i32 l1 = swave::coefficient(md::transpose(corner1, swave::slope(oct, corner1_slope)));
    const i32 g2 = swave::unity(corner2);
    i32 acc[swave::block + swave::taps];
    swave::open(acc, voice.tail);
    for (unsigned v = 0; v < 4; ++v) {
        if (on[v])
            two_steps(acc, voice.phase[v], voice.armed, v, inc[v], edge, a_h, b_h, k);
        else {
            voice.phase[v] += inc[v] * swave::block;
            voice.armed &= ~(1u << v);
        }
    }
    i32 integral = voice.chain.integral, held = voice.chain.held, high = voice.chain.high;
    for (unsigned i = 0; i != swave::block; ++i) {
        integral += acc[i] - multiply(integral, l1);
        high += multiply(g2, integral - held) - multiply(corner2, high);
        held = integral;
        output[i] = swave::out(high, out_level);
    }
    voice.chain.integral = integral; voice.chain.held = held; voice.chain.high = high;
    swave::close(acc, voice.tail);
    chorus::process(voice.chorus, output, swave::block, p[CHRL], p[CHRW]);
}
}
}
