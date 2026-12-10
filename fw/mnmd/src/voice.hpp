// An MNMD voice module (State, reset, trigger, render on 64-frame Q31 blocks)
// behind the mdkit_voice API: controls 0..127, float out at 44.1 kHz in any
// frame counts. Drum machines (Voice) or synth machines with a pitch input (Synth).
#pragma once
#include <opxy/audio.hpp>
#include "md_dsp.hpp"
#include "md_kit.hpp"
extern "C" {
#include "voices.h"
}

namespace mnmd {
using opxy::i32;
using opxy::u32;

// MNMD's output ceiling (half scale) as our full scale.
const float out_scale = 1.0f / 1073741824.0f;

extern const u32 middle_c[opxy::block_frames];
extern u32 owners;

template <class S>
struct Wrap {
    S voice;
    md::Common common;
    i32 controls[8];
    i32 block[opxy::block_frames];
    u32 pos, hits;
};

// Drum machines start each note from reset(), as MNMD's kits do; the owner
// (MNMD's seed source) counts hits, so noise differs hit to hit, except GND-NS,
// which is seeded once per voice; init's owner is mdkit_noise_salt.
template <class S, void (*Reset)(S&, md::Common&, u32), void (*Trigger)(S&, md::Common&),
          void (*Render)(S&, md::Common&, opxy::Output, const i32*, opxy::Pitch)>
struct Voice {
    typedef Wrap<S> W;
    static void init(void* p) {
        W& w = *static_cast<W*>(p);
        w.voice = S();
        w.common = md::Common();
        for (unsigned c = 0; c < 8; ++c) w.controls[c] = 0;
        w.pos = opxy::block_frames;
        w.hits = mdkit_noise_salt;
        Reset(w.voice, w.common, w.hits);
    }
    static void set_control(void* p, unsigned index, unsigned value) {
        if (index < 8)
            static_cast<W*>(p)->controls[index] = value >= 127 ? 0x7fffffff : static_cast<i32>(value * 16909320u);
    }
    static void trigger(void* p) {
        W& w = *static_cast<W*>(p);
        Reset(w.voice, w.common, ++w.hits);
        Trigger(w.voice, w.common);
        w.pos = opxy::block_frames;
    }
    static void render(void* p, float* out, unsigned frames) {
        W& w = *static_cast<W*>(p);
        while (frames) {
            if (w.pos == opxy::block_frames) {
                Render(w.voice, w.common, w.block, w.controls, middle_c);
                w.pos = 0;
            }
            unsigned n = opxy::block_frames - w.pos;
            n = n < frames ? n : frames;
            const i32* b = w.block + w.pos;
            for (unsigned i = 0; i < n; ++i) out[i] = static_cast<float>(b[i]) * out_scale;
            out += n;
            frames -= n;
            w.pos += n;
        }
    }
};

// How a synth's trigger meets the block it has rendered: drop the rest of
// it (the next block starts the note), keep it (the trigger changes nothing
// heard), or render it again from what it started from with the trigger
// landing on its frame (Common::trigger_at), so phases carry on.
enum { drops, keeps, replays };
template <class S, unsigned Mode>
struct Kept {};
template <class S>
struct Kept<S, replays> {
    S voice;
    md::Common common;
    u32 pitch;
    u32 replayed;
};

template <class S, unsigned Mode>
struct SynthWrap {
    S voice;
    md::Common common;
    i32 slots[8];
    i32 block[opxy::block_frames];
    u32 pitch[opxy::block_frames];
    u32 pos;
    Kept<S, Mode> kept;
};

// Synth machines play notes as MNMD's engines do on one OP-XY voice: reset
// once when the voice gets an owner (each init a new one), then trigger
// (start) per note. Control i drives slot Slots[i]; the pitch is the
// channel's, Q16 octaves from middle C, used from the next 64-frame block.
// Mode: what a trigger does to the rendered block (above).
template <class S, void (*Reset)(S&, md::Common&, u32), void (*Trigger)(S&, md::Common&),
          void (*Render)(S&, md::Common&, opxy::Output, const i32*, opxy::Pitch), const unsigned char* Slots,
          unsigned N, unsigned Mode, void (*Idle)(S&, const i32*, opxy::Pitch, unsigned) = nullptr>
struct Synth {
    typedef SynthWrap<S, Mode> W;
    static void render_block(W& w, Kept<S, replays>& kept) {
        kept.voice = w.voice;
        kept.common = w.common;
        kept.pitch = w.pitch[0];
        kept.replayed = 0;
        Render(w.voice, w.common, w.block, w.slots, w.pitch);
    }
    template <class K>
    static void render_block(W& w, K&) { Render(w.voice, w.common, w.block, w.slots, w.pitch); }
    // The block again from the state, pitch and envelope level it started
    // with (phases carry on) but the current controls, so a note latches
    // what was set when it fired. A second trigger in the same block lands
    // at the next one.
    static void retrigger(W& w, Kept<S, replays>& kept) {
        if (w.pos == opxy::block_frames || kept.replayed) {
            Trigger(w.voice, w.common);
            w.common.env = w.common.env_after;
            return;
        }
        md::Common now = w.common;
        u32 pitch[opxy::block_frames];
        for (unsigned i = 0; i < opxy::block_frames; ++i) pitch[i] = kept.pitch;
        kept.replayed = 1;
        w.voice = kept.voice;
        w.common = kept.common;
        w.common.env = now.env;
        Trigger(w.voice, w.common);
        w.common.env = now.env_after;
        w.common.trigger_at = w.pos;
        Render(w.voice, w.common, w.block, w.slots, pitch);
        now.env = now.env_after;
        w.common = now;
    }
    template <class K>
    static void retrigger(W& w, K&) {
        Trigger(w.voice, w.common);
        w.common.env = w.common.env_after;
        if (Mode == drops) w.pos = opxy::block_frames;
    }
    static void init(void* p) {
        W& w = *static_cast<W*>(p);
        w.voice = S();
        w.common = md::Common();
        w.common.env = w.common.env_after = -1;
        for (unsigned c = 0; c < 8; ++c) w.slots[c] = 0;
        for (unsigned i = 0; i < opxy::block_frames; ++i) w.pitch[i] = md::kit::middle_c;
        w.pos = opxy::block_frames;
        Reset(w.voice, w.common, ++owners);
    }
    static void set_control(void* p, unsigned index, unsigned value) {
        if (index < N)
            static_cast<W*>(p)->slots[Slots[index]] = value >= 127 ? 0x7fffffff : static_cast<i32>(value * 16909320u);
    }
    // Time passing while the voice is not rendered, in 32-frame blocks.
    static void idle(void* p, unsigned blocks) {
        W& w = *static_cast<W*>(p);
        Idle(w.voice, w.slots, w.pitch, blocks * 32);
    }
    static void set_pitch(void* p, i32 octaves) {
        W& w = *static_cast<W*>(p);
        const u32 inc = md::transpose(md::kit::middle_c, octaves);
        if (inc != w.pitch[0])
            for (unsigned i = 0; i < opxy::block_frames; ++i) w.pitch[i] = inc;
    }
    static void set_source(void* p, i32 octaves) {
        W& w = *static_cast<W*>(p);
        w.common.source_pitch = octaves == static_cast<i32>(0x80000000u) ? 0u : md::transpose(md::kit::middle_c, octaves);
    }
    static void set_env(void* p, i32 level, i32 after) {
        md::Common& c = static_cast<W*>(p)->common;
        c.env = level;
        c.env_after = after;
    }
    static void trigger(void* p) {
        W& w = *static_cast<W*>(p);
        retrigger(w, w.kept);
    }
    static void render(void* p, float* out, unsigned frames) {
        W& w = *static_cast<W*>(p);
        while (frames) {
            if (w.pos == opxy::block_frames) {
                render_block(w, w.kept);
                w.pos = 0;
            }
            unsigned n = opxy::block_frames - w.pos;
            n = n < frames ? n : frames;
            const i32* b = w.block + w.pos;
            for (unsigned i = 0; i < n; ++i) out[i] = static_cast<float>(b[i]) * out_scale;
            out += n;
            frames -= n;
            w.pos += n;
        }
    }
};
}

