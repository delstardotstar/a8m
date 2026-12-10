#pragma once
// SID-6581: the sound, a module any engine can hold (docs/VOICES.md).
#include <opxy/audio.hpp>
#include "md_dsp.hpp"


// MNM SID: a Monomachine SID-6581-style oscillator, written from scratch in
// fixed point and fitted to the Monomachine's own behaviour
// (reference/fit_sid_6581.py). The eight controls follow the SID-6581 page,
// top row on the encoders and the bottom row as their alternates:
//   PW    PWAD  PWRS  WAVE
//   MOD   MSRC  MFRQ  TUNE
// One oscillator at the played pitch, and a second, the modulator, at MFRQ's
// frequency, the same on every key (or at the previous note's pitch, MSRC =
// PREV, or at another channel's pitch, MSRC = CH1-CH8). WAVE picks triangle,
// saw, pulse, the mixed wave or noise; MOD rings the triangles of the two, or syncs the modulator's wave to the oscillator,
// or both. Pulse width is symmetric about PW 64; PWAD sweeps it at a steady
// rate, from PW at each note when PWRS is on. The pulse is the Monomachine's
// comparator on the rising phase: low, then high for (1 - w) / 2 of the cycle
// (w = 0 at PW 0, 1 at PW 64) after a rise over 1/128 of it, so its mean is
// -w; at PW 64 only a thin spike is left. The edges are band-limited
// (polyBLEP); two biquads follow, standing in for the Monomachine's
// decimating filter: a -2.9 dB dip at 4.6 kHz and a resonant low-pass at
// 13 kHz.
namespace md {
namespace sid_6581 {
struct State {
    u32 phase;      // the oscillator, at the played pitch
    u32 mod_phase;  // the modulator
    u32 noise_phase;// noise's clock, 16 x the pitch
    i32 noise;      // the noise sample held, Q29
    u32 seed;
    u32 sweep;      // PWAD's offset to PW, 2^32 = 128 steps of PW
    u32 source;     // MSRC = PREV: the pitch of the note before this one
    u32 last;       // the pitch of the note started last, 0 before the first
    u32 owed;       // last is the next block's pitch: a replayed trigger renders the old pitch
    i32 held;       // the output one sample behind, with its edge corrections
    i32 x1, x2, m1, m2, y1, y2;   // the biquads' input, middle and output histories
    i32 ring_high;  // the ring product's high-pass
    u32 fresh;      // a note has started and render has not yet run
};
namespace {
using md::multiply;

enum { PW, PWAD, PWRS, WAVE, MOD, MSRC, MFRQ, TUNE };
enum { tri, saw, pulse, mix, noise_wave };
enum { off, ring, sync, ring_sync };

// Waves are Q29 inside: +-1 is +-2^29, a quarter of full scale at the output.
const i32 unit = 0x20000000;
// PWAD: the sweep's speed at PWAD 0, 16, ..., 127, per sample (2^32 = 128 PW steps):
// 40 steps a second at 16, 185 at 64, 332 at 127.
const i32 sweep_rate[9] = {0, 30436, 69243, 105006, 140768, 167400, 194793, 224468, 252622};
// TUNE: +-2 semitones, 1/32 of a semitone a step; Q16 octaves.
const i32 tune_span = 21674, tune_low = 10923;   // 127 steps of 1/384 octave
// MFRQ: the modulator at 2^((MFRQ - 32) / 32) x 261.6 Hz, 131 Hz .. 2 kHz, whatever
// the key or TUNE; Q16 octaves from middle C.
const u32 middle_c = 25479004u;
const i32 ratio_span = 260096, ratio_low = 65536;   // 127 steps of 1/32 octave
// The ring: (a + b + 1.1 HP(a b)) at 0.25, its product through a 200 Hz high-pass.
const i32 ring_level = 530428000, ring_product = 0x46666666, ring_highpass = 61190000;
// MIX: a 6581 pulse+saw combined wave, PW 0xB80, from the pulldown model
// (an average chip's fit), tabulated once.
const unsigned mix_pw = 0xb80;
const double mix_theta = 1.09394681, mix_top = 1.42332006, mix_pulse = 3.44251633;
const double mix_up = 0.0797301158, mix_down = 0.102444135;
// The biquads (RBJ, Q30: b0 b1 b2 a1 a2): peaking -2.9 dB at 4.6 kHz Q 0.6,
// low-pass at 13 kHz Q 1.1.
const i32 dip[5] = {959426628, -1063984259, 382613707, -1063984259, 268298511};
const i32 top[5] = {477462429, 954924858, 477462429, 415083293, 421024599};
// The pulse's rise: half of it, 1/256 of the cycle.
const u32 half_rise = 0x1000000u;

inline u32 step127(i32 slot) { return static_cast<u32>(md::positive(slot)) >> 24; }
inline u32 choice(i32 slot, u32 count) { return step127(slot) * count >> 7; }

// num / den in Q31 for num < den <= 2^31, by shifts and subtractions (no divide).
inline i32 fraction(u32 num, u32 den) {
    u32 r = 0;
    for (u32 i = 0; i < 31; ++i) {
        num <<= 1;
        r <<= 1;
        if (num >= den) { num -= den; r |= 1; }
    }
    return static_cast<i32>(r);
}

inline i32 triangle(u32 p) { return static_cast<i32>(((p & 0x80000000u) ? ~p : p) >> 1) - unit; }
inline i32 sawtooth(u32 p) { return unit - static_cast<i32>(p >> 2); }   // falling, as the Monomachine's
// The pulse: -unit, then `high` from `edge` to the cycle's end.
struct Pulse {
    u32 edge;
    i32 high;
};
inline i32 pulse_at(u32 p, const Pulse& pulse) { return p >= pulse.edge ? pulse.high : -unit; }

// The 4096 phases' MIX wave, Q29, DC removed. The firmware builds it at boot
// (init_tables: ~2 ms, too long for a render); hosts get it at first use.
inline const i32* mix_table() {
    static i32 table[4096];
    static bool built = false;
    if (built) return table;
    double weight[12][12], total[12];
    for (int i = 0; i < 12; ++i) {
        total[i] = 0;
        for (int j = 0; j < 12; ++j) {
            const int k = j > i ? j - i : i - j;
            weight[i][j] = j == i ? 0.0 : 1.0 / (1.0 + k * (j > i ? mix_up : mix_down));
            total[i] += weight[i][j];
        }
    }
    // Each bit's zero-weight share splits into its low and high six raw bits.
    double part[12][2][64];
    for (int i = 0; i < 12; ++i)
        for (int half = 0; half < 2; ++half)
            for (unsigned m = 0; m < 64; ++m) {
                double zero = 0;
                for (int k = 0; k < 6; ++k) {
                    const int j = half * 6 + k;
                    if (j == i) continue;
                    zero += weight[i][j] * (1.0 - ((m >> k) & 1 ? (j == 11 ? mix_top : 1.0) : 0.0));
                }
                part[i][half][m] = zero;
            }
    unsigned top8[4096];
    double sum = 0;
    for (unsigned a = 0; a < 4096; ++a) {
        unsigned out = 0;
        if (a >= mix_pw) {
            for (int i = 0; i < 12; ++i) {
                if (!((a >> i) & 1)) continue;
                const double zero = part[i][0][a & 63] + part[i][1][a >> 6];
                // One entry sits 1e-6 from the threshold: keep double.
                if (1.0 - (zero - mix_pulse) / total[i] > mix_theta) out |= 1u << i;
            }
        }
        top8[a] = out >> 4;
        sum += top8[a];
    }
    const double mean = sum / 4096;
    for (unsigned a = 0; a < 4096; ++a)
        table[a] = static_cast<i32>((top8[a] - mean) * 2.0 * unit / 255.0);
    built = true;
    return table;
}
inline i32 mixed(u32 p) { return mix_table()[p >> 20]; }

inline i32 wave_at(u32 wave, u32 p, const Pulse& duty) {
    switch (wave) {
    case tri: return triangle(p);
    case saw: return sawtooth(p);
    case pulse: return pulse_at(p, duty);
    default: return mixed(p);
    }
}

// A band-limited step of height h, x (Q31) of a sample before this one: the
// corrections to this sample and the one before it (polyBLEP).
inline void blep(i32 h, i32 x, i32& now, i32& before) {
    const i32 rest = md::one - x;
    now -= multiply(opxy::q31::half(h), multiply(rest, rest));
    before += multiply(opxy::q31::half(h), multiply(x, x));
}

inline i32 biquad(const i32* c, i32 x, i32 x1, i32 x2, i32 y1, i32 y2) {
    const long long acc = static_cast<long long>(c[0]) * x + static_cast<long long>(c[1]) * x1 +
                          static_cast<long long>(c[2]) * x2 - static_cast<long long>(c[3]) * y1 -
                          static_cast<long long>(c[4]) * y2;
    return static_cast<i32>(acc >> 30);
}
}

inline void init_tables() { mix_table(); }

inline void reset(State& s, Common&, u32 owner) {
    s.phase = s.mod_phase = s.noise_phase = 0;
    s.noise = 0;
    s.seed = 0x9e3779b9u ^ (owner * 0x85ebca6bu);
    s.sweep = 0;
    s.source = s.last = s.owed = 0;
    s.held = s.x1 = s.x2 = s.m1 = s.m2 = s.y1 = s.y2 = s.ring_high = 0;
    s.fresh = 0;
}

inline void trigger(State& s, Common&) { s.fresh = 1; }

// The pulse for PW plus the sweep: `apart` = (1 - w) of 2^31, the high part
// of the cycle. The rise as a step at its middle, with its area: near w = 1
// it is cut short by the cycle's end, which then holds only part of it.
inline Pulse pulse_of(i32 pw, u32 sweep) {
    const u32 width = (static_cast<u32>(multiply(md::positive(pw), 0x7f000000)) << 1) + sweep;   // 2^32 = 128
    const u32 apart = width >= 0x80000000u ? width - 0x80000000u : 0x80000000u - width;
    Pulse duty;
    if (apart >= half_rise) {
        duty.edge = 0u - apart;
        duty.high = unit;
    } else {
        duty.edge = 0u - ((apart + half_rise) >> 1);
        duty.high = static_cast<i32>(apart << 5);   // unit x apart / half_rise
    }
    return duty;
}

inline void render(State& s, Common& common, opxy::Output out, const i32* slots, opxy::Pitch pitch) {
    // PWRS: the sweep starts from PW at each note; a note landing inside the
    // block (common.trigger_at) restarts it from that frame.
    const bool restart = s.fresh && step127(slots[PWRS]) >= 64;
    const unsigned bend = restart ? common.trigger_at : opxy::block_frames;
    if (s.owed) {
        s.owed = 0;
        if (!s.last) s.source = pitch[0];
        s.last = pitch[0];
    }
    if (s.fresh) {
        s.source = s.last ? s.last : pitch[0];
        if (common.trigger_at) s.owed = 1;
        else s.last = pitch[0];
    }
    s.fresh = 0;
    if (restart && !bend) s.sweep = 0;
    const u32 wave = choice(slots[WAVE], 5), mod = choice(slots[MOD], 4);
    const i32 tune = multiply(md::positive(slots[TUNE]), tune_span) - tune_low;
    const u32 inc = md::transpose(pitch[0], tune);
    // MSRC: 56-63 PREV, 64-127 CH1-CH8 (the engine's source_pitch, 0 for none), else MFRQ's.
    const u32 pick = step127(slots[MSRC]);
    const u32 mod_inc = pick >= 64 && common.source_pitch ? common.source_pitch
        : pick >= 56 && pick < 64 ? s.source
        : md::transpose(middle_c, multiply(md::positive(slots[MFRQ]), ratio_span) - ratio_low);
    // PW: symmetric about 64.
    const i32 rate = md::table9(sweep_rate, slots[PWAD]);
    if (rate) s.sweep += static_cast<u32>(rate) * opxy::block_frames;
    else s.sweep = 0;
    Pulse duty = pulse_of(slots[PW], s.sweep);
    if (bend < opxy::block_frames) s.sweep = rate ? static_cast<u32>(rate) * opxy::block_frames : 0;
    const Pulse restarted = pulse_of(slots[PW], s.sweep);

    const bool synced = mod == sync || mod == ring_sync, ringing = mod == ring || mod == ring_sync;
    // The wave heard: the oscillator's, or the modulator's when it is synced.
    const u32 heard_inc = synced ? mod_inc : inc;
    const u32 noise_inc = heard_inc < 0x10000000u ? heard_inc << 4 : 0;
    const i32 level = ringing ? ring_level : md::one;

    for (unsigned i = 0; i < opxy::block_frames; ++i) {
        if (i == bend) duty = restarted;
        i32 now = 0, before = 0;
        const u32 p = s.phase + inc;
        const bool wrapped = p < s.phase;
        s.phase = p;
        i32 x = 0;   // how far past the oscillator's wrap this sample is, Q31
        if (wrapped) x = fraction(p, inc);
        u32 q;       // the heard wave's phase
        if (synced) {
            const u32 free = s.mod_phase + mod_inc;
            q = free;
            if (wrapped) {
                // The sync restarts the heard wave half way through its cycle; rung, at its start.
                q = (ringing ? 0u : 0x80000000u) + (static_cast<u32>(multiply(static_cast<i32>(mod_inc >> 1), x)) << 1);
                if (!ringing && wave != noise_wave) blep(wave_at(wave, q, duty) - wave_at(wave, free, duty), x, now, before);
            }
            s.mod_phase = q;
        } else {
            q = p;
            s.mod_phase += mod_inc;
        }
        const u32 last = q - heard_inc;   // the heard wave's phase a sample ago, unless reset
        i32 v;
        if (ringing) {
            // The triangles of the heard wave and the other oscillator, rung.
            const i32 a = triangle(q), b = triangle(synced ? p : s.mod_phase);
            const i32 product = md::gain(multiply(a, b), 2);
            s.ring_high += multiply(product - s.ring_high, ring_highpass);
            v = a + b + multiply(product - s.ring_high, ring_product) * 2;
        } else if (wave == noise_wave) {
            const u32 n = s.noise_phase + noise_inc;
            if (!noise_inc || n < s.noise_phase) {
                md::noise(s.seed);
                s.noise = static_cast<i32>(s.seed >> 2) - unit;
            }
            s.noise_phase = n;
            v = s.noise;
        } else {
            v = wave_at(wave, q, duty);
            // The heard wave's own edges, when the sync did not just reset it.
            const bool own = !(synced && wrapped) && q < last;   // it wrapped by itself
            if (wave == saw && own) blep(2 * unit, fraction(q, heard_inc), now, before);
            if (wave == pulse) {
                const i32 rise = duty.high + unit;
                if (own) blep(-rise, fraction(q, heard_inc), now, before);
                if (!(synced && wrapped) && q - duty.edge < heard_inc) blep(rise, fraction(q - duty.edge, heard_inc), now, before);
            }
        }
        v = multiply(v, level) + now;
        const i32 sample = s.held + before;
        s.held = v;
        const i32 m = biquad(dip, sample, s.x1, s.x2, s.m1, s.m2);
        const i32 y = biquad(top, m, s.m1, s.m2, s.y1, s.y2);
        s.x2 = s.x1;
        s.x1 = sample;
        s.m2 = s.m1;
        s.m1 = m;
        s.y2 = s.y1;
        s.y1 = y;
        out[i] = md::finish(y);
    }
}
}
}
