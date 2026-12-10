// DP-WAVE, DP-DDRW and DP-DENS (the WAVE family): the Monomachine's wave machines. Their own file,
// not an MNMD module: they read a channel's wave list (voices.h wave_set), run on blocks of 16
// frames and in float, where MNMD's voices are 64-frame Q31. DP-DENS shares SW-ENS's interval law
// and chorus (swave.hpp, ens_chorus.hpp).
//
// The structure and the filter constants follow the Monomachine's measured behaviour: WAVE's parallel
// filter, the banks' half-band decimator, the 5-tap 32-phase interpolator, the bit-reduction and
// crossfade laws, the read-window rules. Two tables are generated from stated laws instead of copied
// (fw/tools/dprolaws.py): the interpolator kernel (Kaiser-windowed sinc) and the bit-reduction gains.
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include <opxy/audio.hpp>
#include "md_dsp.hpp"
#include "md_kit.hpp"
#include "swave.hpp"
#include "dpro_laws.h"
extern "C" {
#include "voices.h"
#include "wavecvt.h"
}

namespace {
using opxy::i32;
using opxy::u32;
typedef unsigned long long u64;
typedef long long i64;

const unsigned block = 16;
// The Monomachine's pitch stage is 0.18 cent flat; the harmonics of a rich wave keep their bins only if ours is too.
// Measured: -6.55 Q16 octaves net of the exp2 table's own 0.07 cent, as -6 and a trim of 6 / 2^20. The trim is a
// fit to one case (the oxford-wave-wpm envelope at its note), not a law of the Monomachine's pitch stage, and
// is not known to hold at other notes or WPM settings; inaudible (0.01 cent).
const i32 pitch_offset = -6;
inline u32 flat(u32 inc) { return inc - static_cast<u32>((static_cast<u64>(inc) * 6) >> 20); }

inline i32 q31(unsigned v) { return v >= 127 ? 0x7fffffff : static_cast<i32>(v * 16909320u); }
inline i32 tune_of(unsigned v) { return md::swave::tune(q31(v)); }

// Four floats that stay in a vector register through a block; lanes add to the value when summed.
#ifdef __ARM_NEON
typedef float32x4_t V4;
inline V4 v_zero() { return vdupq_n_f32(0); }
inline V4 v_load(const float* p) { return vld1q_f32(p); }
inline void v_store(float* p, V4 a) { vst1q_f32(p, a); }
inline V4 v_mla(V4 acc, V4 a, float s) { return vmlaq_n_f32(acc, a, s); }
inline V4 v_mul(V4 a, float s) { return vmulq_n_f32(a, s); }
inline V4 v_sub(V4 a, V4 b) { return vsubq_f32(a, b); }
inline V4 v_mulv(V4 a, V4 b) { return vmulq_f32(a, b); }
inline V4 v_mlav(V4 acc, V4 a, V4 b) { return vmlaq_f32(acc, a, b); }
inline V4 v_frac(u32 f24) { return vcvtq_n_f32_u32(vdupq_n_u32(f24), 24); }
inline float v_sum(V4 a) {
    const float32x2_t h = vadd_f32(vget_low_f32(a), vget_high_f32(a));
    return vget_lane_f32(vpadd_f32(h, h), 0);
}
#else
struct V4 { float x[4]; };
inline V4 v_zero() { return V4{{0, 0, 0, 0}}; }
inline V4 v_load(const float* p) { return V4{{p[0], p[1], p[2], p[3]}}; }
inline void v_store(float* p, V4 a) { for (int i = 0; i < 4; ++i) p[i] = a.x[i]; }
inline V4 v_mla(V4 acc, V4 a, float s) { for (int i = 0; i < 4; ++i) acc.x[i] += a.x[i] * s; return acc; }
inline V4 v_mul(V4 a, float s) { for (int i = 0; i < 4; ++i) a.x[i] *= s; return a; }
inline V4 v_sub(V4 a, V4 b) { for (int i = 0; i < 4; ++i) a.x[i] -= b.x[i]; return a; }
inline V4 v_mulv(V4 a, V4 b) { for (int i = 0; i < 4; ++i) a.x[i] *= b.x[i]; return a; }
inline V4 v_mlav(V4 acc, V4 a, V4 b) { for (int i = 0; i < 4; ++i) acc.x[i] += a.x[i] * b.x[i]; return acc; }
inline V4 v_frac(u32 f24) { const float f = static_cast<float>(f24) * (1.0f / 16777216.0f); return V4{{f, f, f, f}}; }
inline float v_sum(V4 a) { return (a.x[0] + a.x[1]) + (a.x[2] + a.x[3]); }
#endif

// n a multiple of 4.
inline void to_float(float* d, const i32* s, unsigned n, float scale) {
#ifdef __ARM_NEON
    for (unsigned i = 0; i < n; i += 4) vst1q_f32(d + i, vmulq_n_f32(vcvtq_f32_s32(vld1q_s32(s + i)), scale));
#else
    for (unsigned i = 0; i < n; ++i) d[i] = static_cast<float>(s[i]) * scale;
#endif
}
// d = a + (f - a) w over n points (a multiple of 4), the points 16-bit.
inline void blend16(float* d, const int16_t* a, const int16_t* f, unsigned n, float w) {
#ifdef __ARM_NEON
    for (unsigned i = 0; i < n; i += 4) {
        const float32x4_t x = vcvtq_f32_s32(vmovl_s16(vld1_s16(a + i))), y = vcvtq_f32_s32(vmovl_s16(vld1_s16(f + i)));
        vst1q_f32(d + i, vmlaq_n_f32(x, vsubq_f32(y, x), w));
    }
#else
    for (unsigned i = 0; i < n; ++i) d[i] = a[i] + (f[i] - a[i]) * w;
#endif
}
inline void points16(float* d, const int16_t* a, unsigned n) {
#ifdef __ARM_NEON
    for (unsigned i = 0; i < n; i += 4) vst1q_f32(d + i, vcvtq_f32_s32(vmovl_s16(vld1_s16(a + i))));
#else
    for (unsigned i = 0; i < n; ++i) d[i] = a[i];
#endif
}

constexpr float word(i32 w) { return static_cast<float>(w) * (1.0f / 8388608.0f); }   // a 24-bit signed fraction

// ---- Decimating half-band of the bank machines ----------------------------
// Two paths of first-order all-passes in z^-2 (even samples: 3, odd samples: 4), averaged; 88.2 kHz to
// 44.1 kHz, DC gain 1, -3.01 dB at 22.05 kHz, power-complementary. The output is one frame late.
const float hb_even[3] = {word(0x1583e8), word(0x4092ff), word(0x66e24c)};
const float hb_odd[4] = {word(0x05da6b), word(0x2a8f65), word(0x54e3ce), word(0x778898)};
struct Halfband {
    float xe[3], ye[3], xo[4], yo[4];
    float last;
};
inline void hb_clear(Halfband& h) {
    for (unsigned i = 0; i < 3; ++i) h.xe[i] = h.ye[i] = 0;
    for (unsigned i = 0; i < 4; ++i) h.xo[i] = h.yo[i] = 0;
    h.last = 0;
}
inline float hb_pair(Halfband& h, float e, float o) {
    for (unsigned i = 0; i < 3; ++i) {
        const float y = hb_even[i] * (e - h.ye[i]) + h.xe[i];
        h.xe[i] = e;
        h.ye[i] = e = y;
    }
    for (unsigned i = 0; i < 4; ++i) {
        const float y = hb_odd[i] * (o - h.yo[i]) + h.xo[i];
        h.xo[i] = o;
        h.yo[i] = o = y;
    }
    return 0.5f * (e + o);
}
// The block's 32 inputs at 88.2 kHz to its 16 outputs.
inline void hb_block(Halfband& h, const float* x, float* out) {
    float prev = h.last;
    for (unsigned k = 0; k < block; ++k) {
        out[k] = prev;
        prev = hb_pair(h, x[2 * k], x[2 * k + 1]);
    }
    h.last = prev;
}

// ---- WAVE ----------------------------------------------------------------

// The clipped table value, in units of 1024 = full scale, goes through three recursions in parallel at
// 176.4 kHz (poles 0.97554 at +-14582 Hz, 0.92675 at +-9526 Hz, 0.90120 real), all fed g x. One output
// per 4 inputs combines the states after inputs 4f+1 and 4f+2, x 32 (the Monomachine's output shift).
const float wv_g = word(0x6186) * (1.0f / 1024.0f);   // per unit of a 12-bit point
alignas(16) const float wv_a1[4] = {-2 * word(static_cast<i32>(0x939958) - 0x1000000), -2 * word(static_cast<i32>(0x9023ec) - 0x1000000),
                                    -2 * word(static_cast<i32>(0xc652ad) - 0x1000000), 0};
alignas(16) const float wv_a2[4] = {2 * word(0x3ce85f), 2 * word(0x36f789), 0, 0};   // subtracted
alignas(16) const float wv_out1[4] = {32 * word(static_cast<i32>(0xf9f156) - 0x1000000), 32 * word(0x11b451), 0, 0};
alignas(16) const float wv_out2[4] = {32 * word(0x04d33e), 32 * word(static_cast<i32>(0xee4baf) - 0x1000000), 32 * word(0x0d1e2d), 0};

enum { W_WAVE, W_WP, W_WPM, W_WPRS, W_SYNC, W_SFRQ, W_TUNE, W_N };

struct WaveState {
    const wave_set* ws;
    u64 pos;
    u32 sweep, count;
    i32 pitch, source;
    unsigned ctl[W_N];
    alignas(16) float v[4], vp[4];
    float out[block];
    unsigned at;
};

void wave_init(void* p) {
    WaveState& w = *static_cast<WaveState*>(p);
    w.ws = 0;
    w.pos = 0;
    w.sweep = 0;
    w.count = 0;
    w.pitch = 0;
    w.source = static_cast<i32>(0x80000000u);
    for (unsigned i = 0; i < W_N; ++i) w.ctl[i] = 0;
    w.ctl[W_WPRS] = 96;
    w.ctl[W_TUNE] = 64;
    for (unsigned i = 0; i < 4; ++i) w.v[i] = w.vp[i] = 0;
    w.at = block;
}
void wave_set_control(void* p, unsigned i, unsigned v) {
    if (i < W_N) static_cast<WaveState*>(p)->ctl[i] = v;
}
void wave_trigger(void* p) {
    WaveState& w = *static_cast<WaveState*>(p);
    w.count = 0;
    if (w.ctl[W_WPRS] >= 64) w.sweep = 0;
}
void wave_set_pitch(void* p, i32 oct) { static_cast<WaveState*>(p)->pitch = oct; }
void wave_set_source(void* p, i32 oct) { static_cast<WaveState*>(p)->source = oct; }
void wave_set_waves(void* p, const wave_set* ws) {
    static_cast<WaveState*>(p)->ws = ws && ws->kind == WS_WAVE && ws->count && ws->wave ? ws : 0;
}

void wave_idle(void* p, unsigned blocks) {
    WaveState& w = *static_cast<WaveState*>(p);
    w.sweep = (w.sweep + w.ctl[W_WPM] * 64u * blocks * (32 / block)) & 0xffffffu;
}

void wave_block(WaveState& w) {
    const wave_set* ws = w.ws;
    if (!ws) {
        for (unsigned i = 0; i < block; ++i) w.out[i] = 0;
        return;
    }
    const u32 inc = flat(md::transpose(md::kit::middle_c, w.pitch + pitch_offset + tune_of(w.ctl[W_TUNE])));
    const u64 step = static_cast<u64>(inc) << (ws->octave ? 7 : 6);

    // Sync: reset the phase every K blocks, K = floor(5512.5 / f master).
    const unsigned sync = w.ctl[W_SYNC], sfrq = w.ctl[W_SFRQ];
    const bool has_source = w.source != static_cast<i32>(0x80000000u);
    if (sync >= 43 && (sfrq || (sync >= 86 && has_source))) {
        u32 master;
        if (sync >= 86 && has_source)
            master = md::transpose(md::kit::middle_c, w.source);
        else
            master = md::transpose(md::kit::middle_c, -196608 + static_cast<i32>(sfrq) * 1664);
        u32 k = master ? 536870912u / master : 1u;
        k = k ? k : 1u;
        if (++w.count >= k) {
            w.count = 0;
            w.pos = 0;
        }
    }
    w.sweep = (w.sweep + w.ctl[W_WPM] * 64u) & 0xffffffu;
    u32 x = ((w.ctl[W_WP] << 16) + w.sweep) & 0xffffffu;
    if (x > 0x7fffffu) x = 0xffffffu - x;
    const unsigned lim = 512 + (x >> 14);
    const u64 limit = static_cast<u64>(lim) << 32;
    const unsigned index = w.ctl[W_WAVE] >> 2;
    const int16_t* a = ws->wave + index * WAVE_POINTS;
    const int16_t* b = a + WAVE_POINTS;

    u64 pos = w.pos;
    i32 raw[block * 4];
    float in[block * 4];
    const i64 clip = static_cast<i64>(1024) << 12;
    for (unsigned r = 0; r < block * 4; ++r) {
        const unsigned i = static_cast<unsigned>(pos >> 32);
        const i32 f24 = static_cast<i32>(static_cast<u32>(pos) >> 8);
        const i32 s0 = i < WAVE_POINTS ? a[i] : b[i - WAVE_POINTS];
        // Words hold two points: the partner wraps when its word is at or past the window's last whole word.
        unsigned j = i + 1;
        if ((i >> 1) + (i & 1) >= (lim >> 1)) j -= WAVE_POINTS;
        const i32 s1 = j < WAVE_POINTS ? a[j] : b[j - WAVE_POINTS];
        i64 v = ((static_cast<i64>(s0) << 24) + static_cast<i64>(s1 - s0) * f24) >> 12;   // 12-bit points, 12 fractional bits
        v = v > clip ? clip : v < -clip ? -clip : v;
        raw[r] = static_cast<i32>(v);
        pos += step;
        if (pos >= limit) pos -= static_cast<u64>(WAVE_POINTS) << 32;
    }
    w.pos = pos;
    to_float(in, raw, block * 4, 1.0f / 4096.0f);

    const V4 g = v_load(wv_a1), h = v_load(wv_a2), o1 = v_load(wv_out1), o2 = v_load(wv_out2);
    const float gl[4] = {wv_g, wv_g, wv_g, 0};
    const V4 gv = v_load(gl);
    V4 v = v_load(w.v), vp = v_load(w.vp), s1 = v_zero();
    for (unsigned r = 0; r < block * 4; ++r) {
        V4 n = v_mul(gv, in[r]);
        n = v_mlav(n, g, v);
        n = v_sub(n, v_mulv(h, vp));
        vp = v;
        v = n;
        if ((r & 3) == 1) s1 = v;
        if ((r & 3) == 2) w.out[r >> 2] = v_sum(v_mlav(v_mulv(o1, s1), o2, v));
    }
    v_store(w.v, v);
    v_store(w.vp, vp);
}

void wave_render(void* p, float* out, unsigned frames) {
    WaveState& w = *static_cast<WaveState*>(p);
    while (frames) {
        if (w.at == block) {
            wave_block(w);
            w.at = 0;
        }
        unsigned n = block - w.at;
        n = n < frames ? n : frames;
        for (unsigned i = 0; i < n; ++i) out[i] = w.out[w.at + i];
        out += n;
        frames -= n;
        w.at += n;
    }
}

// ---- Bank reading (DDRW, DENS) -------------------------------------------

// The 5-tap, 32-phase interpolator: per phase the taps at its grid point and their slope to the next;
// the output is base . s + f slope . s with f the position's fraction of a phase. The kernel is the
// law of dpro_laws.h (stored negated: the polarity inversion of DDRW and DENS).
struct Tables {
    alignas(16) float base[32][8], slope[32][8];
    bool ready;
};
Tables tab;
void init_tables() {
    if (tab.ready) return;
    for (unsigned k = 0; k < 32; ++k)
        for (unsigned j = 0; j < 8; ++j) {
            tab.base[k][j] = tab.slope[k][j] = 0;
            if (j >= 5) continue;
            const int m0 = static_cast<int>(32 * j) - 48 - static_cast<int>(k);
            const int m1 = m0 - 1;
            const float a = dpro_kernel[m0 < 0 ? -m0 : m0], b = dpro_kernel[m1 < 0 ? -m1 : m1];
            tab.base[k][j] = a;
            tab.slope[k][j] = b - a;
        }
    tab.ready = true;
}

// Level samples copied for one stream and block: 32 outputs of a step below 1, 5 taps.
const unsigned scratch_n = 48;

// pos: the output's position in the scratch, 32 fractional bits.
inline V4 interp(const float* s, u64 pos) {
    const unsigned ip = static_cast<unsigned>(pos >> 32);
    const u32 u = static_cast<u32>(pos);
    const unsigned k = u >> 27;
    const float* x = s + ip;
    V4 a = v_mulv(v_load(tab.base[k]), v_load(x));
    a = v_mlav(a, v_load(tab.base[k] + 4), v_load(x + 4));
    V4 b = v_mulv(v_load(tab.slope[k]), v_load(x));
    b = v_mlav(b, v_load(tab.slope[k] + 4), v_load(x + 4));
    return v_mlav(a, b, v_frac((u << 5) >> 8));
}

// A stream's read: the scratch copy starts at level sample `from` (any integer, wrapped by the level) and
// the first output sits `frac` after it; successive outputs are `step` apart (level samples, 32 fractional bits).
struct Read {
    i64 from;
    u64 frac, step;
    unsigned count;
};
// `ph`: the oscillator's phase (a cycle in 32 bits); the read starts `back` (32 fractional bits) before it.
// Callers use 1.5 level samples (3 << 31). That is verified against the harness's reference renders (the
// multi-level DENS cases fail at 0.5); the study document's -0.5 uses a phase origin not yet reconciled with it.
inline Read read_at(u32 ph, unsigned level, u32 inc, u64 back) {
    const unsigned ln = 10 - level;
    const i64 start = static_cast<i64>(static_cast<u64>(ph) << ln) - static_cast<i64>(back);
    Read r;
    r.from = start >> 32;
    r.frac = static_cast<u32>(start);
    r.step = static_cast<u64>(inc) << (ln - 1);
    r.count = static_cast<unsigned>((r.frac + 31 * r.step) >> 32) + 6;
    if (r.count > scratch_n) r.count = scratch_n;
    return r;
}
inline u32 fx31(float x) { return x >= 1.0f ? 0x7fffffffu : static_cast<u32>(x * 2147483648.0f); }
inline float step_f(u64 step) { return static_cast<float>(static_cast<u32>(step >> 1)) * 2.0f; }
inline void pad(float* s, unsigned count) {
    for (unsigned i = 0; i < 8; ++i) s[count + i] = 0;
}

// The level of a phase increment (level-0 points per 88.2 kHz step) and its
// position in the octave: m in [0.5, 1).
inline void level_of(float inc, unsigned& level, float& m) {
    union { float f; u32 u; } v = {inc};
    const int e = static_cast<int>((v.u >> 23) & 255u) - 126;
    level = e < 0 ? 0u : e > 8 ? 8u : static_cast<unsigned>(e);
    v.u = (v.u & 0x007fffffu) | 0x3f000000u;
    m = v.f;
}
inline float fade_weight(float m) {
    const float w = (m - 0.9375f) * 16.0f;
    return w < 0 ? 0 : w > 1 ? 1 : w;
}

inline int fade_point(const bank_slot* s, unsigned level, unsigned i) {
    const unsigned off = bank_level_off[level - 1] + 2 * i;
    return static_cast<int16_t>((s->fade[off] << 8) | s->fade[off + 1]);
}

// ---- DDRW ----------------------------------------------------------------

enum { D_WAV1, D_MIX, D_WAV2, D_TIME, D_BR1, D_WID, D_BR2, D_TUNE, D_N };

const float ddrw_gain = 2.64f / 8388608.0f;   // 4 x 0.66, per unit of a 24-bit bank word
const float fade_done = 8388352.0f / 8388608.0f;   // 0x7fff00: the fade position where a new wave may start

struct Osc {
    u64 phase;
    unsigned cur, old;
    float x;
};

struct DdrwState {
    const wave_set* ws;
    i32 pitch;
    u32 bpm10;
    unsigned ctl[D_N];
    Osc osc[2];
    float mix;
    bool primed;
    unsigned nslots;
    Halfband hb;
    float scr[2][scratch_n + 8];
    V4 res[2][2 * block];
    float out[block];
    unsigned at;
};

void ddrw_init(void* p) {
    DdrwState& w = *static_cast<DdrwState*>(p);
    init_tables();
    w.ws = 0;
    w.pitch = 0;
    w.bpm10 = 1200;
    for (unsigned i = 0; i < D_N; ++i) w.ctl[i] = 0;
    w.ctl[D_MIX] = 64;
    w.ctl[D_TUNE] = 64;
    for (unsigned o = 0; o < 2; ++o) w.osc[o] = Osc{0, 0, 0, 1.0f};
    w.mix = 0;
    w.primed = false;
    w.nslots = 0;
    hb_clear(w.hb);
    w.at = block;
}
void ddrw_set_control(void* p, unsigned i, unsigned v) {
    if (i < D_N) static_cast<DdrwState*>(p)->ctl[i] = v;
}
void nop_trigger(void*) {}
void dens_trigger(void* p);
void ddrw_set_pitch(void* p, i32 oct) { static_cast<DdrwState*>(p)->pitch = oct; }
void ignore_source(void*, i32) {}
void ddrw_set_waves(void* p, const wave_set* ws) {
    DdrwState& w = *static_cast<DdrwState*>(p);
    ws = ws && ws->kind == WS_BANK && ws->count && ws->bank ? ws : 0;
    // A list that shrank (or came from nothing) re-primes: the oscillators start on their slots, not fade from one that is gone.
    if (!ws || !w.nslots || ws->count < w.nslots) w.primed = false;
    w.ws = ws;
    w.nslots = ws ? ws->count : 0;
}
void ddrw_set_tempo(void* p, u32 bpm10) { static_cast<DdrwState*>(p)->bpm10 = bpm10 ? bpm10 : 1200; }
void no_tempo(void*, u32) {}

// The crossfade's advance per 16-frame block, as a fraction of the whole fade. The Monomachine's rate
// follows the sequencer's tempo word (BPM x 24): a full fade lasts TIME + 1 sixty-fourth notes; TIME 0
// is one block.
inline float fade_rate(unsigned time, u32 bpm10) {
    if (!time) return 1.0f;
    bpm10 = bpm10 < 10 ? 10 : bpm10 > 9990 ? 9990 : bpm10;   // 1..999 BPM: an audio-rate clock must not wrap the product
    const u64 tempo = (static_cast<u64>(bpm10) * 24 + 5) / 10;
    const u64 table = 8388608u / (time + 1);
    const u64 r = (tempo * table * 138512u) >> 35;
    return r >= 0x7fffffu ? 1.0f : static_cast<float>(static_cast<u32>(r)) * (1.0f / 8388608.0f);
}

// The stream's level samples as the bit-reduced words: the crossfade's blend of the two waves' words
// (the fade position, 31 fractional bits, ramping `dx` a sample), then the quantiser, both floored.
// BR 0 is not a bypass.
inline void prep_ddrw(float* s, const Read& rd, const bank_slot* cur, const bank_slot* old, unsigned level, bool fading, u32 x0,
                      u32 dx, unsigned br) {
    const unsigned off = bank_level_off[level], mask = (1u << (10 - level)) - 1;
    const i64 g1 = dpro_br_g1[br], g0 = dpro_br_g0[br];
    i32 word[scratch_n + 8];
    for (unsigned j = 0; j < rd.count; ++j) {
        const unsigned i = off + ((static_cast<u32>(rd.from + j)) & mask);
        i32 x = cur->pt[i] * 256 + cur->fade[i];
        if (fading) {
            const u64 t = x0 + static_cast<u64>(dx) * j;
            const i32 o = old->pt[i] * 256 + old->fade[i];
            x = o + static_cast<i32>((static_cast<i64>(x - o) * static_cast<i64>(t < 0x7fffffffull ? t : 0x7fffffffull)) >> 31);
        }
        const i64 q = (g1 * x) >> 23;
        word[j] = static_cast<i32>((q * g0) >> 1);
    }
    for (unsigned j = rd.count; j < ((rd.count + 3) & ~3u); ++j) word[j] = 0;
    to_float(s, word, (rd.count + 3) & ~3u, 1.0f);
    pad(s, rd.count);
}

void ddrw_block(DdrwState& w) {
    const wave_set* ws = w.ws;
    if (!ws) {
        for (unsigned i = 0; i < block; ++i) w.out[i] = 0;
        return;
    }
    const u32 base = flat(md::transpose(md::kit::middle_c, w.pitch + pitch_offset + tune_of(w.ctl[D_TUNE])));
    const unsigned mixv = w.ctl[D_MIX];
    float tri = 1.0f - (mixv / 64.0f - 1.0f) * (mixv >= 64 ? 1.0f : -1.0f);
    tri = tri < 0 ? 0 : tri;
    // The two detunes, in cents at tri = 1, by WID (the Monomachine's measured rows; linear between).
    static const float knot_w[6] = {0, 16, 32, 64, 96, 127};
    static const float down[6] = {0, 6.7f, 13.5f, 26.9f, 40.1f, 52.6f}, up[6] = {0, 6.7f, 13.6f, 27.2f, 41.0f, 54.6f};
    float cd = 0, cu = 0;
    const float wv = static_cast<float>(w.ctl[D_WID]);
    for (unsigned k = 0; k < 5; ++k)
        if (wv >= knot_w[k] && wv <= knot_w[k + 1]) {
            const float f = (wv - knot_w[k]) / (knot_w[k + 1] - knot_w[k]);
            cd = down[k] + (down[k + 1] - down[k]) * f;
            cu = up[k] + (up[k + 1] - up[k]) * f;
        }
    const i32 cents[2] = {static_cast<i32>(-cd * tri * 54.6133f), static_cast<i32>(cu * tri * 54.6133f)};
    const unsigned slot_of[2] = {w.ctl[D_WAV1] >> 1, w.ctl[D_WAV2] >> 1};
    const unsigned br_of[2] = {w.ctl[D_BR1], w.ctl[D_BR2]};
    const float rate = fade_rate(w.ctl[D_TIME], w.bpm10);
    const float mix_to = static_cast<float>(mixv) * (1.0f / 127.0f);

    u32 inc[2];
    unsigned lv[2], lv2[2];
    float fw[2];
    for (unsigned o = 0; o < 2; ++o) {
        inc[o] = md::transpose(base, cents[o]);
        const float incf = static_cast<float>(inc[o]) * (1024.0f / 8589934592.0f);
        float m, m2;
        level_of(incf, lv[o], m);
        level_of(incf * 1.12f, lv2[o], m2);
        fw[o] = lv2[o] != lv[o] ? fade_weight(m) : 0.0f;
        unsigned slot = slot_of[o] < ws->count ? slot_of[o] : ws->count - 1u;
        Osc& os = w.osc[o];
        if (!w.primed) {
            os.cur = os.old = slot;
            os.x = 1.0f;
        } else if (slot != os.cur && os.x >= fade_done) {
            os.old = os.cur;
            os.cur = slot;
            os.x = 0.0f;
        }
    }
    w.primed = true;

    // An oscillator whose weight is zero all block is not rendered; its phase and fade still move.
    const float mix0 = w.mix;
    const bool only0 = mix0 <= 0.0f && mix_to <= 0.0f, only1 = mix0 >= 1.0f && mix_to >= 1.0f;
    const bool live[2] = {!only1, !only0};
    for (unsigned o = 0; o < 2; ++o) {
        Osc& os = w.osc[o];
        const u64 phase = os.phase;
        os.phase += static_cast<u64>(inc[o]) << 36;
        const bool fading = os.x < 1.0f && os.old != os.cur;
        const float x0 = os.x;
        if (os.x < 1.0f) {
            os.x += rate;
            if (os.x > 1.0f) os.x = 1.0f;
        }
        if (!live[o]) continue;
        const bank_slot* cur = ws->bank + os.cur;
        const bank_slot* old = ws->bank + os.old;
        const u32 ph = static_cast<u32>(phase >> 32);
        const Read rd = read_at(ph, lv[o], inc[o], 3ull << 31);
        float* s = w.scr[0];
        prep_ddrw(s, rd, cur, old, lv[o], fading, fx31(x0), fx31(rate * 134217728.0f / step_f(rd.step)), br_of[o]);
        for (unsigned n = 0; n < 2 * block; ++n) w.res[o][n] = interp(s, rd.frac + n * rd.step);
        if (fw[o] > 0.0f) {
            const Read rc = read_at(ph, lv2[o], inc[o], 49ull << 27);
            float* c = w.scr[1];
            prep_ddrw(c, rc, cur, old, lv2[o], fading, fx31(x0), fx31(rate * 134217728.0f / step_f(rc.step)), br_of[o]);
            for (unsigned n = 0; n < 2 * block; ++n) {
                const V4 a = w.res[o][n];
                w.res[o][n] = v_mla(a, v_sub(interp(c, rc.frac + n * rc.step), a), fw[o]);
            }
        }
    }

    float y[2 * block];
    const float dmix = (mix_to - mix0) * (1.0f / (2 * block));
    float mix = mix0;
    for (unsigned n = 0; n < 2 * block; ++n) {
        mix += dmix;
        V4 v = only0 ? w.res[0][n] : only1 ? w.res[1][n] : v_mla(w.res[0][n], v_sub(w.res[1][n], w.res[0][n]), mix);
        y[n] = v_sum(v) * ddrw_gain;
    }
    hb_block(w.hb, y, w.out);
    w.mix = mix_to;
}

// Time passing while the voice sleeps, in the engine's 32-frame blocks: the fade runs on.
void ddrw_idle(void* p, unsigned blocks) {
    DdrwState& w = *static_cast<DdrwState*>(p);
    if (!w.ws || !w.primed) return;
    const float adv = fade_rate(w.ctl[D_TIME], w.bpm10) * static_cast<float>(blocks * (32 / block));
    const unsigned slot_of[2] = {w.ctl[D_WAV1] >> 1, w.ctl[D_WAV2] >> 1};
    for (unsigned o = 0; o < 2; ++o) {
        Osc& os = w.osc[o];
        const unsigned slot = slot_of[o] < w.ws->count ? slot_of[o] : w.ws->count - 1u;
        if (slot != os.cur && os.x >= fade_done) {
            os.old = os.cur;
            os.cur = slot;
            os.x = 0.0f;
        }
        if (os.x < 1.0f) {
            os.x += adv;
            if (os.x > 1.0f) os.x = 1.0f;
        }
    }
    w.mix = static_cast<float>(w.ctl[D_MIX]) * (1.0f / 127.0f);
}

void ddrw_render(void* p, float* out, unsigned frames) {
    DdrwState& w = *static_cast<DdrwState*>(p);
    while (frames) {
        if (w.at == block) {
            ddrw_block(w);
            w.at = 0;
        }
        unsigned n = block - w.at;
        n = n < frames ? n : frames;
        for (unsigned i = 0; i < n; ++i) out[i] = w.out[w.at + i];
        out += n;
        frames -= n;
        w.at += n;
    }
}

// ---- DENS ----------------------------------------------------------------

enum { E_PCH2, E_PCH3, E_PCH4, E_WAVE, E_CHRL, E_CHRW, E_TUNE, E_N };

const float dens_gain = word(0x510625) / 32768.0f;   // per oscillator, per unit of a 16-bit bank point
const unsigned mute_hz = 20000;
const float unison_gain[5] = {0.0f, 1.0f, 0.70710678f, 0.57735027f, 0.5f};   // 1 / sqrt(oscillators sounding)

struct DensState {
    const wave_set* ws;
    i32 pitch;
    unsigned ctl[E_N];
    u64 phase[4];
    md::chorus::Line chorus;
    Halfband hb;
    float scr[4][scratch_n + 8];
    V4 sum[2 * block];
    float out[block];
    float gain;
    unsigned at;
};

void dens_init(void* p) {
    DensState& w = *static_cast<DensState*>(p);
    init_tables();
    w.ws = 0;
    w.pitch = 0;
    for (unsigned i = 0; i < E_N; ++i) w.ctl[i] = 0;
    w.ctl[E_PCH2] = w.ctl[E_PCH3] = w.ctl[E_PCH4] = 63;
    w.ctl[E_TUNE] = 64;
    for (unsigned v = 0; v < 4; ++v) w.phase[v] = 0;
    md::chorus::reset(w.chorus);
    hb_clear(w.hb);
    w.gain = -1.0f;
    w.at = block;
}
void dens_set_control(void* p, unsigned i, unsigned v) {
    if (i < E_N) static_cast<DensState*>(p)->ctl[i] = v;
}
void dens_set_pitch(void* p, i32 oct) { static_cast<DensState*>(p)->pitch = oct; }
void dens_set_waves(void* p, const wave_set* ws) {
    static_cast<DensState*>(p)->ws = ws && ws->kind == WS_BANK && ws->count && ws->bank ? ws : 0;
}

inline unsigned hertz(u32 inc) { return static_cast<unsigned>((static_cast<u64>(inc) * 44100u) >> 32); }

void dens_block(DensState& w) {
    namespace se = md::swave_ens;
    const wave_set* ws = w.ws;
    if (!ws) {
        for (unsigned i = 0; i < block; ++i) w.out[i] = 0;
        md::chorus::process(w.chorus, w.out, block, q31(w.ctl[E_CHRL]), q31(w.ctl[E_CHRW]));
        return;
    }
    const u32 main = flat(md::transpose(md::kit::middle_c, w.pitch + pitch_offset + tune_of(w.ctl[E_TUNE])));
    struct Copy { u32 inc; unsigned level; float fw; u64* phase; };
    Copy c[4];
    unsigned nc = 0;
    unsigned slot = w.ctl[E_WAVE] >> 1;
    slot = slot < ws->count ? slot : ws->count - 1u;
    const bank_slot* s = ws->bank + slot;
    for (unsigned v = 0; v < 4; ++v) {
        u32 at = main;
        if (v) {
            const unsigned st = se::step_of[w.ctl[E_PCH2 + v - 1]];
            if (st == se::off_step) continue;
            at = md::transpose(main, se::interval[st]);
            // The Monomachine mutes an extra oscillator at 20 kHz and above, or on the first one's whole Hz.
            if (hertz(at) >= mute_hz || hertz(at) == hertz(main)) continue;
        }
        Copy& q = c[nc++];
        q.inc = at;
        float m;
        level_of(static_cast<float>(at) * (1024.0f / 8589934592.0f), q.level, m);
        q.fw = q.level ? fade_weight(m) : 0.0f;
        q.phase = &w.phase[v];
    }
    for (unsigned n = 0; n < 2 * block; ++n) w.sum[n] = v_zero();
    for (unsigned i = 0; i < nc; ++i) {
        const Copy& q = c[i];
        const u32 ph = static_cast<u32>(*q.phase >> 32);
        *q.phase += static_cast<u64>(q.inc) << 36;
        const Read rd = read_at(ph, q.level, q.inc, 3ull << 31);
        float* x = w.scr[i];
        const unsigned off = bank_level_off[q.level], mask = (1u << (10 - q.level)) - 1;
        int16_t pa[scratch_n + 8], pf[scratch_n + 8];
        const bool fade = q.fw > 0.0f;
        for (unsigned j = 0; j < rd.count + 3; ++j) {
            const unsigned k = static_cast<u32>(rd.from + j) & mask;
            pa[j] = s->pt[off + k];
            if (fade) pf[j] = static_cast<int16_t>(fade_point(s, q.level, k));
        }
        if (fade)
            blend16(x, pa, pf, (rd.count + 3) & ~3u, q.fw);
        else
            points16(x, pa, (rd.count + 3) & ~3u);
        pad(x, rd.count);
        for (unsigned n = 0; n < 2 * block; ++n) w.sum[n] = v_mla(w.sum[n], interp(x, rd.frac + n * rd.step), 1.0f);
    }
    float y[2 * block];
    const float target = dens_gain * unison_gain[nc];
    if (w.gain < 0.0f || w.gain == target) {
        for (unsigned n = 0; n < 2 * block; ++n) y[n] = v_sum(w.sum[n]) * target;
    } else {
        const float step = (target - w.gain) * (1.0f / (2 * block));
        float g = w.gain;
        for (unsigned n = 0; n < 2 * block; ++n) {
            g += step;
            y[n] = v_sum(w.sum[n]) * g;
        }
    }
    w.gain = target;
    hb_block(w.hb, y, w.out);
    md::chorus::process(w.chorus, w.out, block, q31(w.ctl[E_CHRL]), q31(w.ctl[E_CHRW]));
}

void dens_trigger(void* p) { md::chorus::trigger(static_cast<DensState*>(p)->chorus); }

void dens_idle(void* p, unsigned blocks) {
    DensState& w = *static_cast<DensState*>(p);
    md::chorus::idle(w.chorus, blocks * 32, q31(w.ctl[E_CHRL]), q31(w.ctl[E_CHRW]));
}

void dens_render(void* p, float* out, unsigned frames) {
    DensState& w = *static_cast<DensState*>(p);
    while (frames) {
        if (w.at == block) {
            dens_block(w);
            w.at = 0;
        }
        unsigned n = block - w.at;
        n = n < frames ? n : frames;
        for (unsigned i = 0; i < n; ++i) out[i] = w.out[w.at + i];
        out += n;
        frames -= n;
        w.at += n;
    }
}
}  // namespace