#define MNMD_LIST(...) __VA_ARGS__
// names and defaults (0..127) as parenthesised lists, in the module's slot order.
#define MNMD_VOICE(sym, ns, label, names, defaults)                                                  \
    static const char* const sym##_names[] = {MNMD_LIST names};                                      \
    static const unsigned char sym##_defaults[] = {MNMD_LIST defaults};                              \
    static_assert(sizeof(sym##_names) / sizeof(sym##_names[0]) == sizeof(sym##_defaults), #sym);     \
    typedef mnmd::Voice<md::ns::State, md::ns::reset, md::ns::trigger, md::ns::render> sym##_ops;    \
    extern "C" const mdkit_voice sym = {label, 0, sizeof(sym##_defaults), sym##_names,                \
                                        sizeof(mnmd::Wrap<md::ns::State>), sym##_ops::init,          \
                                        sym##_ops::set_control, sym##_ops::trigger, sym##_ops::render, \
                                        sym##_defaults, 0, 0};

// A drum machine that reports a hit still to play (struct busy_voice): the module's
// busy(const State&) is nonzero from the trigger until the hit has been rendered to its end.
#define MNMD_BUSY_VOICE(sym, ns, label, names, defaults)                                             \
    static const char* const sym##_names[] = {MNMD_LIST names};                                      \
    static const unsigned char sym##_defaults[] = {MNMD_LIST defaults};                              \
    static_assert(sizeof(sym##_names) / sizeof(sym##_names[0]) == sizeof(sym##_defaults), #sym);     \
    typedef mnmd::Voice<md::ns::State, md::ns::reset, md::ns::trigger, md::ns::render> sym##_ops;    \
    static int sym##_busy(void* p) {                                                                 \
        return md::ns::busy(static_cast<mnmd::Wrap<md::ns::State>*>(p)->voice);                      \
    }                                                                                                \
    extern "C" const busy_voice sym = {{label, 0, sizeof(sym##_defaults), sym##_names,                \
                                        sizeof(mnmd::Wrap<md::ns::State>), sym##_ops::init,          \
                                        sym##_ops::set_control, sym##_ops::trigger, sym##_ops::render, \
                                        sym##_defaults, 0, 0},                                       \
                                       sym##_busy};

// A synth (struct pitched_voice): slots lists the module slot each control
// drives (MNMD's SYN page without its blanks).
#define MNMD_SYNTH(sym, ns, label, names, slots, defaults) \
    MNMD_SYNTH_(sym, ns, label, names, slots, defaults, mnmd::drops, nullptr, 0)
// Ones whose phases run on across notes: the trigger lands on its frame in
// the rendered block, or changes nothing heard (STEADY).
#define MNMD_FREE_SYNTH(sym, ns, label, names, slots, defaults) \
    MNMD_SYNTH_(sym, ns, label, names, slots, defaults, mnmd::replays, nullptr, 0)
#define MNMD_STEADY_SYNTH(sym, ns, label, names, slots, defaults) \
    MNMD_SYNTH_(sym, ns, label, names, slots, defaults, mnmd::keeps, nullptr, 0)
// STEADY, and its oscillators keep running while the voice sleeps (module idle).
#define MNMD_IDLE_SYNTH(sym, ns, label, names, slots, defaults) \
    MNMD_SYNTH_(sym, ns, label, names, slots, defaults, mnmd::keeps, md::ns::idle, sym##_ops::idle)
#define MNMD_SYNTH_(sym, ns, label, names, slots, defaults, mode, idle_fn, idle_op)                                    \
    static const char* const sym##_names[] = {MNMD_LIST names};                                      \
    static const unsigned char sym##_slots[] = {MNMD_LIST slots};                                    \
    static const unsigned char sym##_defaults[] = {MNMD_LIST defaults};                              \
    static_assert(sizeof(sym##_names) / sizeof(sym##_names[0]) == sizeof(sym##_defaults), #sym);     \
    static_assert(sizeof(sym##_slots) == sizeof(sym##_defaults), #sym);                              \
    typedef mnmd::Synth<md::ns::State, md::ns::reset, md::ns::trigger, md::ns::render, sym##_slots,  \
                        sizeof(sym##_slots), mode, idle_fn> sym##_ops;                                        \
    extern "C" const pitched_voice sym = {{label, 0, sizeof(sym##_defaults), sym##_names,               \
                                           sizeof(mnmd::SynthWrap<md::ns::State, mode>), sym##_ops::init,  \
                                           sym##_ops::set_control, sym##_ops::trigger, sym##_ops::render, \
                                           sym##_defaults, idle_op, 0},                                    \
                                          sym##_ops::set_pitch, sym##_ops::set_source, sym##_ops::set_env};