#define DPRO_VOICE(sym, label, names, defaults, State, init, setc, trig, render, idle, setp, sets, setw, fmt, sett)  \
    static const char* const sym##_names[] = {MNMD_LIST names};                                          \
    static const unsigned char sym##_defaults[] = {MNMD_LIST defaults};                                  \
    extern "C" const wave_voice sym = {{{label, 0, sizeof(sym##_defaults), sym##_names, sizeof(State),   \
                                         init, setc, trig, render, sym##_defaults, idle, 0},            \
                                        setp, sets, nullptr},                                            \
                                       setw, fmt, sett};
#define MNMD_LIST(...) __VA_ARGS__

DPRO_VOICE(mnmd_voice_dp_wave, "DP-WAVE", ("WAVE", "WP", "WPM", "WPRS", "SYNC", "SFRQ", "TUNE"),
           (0, 0, 0, 96, 0, 0, 64), WaveState, wave_init, wave_set_control, wave_trigger, wave_render, wave_idle,
           wave_set_pitch, wave_set_source, wave_set_waves, WS_WAVE, no_tempo)
DPRO_VOICE(mnmd_voice_dp_ddrw, "DP-DDRW", ("WAV1", "MIX", "WAV2", "TIME", "BR1", "WID", "BR2", "TUNE"),
           (0, 64, 0, 0, 0, 0, 0, 64), DdrwState, ddrw_init, ddrw_set_control, nop_trigger, ddrw_render, ddrw_idle,
           ddrw_set_pitch, ignore_source, ddrw_set_waves, WS_BANK, ddrw_set_tempo)
DPRO_VOICE(mnmd_voice_dp_dens, "DP-DENS", ("PCH2", "PCH3", "PCH4", "WAVE", "CHRL", "CHRW", "TUNE"),
           (63, 63, 63, 0, 0, 0, 64), DensState, dens_init, dens_set_control, dens_trigger, dens_render, dens_idle,
           dens_set_pitch, ignore_source, dens_set_waves, WS_BANK, no_tempo)
