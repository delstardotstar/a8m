/*
 * Voices render at mdkit's 44.1 kHz; each channel resamples to 48 kHz with
 * a 4-point Hermite interpolator, whose step also carries the channel's
 * pitch (so PITCH and its CV transpose the whole voice, 1 V/oct at 1.00),
 * except for voices that take the pitch themselves (VF_PITCH_IN);
 * with Aliasing, the sample kernels instead. The channel envelope follows.
 * A voice that has been silent for a while after its last trigger is put
 * to sleep (not rendered) until the next one.
 */
#include "engine.h"
#include "zsel.h"
#include "cv.h"
#include "diag.h"
#include "fx.h"
#include "grains.h"
#include "hw.h"
#include "interp.h"
#include "ops.h"
#include "mix_fx.h"
#include "panel.h"
#include "pitch.h"
#include "prof.h"
#include "samples.h"
#include "systime.h"
#include "tlock.h"
#include "voices.h"
#include "wavelist.h"

#include <arm_neon.h>
#include <stddef.h>
#include <string.h>

static inline int param_ch(int ch)
{
    return preset.ch[ch].mode == MODE_STEREO ? preset_param_channel(ch) : ch;
}

#define VOICE_RATE      44100.0f
#define MAX_STEP        (4u << 16)      /* +24 semitones */
#define MPITCH_MAX      6000            /* VF_PITCH_IN voices: up to C9 */
#define SRC_MAX         (AUDIO_BLOCK * 4 + 4)
#define QUIET_LEVEL     1e-5f
#define QUIET_BLOCKS    (96 * BLOCKS_PER_32)    /* ~64 ms */
#if !defined(OVERLOAD_US) && defined(PROFILE_VOICE)
#define OVERLOAD_US     0xffffffffu     /* profiles: the emulator's timer runs on host time */
#elif !defined(OVERLOAD_US)
#define OVERLOAD_US     600u            /* per 32 frames (667 us) */
#endif
#define OVERLOAD_BLOCKS 16              /* 32-frame windows in a row */
#define STEAL_SPANS     4               /* over-budget windows before the guard steals one instance each */
#define OVERLOAD_HOLD   (AUDIO_RATE / AUDIO_BLOCK)  /* triggers ignored ~1 s after a trip */
#define FADE_BLOCKS     (8 * BLOCKS_PER_32)     /* latch release: ~5 ms to silence */
#define DEFER_BLOCKS    (64 * BLOCKS_PER_32)    /* a trigger waits this long for its machine */
#define PCV_ON          1.7f
#define PCV_OFF         1.5f
#define MHIST           8               /* machine frames kept from the last block */
#define MDELAY          2               /* Aliasing reads this many frames later than Hermite */
#define FX_TAIL_BLOCKS  (16 * BLOCKS_PER_32)    /* quiet blocks a silent channel's filter/EQ still runs */
#define HUSH_BLOCKS     (8 * BLOCKS_PER_32)     /* engine_hush: ~5 ms fade to silence */

struct rt {
    uint8_t machine;            /* voice in *state, 0 until prepared */
    uint8_t asleep;
    unsigned salt;                      /* mdkit_noise_salt of *state */
    uint8_t *state;
    uint8_t applied[CONTROLS];
    uint16_t quiet;
    uint8_t fade;                       /* blocks left of a release fade */
    uint32_t frac;                      /* Q16 position between hist[MHIST - 3] and hist[MHIST - 2] */
    uint32_t step;                      /* last block's, ramped from (pitch CV) */
    float gain;                         /* last block's, ramped from (level CV) */
    float hist[MHIST];
    /* The last block's step, level gain and Bits quantiser and what they
     * came from (each a few VFP ops and fast_exp2s; CV rarely moves them). */
    uint8_t memo;                       /* bit per valid entry below */
    int step_key, level_key, bits_key;
    uint32_t step_val;
    float level_val, bits_q, bits_iq;
    /* Chunked voices (TRX, PI: 32-sample internal blocks, triggers at
     * their boundaries): frames rendered ahead, the voice's position in
     * its internal block; chunked: one rendered this block, need frames. */
    uint8_t fifo_n, phase, chunked, need;
    uint16_t cost;
    float fifo[SRC_MAX + 1];
    /* Controls (channel_render), worked out on the channel's control
     * blocks (ctl_block) and triggers; ctl_ok: they are valid. */
    uint8_t ctl_ok;
    int ctl_cents, ctl_level, ctl_bits;
    float ctl_at_k, ctl_rl_k;
    /* Machine control clocks: relatch (a preset load) moves the controls
     * straight to their values; while asleep the clock still runs (idle),
     * idle_acc counts 44.1 kHz frames toward its next 32-frame block. */
    uint8_t relatch;
    uint32_t idle_acc;
    const struct wave_set *waves;       /* what the voice in *state was given (VF_WAVES); WAVES_NONE: nothing yet */
    uint32_t waves_gen;                 /* wavelist_gen when it was given */
};
#define WAVES_NONE ((const struct wave_set *)1)

/* A sample voice: one per output channel, used while its machine is Off. */
enum { ENV_ATTACK, ENV_RELEASE };
struct svoice {
    uint8_t on, stage, zone, looping, rev, tail;
    float last;                 /* output before the envelope; held in the tail */
    int16_t smp;
    const int32_t *x;
    int64_t pos;                /* Q32.32 frames, where the last frame was read */
    int64_t start, end, lstart, lend;
    int64_t pmax;               /* last frame of the plane */
    float env;
    float fb;                   /* self phase mod: last output frame */
    uint8_t splice;             /* SpliceSmoothing: loop wraps and retriggers are smoothed */
    float sd;                   /* splice offset, added to the output and decaying */
    float pmod[4];              /* SampleStart/End, LoopStart/Length mods: V x amount */
    uint16_t k;                 /* interpolation kernel of the last frame */
    uint32_t rate;              /* rate_lp's file rate */
    int32_t rate_lp;
    uint32_t at_ms, rl_ms;      /* env_attack/env_release memo */
    float at_c, rl_c;
    int64_t *trace;             /* grains: each frame's position, while rendering */
    uint8_t unread;             /* grains replace its output: positions only */
    uint8_t ch, slot;           /* its channel and interpolator slot */
};

static int64_t sv_limit(const struct svoice *v);
/* One state per zone and one spare per channel: the main loop initializes
 * the spare for a zone (PI voices zero ~271 KB, far longer than a block)
 * and the IRQ swaps it in. Not zeroed at boot: every state is initialized
 * before its zone's instance is used. */
static uint8_t states[CHANNELS][ZONES][VOICE_STATE_MAX] __attribute__((section(".noinit.states"), aligned(16)));
static uint8_t spare[CHANNELS][VOICE_STATE_MAX] __attribute__((section(".noinit.spare"), aligned(16)));
/* A zone's source instance: a machine voice with its envelope. A sample
 * zone plays on the channel's shared voice sv[]. */
struct zinst {
    struct rt r;
    struct svoice sv;
    uint8_t src;                /* what fired the note */
    uint16_t delay;             /* its START DELAY in frames */
    uint32_t born;              /* block of its trigger */
    float peak;
    float tail;                 /* its last output frame, as mixed */
    float g;                    /* its XFADE weight, as last rendered */
    float hold[CV_INPUTS];      /* HOLD: the CV inputs at its trigger */
    uint8_t held;
};
static struct zinst zi[CHANNELS][ZONES];
static struct svoice sv[CHANNELS];

static const struct svoice *slot_voice(int slot)
{
    slot = slot < 0 ? 0 : slot >= CHANNELS * (ZONES + 1) ? CHANNELS * (ZONES + 1) - 1 : slot;
    return slot < CHANNELS ? &sv[slot] : &zi[(slot - CHANNELS) / ZONES][(slot - CHANNELS) % ZONES].sv;
}
/* sampler_render's controls, as rt's ctl_. */
static struct sctl {
    uint8_t ok, g_ok;
    int level, bits;
    float am, at_k, rl_k;
    int g_db;                   /* g = the gain of g_db at am */
    float g_am, g;
} sctl[INTERP_SLOTS];
/* Per channel, over its zones' instances. cur: the zone the position
 * points at; mach: bit per machine instance that is on; pending: zone + 1 the spare is being prepared for
 * (ready: the IRQ swaps it in); want: zone + 1 a deferred trigger waits for. */
static struct zchan {
    uint8_t cur, mach, smp, pending, want, chunked;
    volatile uint8_t ready;
    uint8_t ready_machine;
    unsigned ready_salt;
    uint8_t *spare;
    float zsd;                  /* splice offset of a take-over between sources */
    float last;                 /* the channel's last output frame */
    uint8_t carry, carry_hand, carry_stage;     /* a take-over's envelope for sv_trigger */
    float carry_env;
    int16_t zv;                 /* the virtual voltage of RANDOM / ADVANCE, 0.01 V */
    uint8_t zv_set, k;          /* zv is valid; ADVANCE's counter */
    uint8_t multi;              /* MIX XFADE / ALL: sample and machine zones sound as instances */
    uint8_t pa, pb, want_b;     /* XFADE's pair (zone + 1, 0 none), a deferred trigger's lower zone */
    float pt, want_t;           /* weight of the pair's lower zone */
    uint8_t hold_set, upd;      /* hold_last is valid; zones whose meter this block set */
    float hold_last[CV_INPUTS]; /* the CV inputs at the channel's latest trigger (HOLD ALL) */
} zc[CHANNELS];
static uint32_t rng_state = 22222;
static uint8_t defer_hit, mach_mask;    /* mach_mask: channels with a machine zone this block */
static uint8_t zp_live[CHANNELS];        /* zones with a nonzero meter */
static uint8_t revcv[CHANNELS];
volatile uint8_t engine_buttons;
volatile uint8_t engine_virtual_buttons;
static volatile uint8_t ui_trig[CHANNELS], auto_trig[CHANNELS], latch_req[CHANNELS];
static volatile uint8_t gate_delay;     /* frames */
static uint16_t gate_wait[CHANNELS];    /* 1 + frames until a delayed gate fires, 0 none */
static uint8_t deferred, defer_age[CHANNELS];
/* START DELAY: each channel's triggers waiting, in order (a full queue
 * drops new ones), as the frame each fires at, its source and delay. */
#define SD_QUEUE        16
static struct sd_queue {
    uint32_t at[SD_QUEUE];
    uint16_t delay[SD_QUEUE];
    uint8_t src[SD_QUEUE];
    uint8_t head, n;
} sdq[CHANNELS];
static uint32_t frame_now;              /* frames before this block */
/* The playing note's start delay in frames: its gate (or button) is read
 * that much later, so a gated release comes as late as its start. */
static uint16_t note_delay[CHANNELS];
#define HELD_BLOCKS     2048            /* > SDELAY_MAX's frames / AUDIO_BLOCK + 1 */
static struct held_hist {
    uint32_t gate[CHANNELS];
    uint8_t buttons, latched;
} held_hist[HELD_BLOCKS];
static uint32_t block_now;
/* Stereo/Right channels with offsets: their parameters (the master's with
 * the offsets) for this block; vslot: where modulated() leaves values. */
static struct channel_cfg eff[CHANNELS];
static uint8_t eff_on;
static int vslot = -1;
static uint8_t last_gates;
/* Frames of this block (bit per frame) each gate input is high. */
static uint32_t gate_held[CHANNELS];
_Static_assert(AUDIO_BLOCK <= 32, "gate_held is a frame mask");
_Static_assert(INTERP_SLOTS == CHANNELS * (ZONES + 1), "interpolator slots");
_Static_assert(SDELAY_MAX * (AUDIO_RATE / 10000) / AUDIO_BLOCK + 1 < HELD_BLOCKS, "held_hist too short");
volatile uint8_t engine_preset_cv_in[PCV_COUNT];
static unsigned overload_run, overload_hold;
static float steal_tail[CHANNELS];      /* stolen instances: last output, ramped out next block */
/* engine_hush: requested (main loop), blocks of fade left, and done (IRQ:
 * silent, voices stopped, triggers held in hush_fire). */
static volatile uint8_t hush_req, hushed;
static uint8_t hush_fade, hush_fire;
static uint8_t mix_live;
static float mix_gl[CHANNELS], mix_gr[CHANNELS];    /* last block's mix gains */
static float mix_g[CHANNELS];                       /* and mix levels (Post sends) */
static uint8_t mix_memo;                            /* mix_val[ch] = the gain of mix_key[ch] dB/10 */
static int mix_key[CHANNELS];
static float mix_val[CHANNELS];
static int32_t sends[AUDIO_BLOCK][CHANNELS] __attribute__((aligned(16)));
/* Channel outputs, this block's and the last (phase mod sources). */
static float chout[2][CHANNELS][AUDIO_BLOCK + 4] __attribute__((aligned(16)));
/* Phase mod sources' signal before the level (stock: a source's Level
 * doesn't change the depth, measured), this block's and the last. */
static float chmod[2][CHANNELS][AUDIO_BLOCK + 4] __attribute__((aligned(16)));
static unsigned chout_cur;
/* Grain and Time Lock state per sample voice: the channel's shared voice at
 * IX(ch, -1), zone z's instance at IX(ch, z). */
#define IX(ch, inst)    ((inst) < 0 ? (ch) : CHANNELS + (ch) * ZONES + (inst))
static struct grain_state grain_st[INTERP_SLOTS];
static uint8_t grain_live[INTERP_SLOTS], grain_right_ok[INTERP_SLOTS];
static float grain_right[INTERP_SLOTS][AUDIO_BLOCK] __attribute__((aligned(16)));
/* Time Lock on a pair: what the master's lock did at each frame, for its
 * Stereo/Right channel (gain TL_NONE: not mixed; write INT64_MIN: none). */
#define TL_NONE 0xffffffffu
static uint8_t tl_right_ok[INTERP_SLOTS], right_ok_set;
static uint32_t tl_rgain[INTERP_SLOTS][AUDIO_BLOCK];
static int64_t tl_rsum[INTERP_SLOTS][AUDIO_BLOCK], tl_rwrite[INTERP_SLOTS][AUDIO_BLOCK];
static uint8_t fx_tail[CHANNELS];
static unsigned chunk_cost;     /* this block's internal blocks, by worst_us */
#ifdef CHUNK_TRACE
uint16_t chunk_trace[4096];
#endif
#ifdef TRIG_TRACE
uint32_t trig_trace[2][FAMILY_COUNT];   /* chunked voices' triggers, and those landing an internal block later */
uint32_t chunk_hist[17], chunk_span[33];    /* internal blocks per block, per 32 frames */
static unsigned chunk_n, chunk_prev;
#endif
static uint8_t chout_done, pm_srcs;
static const int32_t (*sample_in)[2];
volatile struct engine_status engine_status;
volatile int16_t engine_value[CHANNELS][D_COUNT];
volatile int16_t engine_zvalue[CHANNELS][ZONES][CONTROLS];
volatile uint8_t engine_zone_lock[CHANNELS];
volatile int engine_scope_ch;
volatile int8_t engine_scope_min[SCOPE_N], engine_scope_max[SCOPE_N];
volatile unsigned engine_scope_head;

static int8_t scope_q(float s)
{
    return (int8_t)(s > 127.0f ? 127 : s < -127.0f ? -127 : (int)s);
}

static void scope_capture(const float *buf, unsigned frames)
{
    const float k = 127.0f;

    for (unsigned b = 0; b + 16 <= frames; b += 16) {
        float32x4_t x0 = vld1q_f32(buf + b), x1 = vld1q_f32(buf + b + 4), x2 = vld1q_f32(buf + b + 8),
                    x3 = vld1q_f32(buf + b + 12);
        float32x4_t mn = vminq_f32(vminq_f32(x0, x1), vminq_f32(x2, x3));
        float32x4_t mx = vmaxq_f32(vmaxq_f32(x0, x1), vmaxq_f32(x2, x3));
        float32x2_t l2 = vpmin_f32(vget_low_f32(mn), vget_high_f32(mn));
        float32x2_t h2 = vpmax_f32(vget_low_f32(mx), vget_high_f32(mx));
        float lo = vget_lane_f32(vpmin_f32(l2, l2), 0), hi = vget_lane_f32(vpmax_f32(h2, h2), 0);
        unsigned h = engine_scope_head;
        engine_scope_min[h] = scope_q(lo * k);
        engine_scope_max[h] = scope_q(hi * k);
        engine_scope_head = (h + 1) % SCOPE_N;
    }
}

/* 2^x, |x| < 32; ~1e-7 relative error. */
float fast_exp2(float x)
{
    int i = (int)x - (x < 0 && x != (int)x);
    float f = x - (float)i;
    float p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f +
              f * (0.0096181f + f * (0.0013333f + f * 0.0001540f)))));
    union { float f; uint32_t u; } v = { p };

    v.u += (uint32_t)i << 23;
    return v.f;
}

/* A machine pair's right voice gets its own noise (mdkit_noise_salt);
 * other voices 0, upstream's. */
static unsigned pair_salt(int ch, int pc, int machine)
{
    return pc != ch && machine ? (0x9e3779u * (unsigned)ch) & 0xffffffu : 0u;
}

/* Zone z of channel ch as it plays: on a Stereo/Right channel a zone the
 * right does not hold mirrors the master's (a stereo sample's side flipped
 * by the caller). */
static const struct zone_cfg *zsrc_right(int ch, int z, const struct zone_cfg *own)
{
    const struct zone_cfg *m = &preset.ch[param_ch(ch)].s.zone[z];

    return ZONE_LIVE(m) ? m : own;
}

static inline const struct zone_cfg *zsrc(int ch, int z)
{
    const struct zone_cfg *own = &preset.ch[ch].s.zone[z];

    return preset.ch[ch].mode == MODE_STEREO && !ZONE_LIVE(own) ? zsrc_right(ch, z, own) : own;
}

static int zmirrored(int ch, int z)
{
    return zsrc(ch, z) != &preset.ch[ch].s.zone[z];
}

static int has_machine_zone(int ch)
{
    const struct sampler_cfg *s = &preset.ch[ch].s;

    for (int z = 0; z < ZONES; z++) {
        if (!ZONE_LIVE(&s->zone[z])) {
            break;
        }
        if (s->zone[z].machine) {
            return 1;
        }
    }
    if (preset.ch[ch].mode == MODE_STEREO) {
        const struct sampler_cfg *m = &preset.ch[param_ch(ch)].s;

        for (int z = 0; z < ZONES; z++) {
            if (!ZONE_LIVE(&s->zone[z]) && m->zone[z].machine) {
                return 1;
            }
        }
    }
    return 0;
}

/* PO_ range class of a channel: 0 samples, 1 machines, 2 both (the union). */
static int chan_kind(int ch)
{
    int smp = 0, mac = 0;

    for (int z = 0; z < ZONES; z++) {
        const struct zone_cfg *zn = zsrc(ch, z);

        smp |= zn->smp != 0;
        mac |= zn->machine != 0;
    }
    return mac ? 1 + smp : 0;
}

static int has_sample_zone(const struct sampler_cfg *s)
{
    for (int z = 0; z < ZONES; z++) {
        if (s->zone[z].smp) {
            return 1;
        }
    }
    return 0;
}

static void sleep_voice(struct rt *r);
static void env_rest(struct svoice *v);

static int inst_ready(int ch, int z, int m)
{
    return zi[ch][z].r.machine == m && zi[ch][z].r.salt == pair_salt(ch, param_ch(ch), m);
}

static int zone_needs(int ch, int z)
{
    int m = zsrc(ch, z)->machine;

    return m && m < VOICE_COUNT && !inst_ready(ch, z, m);
}

/* Swaps a prepared spare in as its zone's state (the IRQ's, or a profile's). */
static void inst_swap(int ch)
{
    struct zchan *q = &zc[ch];
    struct rt *r = &zi[ch][q->pending - 1].r;
    uint8_t *old = r->state;

    r->state = q->spare;
    q->spare = old;
    r->machine = q->ready_machine;
    r->salt = q->ready_salt;
    memset(r->applied, 0xff, sizeof(r->applied));
    r->waves = WAVES_NONE;
    r->fifo_n = 0;
    r->phase = 0;
    r->ctl_ok = 0;
    sleep_voice(r);
    env_rest(&zi[ch][q->pending - 1].sv);
    q->mach &= (uint8_t)~(1u << (q->pending - 1));
    __asm__ volatile("dmb" ::: "memory");
    q->pending = 0;
    q->ready = 0;
}

#ifdef PROFILE_CVWAVE
#ifndef PROFILE_CVWAVE_SEC
#define PROFILE_CVWAVE_SEC 2u
#endif
#ifndef PROFILE_CVWAVE_DIV
#define PROFILE_CVWAVE_DIV 1u
#endif
/* A triangle, +-5 V with a 2 s period, on every channel's CV input A
 * (CVWAVE=3: a +-4 V square).
 * CVWAVE=2: it only moves on blocks where channel 1 triggers (a
 * sample-and-hold reference for HOLD). */
static void cvwave(void)
{
    static float held;
    unsigned period = PROFILE_CVWAVE_SEC * AUDIO_RATE / AUDIO_BLOCK / PROFILE_CVWAVE_DIV, p = block_now % period;
    float t = (float)p / (float)period, v = t < 0.5f ? -5.0f + 20.0f * t : 15.0f - 20.0f * t;

#if PROFILE_CVWAVE == 2
    held = ui_trig[0] ? v : held;
    v = held;
#endif
#if PROFILE_CVWAVE == 3
    v = t < 0.5f ? 4.0f : -4.0f;
#endif
    (void)held;
    for (int ch = 0; ch < CHANNELS; ch++) {
        cv_volts[ch * 3] = v;
    }
}
#endif

void engine_service(void)
{
    if (!zc[0].spare) {
        interp_init();
        for (int ch = 0; ch < CHANNELS; ch++) {
            zc[ch].spare = spare[ch];
            sv[ch].ch = (uint8_t)ch;
            sv[ch].slot = (uint8_t)ch;
            for (int z = 0; z < ZONES; z++) {
                zi[ch][z].r.state = states[ch][z];
                zi[ch][z].sv.ch = (uint8_t)ch;
                zi[ch][z].sv.slot = (uint8_t)(CHANNELS + ch * ZONES + z);
            }
        }
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        struct zchan *q = &zc[ch];
        int pc = param_ch(ch), pick = -1;

        if (q->ready) {
            continue;
        }
        for (int k = -2; k < ZONES && pick < 0; k++) {
            int z = k == -2 ? q->want - 1 : k == -1 ? q->cur : k;

            if (z >= 0 && z < ZONES && zone_needs(ch, z)) {
                pick = z;
            }
        }
        if (pick < 0) {
            continue;
        }
        int m = zsrc(ch, pick)->machine;
        unsigned salt = pair_salt(ch, pc, m);

        if (voices[m]) {
            unsigned keep = mdkit_noise_salt;
            mdkit_noise_salt = salt;
            voices[m]->ops->init(q->spare);
            mdkit_noise_salt = keep;
        }
        q->ready_salt = salt;
        q->ready_machine = (uint8_t)m;
        q->pending = (uint8_t)(pick + 1);
        __asm__ volatile("dmb" ::: "memory");
        q->ready = 1;
    }
    fx_poll();
}

int engine_zones_pending(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        if (zc[ch].ready) {
            return 1;
        }
        for (int z = 0; z < ZONES; z++) {
            if (zone_needs(ch, z)) {
                return 1;
            }
        }
    }
    return 0;
}

void engine_zones_swap(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        if (zc[ch].ready) {
            inst_swap(ch);
        }
    }
}

/* The Delay's tempo for the tempo-linked machines; a stopped clock keeps the last one, none yet is 120 BPM. */
static uint32_t delay_bpm10(void)
{
    static uint32_t last = 1200;
    uint32_t b = mix_fx_bpm10();

    last = b ? b : last;
    return last;
}

/* A channel's pitch in cents as its current zone's machine plays it, INT32_MIN
 * unless that is a pitched machine (a sample's pitch is relative to its own root). */
static int32_t source_cents(int ch)
{
    const struct rt *s = &zi[ch][zc[ch].cur].r;
    const struct voice_desc *d = s->machine < VOICE_COUNT && zsrc(ch, zc[ch].cur)->machine ? voices[s->machine] : 0;

    if (!d || !(d->flags & VF_PITCH_IN) || !s->ctl_ok) {
        return INT32_MIN;
    }
    return s->ctl_cents;
}

static int is_master(int ch)
{
    return ch == 0 || preset.ch[ch].mode == MODE_MASTER;
}

/* Channels a trigger on ch's gate fires, by the A8 channel modes: only a
 * Master listens to its gate; it fires itself or, taking turns, one of the
 * Cycle channels below it (up to the next Master), plus the Link and
 * Stereo/Right channels directly below whichever fires. */
static uint8_t gate_group(int ch)
{
    static uint8_t cycle_pos[CHANNELS];
    int heads[CHANNELS], n = 0;
    uint8_t mask;

    if (!is_master(ch)) {
        return 0;
    }
    heads[n++] = ch;
    for (int c = ch + 1; c < CHANNELS && !is_master(c); c++) {
        if (preset.ch[c].mode == MODE_CYCLE) {
            heads[n++] = c;
        }
    }
    int head = heads[cycle_pos[ch] % n];
    cycle_pos[ch] = (uint8_t)((cycle_pos[ch] + 1) % n);
    mask = (uint8_t)(1u << head);
    for (int c = head + 1; c < CHANNELS; c++) {
        int m = preset.ch[c].mode;
        if (m != MODE_LINK && m != MODE_STEREO) {
            break;
        }
        mask |= (uint8_t)(1u << c);
    }
    return mask;
}

void engine_trigger(int ch)
{
    if (ch >= 0 && ch < CHANNELS) {
        ui_trig[ch] = 1;
    }
}

void engine_auto_trigger(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        if (preset.ch[ch].auto_trig) {
            auto_trig[ch] = 1;
        }
    }
}

void engine_latch(int ch)
{
    if (ch >= 0 && ch < CHANNELS) {
        latch_req[ch] = 1;
    }
}

void engine_set_gate_delay(int tenths)
{
    tenths = tenths < 0 ? 0 : tenths > 50 ? 50 : tenths;
    gate_delay = (uint8_t)((tenths * AUDIO_RATE / 1000 + 5) / 10);
}

/* Inc/Dec/Reset preset inputs: armed at <= 1.5 V, a rise to >= 1.7 V counts. */
static void preset_cv_scan(void)
{
    static uint8_t armed;

    for (int i = 0; i < PCV_COUNT; i++) {
        int in = engine_preset_cv_in[i];
        uint8_t b = (uint8_t)(1u << i);

        if (!in || in > CV_INPUTS) {
            armed &= (uint8_t)~b;
            continue;
        }
        float v = cv_volts[in - 1];
        if (v <= PCV_OFF) {
            armed |= b;
        } else if ((armed & b) && v >= PCV_ON) {
            armed &= (uint8_t)~b;
            engine_status.preset_cv[i]++;
            engine_status.preset_cv_ticks = time_ticks();
        }
    }
}

void engine_diag(int d, uint32_t w[4])
{
    const struct svoice *v = d >> 8 ? slot_voice((d >> 8) - 1) : &sv[d & 7];

    w[0] = (uint32_t)v->x;
    w[1] = (uint32_t)(v->pos >> 32);
    w[2] = (uint32_t)(sv_limit(v) >> 32);
    w[3] = (uint32_t)v->on | (uint32_t)v->tail << 4 | (uint32_t)v->rev << 8 | (uint32_t)v->looping << 12 |
           (uint32_t)(uint16_t)v->smp << 16;
}

/* HOLD: an instance renders with the CV inputs as they were at its trigger
 * (cv_hold). PITCH holds only the reads made with cv_pitch set (pitch-class
 * routes); ALL every one. */
static const float *cv_hold;
static uint8_t cv_hold_all, cv_pitch;

static inline float cv_at(const volatile float *t, int src, int ch)
{
    if (src >= CV_REL_A && src <= CV_REL_C) {
        return t[ch * 3 + (src - CV_REL_A)];
    }
    if (src >= CV_ABS && src < CV_SRC_COUNT) {
        return t[src - CV_ABS];
    }
    return 0.0f;
}

float engine_cv(int src, int ch)
{
    return cv_hold && (cv_hold_all || cv_pitch) ? cv_at(cv_hold, src, ch) : cv_at(cv_volts, src, ch);
}

/* The live input: zone selection is never held. */
static inline float cv_live(int src, int ch)
{
    return cv_at(cv_volts, src, ch);
}

static void hold_begin(const struct sampler_cfg *s, const float *snap)
{
    if (s->hold != ZH_NONE && snap) {
        cv_hold = snap;
        cv_hold_all = s->hold == ZH_ALL;
    }
}

static void hold_end(void)
{
    cv_hold = 0;
    cv_hold_all = cv_pitch = 0;
}

static void cv_snapshot(float *d)
{
    for (int i = 0; i < CV_INPUTS; i++) {
        d[i] = cv_volts[i];
    }
}

/* A trigger's snapshot; HOLD ALL also holds the channel-wide destinations
 * (EQ, filter, sends, grain fields) at it. */
static void hold_take(struct zchan *q, int pc, const struct sampler_cfg *s)
{
    cv_snapshot(q->hold_last);
    q->hold_set = 1;
    if (s->hold == ZH_ALL) {
        fx_hold(pc, q->hold_last);
    }
}

/* Units per volt at amount 1.00, by destination. */
static float per_volt(int d)
{
    switch (d) {
    /* Stock's scales at amount 1.00, so yml amounts mean the same. */
    case D_PITCH: return 2400.0f;       /* cents: 2 oct/V (0.50 = 1 V/oct) */
    case D_LEVEL: return 120.0f;        /* 12 dB/V (ours, MLevelMod) */
    case D_PAN:   return 40.0f;         /* 40%/V */
    case D_MIX:   return 100.0f;        /* 10 dB/V */
    case D_BITS:  return 32.0f;         /* 3.2 bits/V */
    default:      return 127.0f / 5.0f; /* controls: full range over 5 V */
    }
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int mod_calc(const struct mod *m, int ch, int d, int base, int lo, int hi)
{
    int v = base;

    if (m->src != CV_OFF) {
        uint8_t keep = cv_pitch;
        cv_pitch |= d == D_PITCH;
        float dv = engine_cv(m->src, ch) * per_volt(d) * (float)m->amt * 0.01f;
        cv_pitch = keep;
        v += (int)(dv + (dv < 0 ? -0.5f : 0.5f));
    }
    return clampi(v, lo, hi);
}

static int modulated_m(const struct mod *m, int ch, int d, int base, int lo, int hi)
{
    int v = mod_calc(m, ch, d, base, lo, hi);

    engine_value[vslot >= 0 ? vslot : ch][d] = (int16_t)v;
    return v;
}

static int modulated(const struct channel_cfg *c, int ch, int d, int base, int lo, int hi)
{
    return modulated_m(&c->mod[d], ch, d, base, lo, hi);
}

/* Control-rate work (modulated parameters, mix gains) runs once per 32
 * frames, as on 32-frame blocks: channels 1-4 on one 16-frame block,
 * 5-8 on the next, and on a trigger. */
static int ctl_block(int ch)
{
    return (block_now + (unsigned)ch * BLOCKS_PER_32 / CHANNELS) % BLOCKS_PER_32 == 0;
}

static float db_gain(int tenths)
{
    return tenths <= LEVEL_MIN ? 0.0f : fast_exp2((float)tenths * (0.1f / 6.0205999f));
}

static void wake(struct rt *r)
{
    r->asleep = 0;
    r->quiet = 0;
}

static void sleep_voice(struct rt *r)
{
    r->asleep = 1;
    r->frac = 0;
    r->step = 0;
    r->gain = -1.0f;
    memset(r->hist, 0, sizeof(r->hist));
}

/* Largest |x| over n floats (n > 0); the buffer must have room to round n
 * up to a multiple of 4 (the extra lanes are zeroed). */
static float peak_abs(float *x, unsigned n)
{
    float32x4_t m = vdupq_n_f32(0.0f);
    unsigned n4 = (n + 3u) & ~3u;

    for (unsigned i = n; i < n4; i++) {
        x[i] = 0.0f;
    }
    for (unsigned i = 0; i < n4; i += 4) {
        m = vmaxq_f32(m, vabsq_f32(vld1q_f32(x + i)));
    }
    float32x2_t h = vpmax_f32(vget_low_f32(m), vget_high_f32(m));
    return vget_lane_f32(vpmax_f32(h, h), 0);
}

/* 4-point Hermite, 4 outputs at a time. Output f reads the window
 * x[m .. m + 3], m = (frac + f * step) >> 16, at t = the low 16 bits. */
static void resample(const float *x, uint32_t frac, uint32_t step, float *out, unsigned frames)
{
    const float32x4_t half = vdupq_n_f32(0.5f), one5 = vdupq_n_f32(1.5f);
    const float32x4_t two5 = vdupq_n_f32(2.5f), two = vdupq_n_f32(2.0f);
    uint32x4_t p = { frac, frac + step, frac + 2 * step, frac + 3 * step };
    const uint32x4_t step4 = vdupq_n_u32(4 * step), low = vdupq_n_u32(0xffffu);

    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t x0 = vdupq_n_f32(0), x1 = x0, x2 = x0, x3 = x0;
        const float *w;
#define LANE(i) \
        w = x + ((frac + (f + i) * step) >> 16); \
        x0 = vld1q_lane_f32(w, x0, i); \
        x1 = vld1q_lane_f32(w + 1, x1, i); \
        x2 = vld1q_lane_f32(w + 2, x2, i); \
        x3 = vld1q_lane_f32(w + 3, x3, i);
        LANE(0) LANE(1) LANE(2) LANE(3)
#undef LANE
        float32x4_t t = vcvtq_n_f32_u32(vandq_u32(p, low), 16);
        float32x4_t c1 = vmulq_f32(half, vsubq_f32(x2, x0));
        float32x4_t c2 = vsubq_f32(vmlaq_f32(vmlsq_f32(x0, two5, x1), two, x2), vmulq_f32(half, x3));
        float32x4_t c3 = vmlaq_f32(vmulq_f32(half, vsubq_f32(x3, x0)), one5, vsubq_f32(x1, x2));
        float32x4_t y = vmlaq_f32(c2, c3, t);
        y = vmlaq_f32(c1, y, t);
        y = vmlaq_f32(x1, y, t);
        vst1q_f32(out + f, y);
        p = vaddq_u32(p, step4);
    }
}

/* The same at per-frame positions pos[0..frames) (a pitch ramp). */
static void resample_pos(const float *x, const uint32_t *pos, float *out, unsigned frames)
{
    const float32x4_t half = vdupq_n_f32(0.5f), one5 = vdupq_n_f32(1.5f);
    const float32x4_t two5 = vdupq_n_f32(2.5f), two = vdupq_n_f32(2.0f);
    const uint32x4_t low = vdupq_n_u32(0xffffu);

    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t x0 = vdupq_n_f32(0), x1 = x0, x2 = x0, x3 = x0;
        const float *w;
#define LANE(i) \
        w = x + (pos[f + i] >> 16); \
        x0 = vld1q_lane_f32(w, x0, i); \
        x1 = vld1q_lane_f32(w + 1, x1, i); \
        x2 = vld1q_lane_f32(w + 2, x2, i); \
        x3 = vld1q_lane_f32(w + 3, x3, i);
        LANE(0) LANE(1) LANE(2) LANE(3)
#undef LANE
        float32x4_t t = vcvtq_n_f32_u32(vandq_u32(vld1q_u32(pos + f), low), 16);
        float32x4_t c1 = vmulq_f32(half, vsubq_f32(x2, x0));
        float32x4_t c2 = vsubq_f32(vmlaq_f32(vmlsq_f32(x0, two5, x1), two, x2), vmulq_f32(half, x3));
        float32x4_t c3 = vmlaq_f32(vmulq_f32(half, vsubq_f32(x3, x0)), one5, vsubq_f32(x1, x2));
        float32x4_t y = vmlaq_f32(c2, c3, t);
        y = vmlaq_f32(c1, y, t);
        y = vmlaq_f32(x1, y, t);
        vst1q_f32(out + f, y);
    }
}

/* Debug builds: every sample read is checked against the playing voice's
 * plane and guard frames (chk_voice sets the window). */
#ifdef A8_DEBUG
static const int32_t *chk_lo, *chk_hi;
#define CHK_SPAN(p, n) do { if ((p) < chk_lo || (p) + (n) > chk_hi) DIAG_TRAP(TRAP_SV_READ); } while (0)
#else
#define CHK_SPAN(p, n) ((void)0)
#endif

/* Machine Bits: levels per unit amplitude. */
static float bits_levels(int bits)
{
    return fast_exp2((float)bits * 0.1f - 1.0f);
}

/* Quantises buf to q levels per unit (iq = 1 / q). */
static void apply_bits(float *buf, unsigned frames, float q, float iq)
{
    const float32x4_t iqv = vdupq_n_f32(iq);
    const uint32x4_t sign = vdupq_n_u32(0x80000000u), half = vreinterpretq_u32_f32(vdupq_n_f32(0.5f));
    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t s = vmulq_n_f32(vld1q_f32(buf + f), q);
        float32x4_t h = vreinterpretq_f32_u32(vorrq_u32(half, vandq_u32(vreinterpretq_u32_f32(s), sign)));
        vst1q_f32(buf + f, vmulq_f32(vcvtq_f32_s32(vcvtq_s32_f32(vaddq_f32(s, h))), iqv));
    }
}

/* Samples (stock, measured): mid-rise levels 2^(1 - 1.00845 bits) apart
 * (fit over 1-12 bits, within 0.2 %), no zero level, so 1 bit is a
 * full-scale square; after interpolation, before the level. No dither. */
/* d[f] = a[f] * b[f] (NEON; the same products as VFP with FZ/DN set). */
static void mul_frames(float *d, const float *a, const float *b, unsigned n)
{
    unsigned f = 0;

    for (; f + 4 <= n; f += 4) {
        vst1q_f32(d + f, vmulq_f32(vld1q_f32(a + f), vld1q_f32(b + f)));
    }
    for (; f < n; f++) {
        d[f] = a[f] * b[f];
    }
}

/* d[f] = a[f] * g */
static void scale_frames(float *d, const float *a, float g, unsigned n)
{
    unsigned f = 0;

    for (; f + 4 <= n; f += 4) {
        vst1q_f32(d + f, vmulq_n_f32(vld1q_f32(a + f), g));
    }
    for (; f < n; f++) {
        d[f] = a[f] * g;
    }
}

static void sample_bits(float *buf, unsigned n, int bits)
{
    if (bits >= BITS_MAX) {
        return;
    }
    const float32x4_t q = vdupq_n_f32(fast_exp2((float)bits * 0.100845f - 1.0f)), iq = vdupq_n_f32(1.0f / vgetq_lane_f32(q, 0));
    const float32x4_t lo = vdupq_n_f32(-1.0f), hi = vdupq_n_f32(0.99999994f), half = vdupq_n_f32(0.5f);
    for (unsigned f = 0; f < n; f += 4) {
        float32x4_t x = vmulq_f32(vminq_f32(vmaxq_f32(vld1q_f32(buf + f), lo), hi), q);
        float32x4_t t = vcvtq_f32_s32(vcvtq_s32_f32(x));
        /* floor: one less where truncation went up (x - t < 0) */
        t = vaddq_f32(t, vcvtq_f32_s32(vshrq_n_s32(vreinterpretq_s32_f32(vsubq_f32(x, t)), 31)));
        vst1q_f32(buf + f, vmulq_f32(vaddq_f32(t, half), iq));
    }
}

/* ---- sampler ---- */

#define SAMPLE_SCALE    1.0f
#define ENV_OFF         1e-5f
#define END_DECAY       0.996175f
#define FRAME           ((int64_t)1 << 32)
#define SMAX_STEP       (64 * FRAME)

void engine_samples_stop(void)
{
    uint32_t f;

    __asm__ volatile("mrs %0, cpsr\n cpsid i" : "=r"(f) :: "memory");
    for (int ch = 0; ch < CHANNELS; ch++) {
        sv[ch].on = 0;
        for (int z = 0; z < ZONES; z++) {
            zi[ch][z].sv.on = 0;
        }
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(f) : "memory");
}

/* A voice's plane is still its sample's (not unloaded or reloaded
 * elsewhere since it was picked up). */
static int sv_current(const struct svoice *v)
{
    const struct sample *sm;

    if (!samples_valid(v->smp)) {
        return 0;
    }
    sm = &samples[v->smp];
    return sm->state == SMP_READY && v->x && (v->x == sm->plane[0] || v->x == sm->plane[1]) &&
           v->pmax == ((int64_t)sm->frames - 1) * FRAME;
}

#ifdef A8_DEBUG
/* Positions may overshoot a limit by up to a step (the voice then wraps or
 * ends without reading there). */
static void chk_voice(const struct svoice *v)
{
    const struct sample *sm = &samples[v->smp];
    int64_t top = (int64_t)sm->frames * FRAME;

    if (!v->x || (const uint8_t *)(v->x - SAMPLE_GUARD) < samples_pool_lo() ||
        (const uint8_t *)(v->x + sm->frames + SAMPLE_GUARD) > samples_pool_hi()) {
        DIAG_TRAP(TRAP_SV_PLANE);
    }
    if (v->start < 0 || v->end > top || v->start >= v->end || v->lstart < 0 || v->lend > top ||
        v->lstart > v->lend || v->pos < -(int64_t)SMAX_STEP || v->pos > top + SMAX_STEP) {
        DIAG_TRAP(TRAP_SV_POS);
    }
    chk_lo = v->x - SAMPLE_GUARD;
    chk_hi = v->x + sm->frames + SAMPLE_GUARD;
}
#define CHK_VOICE(v) chk_voice(v)
#else
#define CHK_VOICE(v) ((void)0)
#endif

static const struct sample *zone_sample(int zch, int z)
{
    int i = zsrc(zch, z)->smp - 1;

    if (!samples_valid(i) || samples[i].state != SMP_READY) {
        return 0;
    }
    return &samples[i];
}

static int zone_count(int zch)
{
    int n = zones_count(&preset.ch[zch].s);

    if (preset.ch[zch].mode == MODE_STEREO) {
        int mn = zones_count(&preset.ch[param_ch(zch)].s);

        n = n > mn ? n : mn;
    }
    return n;
}

/* The list whose MinVoltages select on a Stereo/Right channel: the master's
 * until the right holds more zones or a boundary of its own. */
static const struct zone_cfg *zone_list(int zch)
{
    int pc = param_ch(zch);

    if (pc != zch) {
        return zones_bounds(&preset.ch[pc].s, &preset.ch[zch].s);
    }
    return preset.ch[zch].s.zone;
}

static int8_t zlast[CHANNELS];

/* The zone CV in mV, rounded to nearest. */
static int zone_mmv(const struct sampler_cfg *s, int pc)
{
    float v = cv_live(s->zones_cv, pc) * 1000.0f;

    return (int)(v + (v < 0.0f ? -0.5f : 0.5f));
}

/* Stock switches zones with a dead band about each boundary, from the zone
 * it picked last (a trigger's pick included); cur: the sounding zone, or -1
 * for that one. */
static int zone_hyst(int zch, const int16_t *minv, int n, int mmv, int cur)
{
    int z = zsel_zone_from(minv, n, mmv, cur < 0 ? zlast[zch] - 1 : cur);

    zlast[zch] = (int8_t)(z + 1);
    return z;
}

static int zone_for(const struct sampler_cfg *s, const struct zone_cfg *zones, int pc, int n, int zch, int cur)
{
    int lock = engine_zone_lock[zch];
    int16_t minv[ZONES];

    if (lock && lock <= n) {
        return lock - 1;
    }
    for (int z = 0; z < n; z++) {
        minv[z] = zones[z].minv;
    }
    return zone_hyst(zch, minv, n, zone_mmv(s, pc), cur);
}

/* MIX XFADE / ALL: a pick is the zones a trigger (or CONTINUOUS block) plays.
 * a, b: the XFADE pair, b -1 for one zone, t the weight of b; cur: the zone
 * the voltage falls in. */
struct zpick {
    int a, b, cur;
    float t;
};

#ifdef PROFILE_ZLOG
static void zlog_zv(int ch, int zv);
#endif

/* A channel's zone list as selection math sees it. */
struct zctx {
    int16_t minv[ZONES];
    int n, lo, hi, mv;
};

static void zctx_get(struct zctx *x, int zch, const struct sampler_cfg *s, int n)
{
    const struct zone_cfg *zl = zone_list(zch);

    for (int i = 0; i < n; i++) {
        x->minv[i] = zl[i].minv;
    }
    x->n = n;
    zsel_span(x->minv, n, s->range, &x->lo, &x->hi);
}

/* RANDOM and ADVANCE move the channel's virtual voltage x->mv: the zone
 * stock's index pick (STEP ZONE, BY ZONE) names, or -1 (the voltage's). */
static int zone_virtual_x(struct zctx *x, int zch, const struct sampler_cfg *s)
{
    struct zchan *q = &zc[zch];
    int zone;

    if (s->zones_rt == ZSEL_RANDOM) {
        q->zv = (int16_t)zsel_random(&rng_state, x->minv, x->n, x->lo, x->hi, s->rby, &zone);
    } else {
        q->zv = (int16_t)zsel_advance(x->minv, x->n, x->lo, x->hi, s->stepm, s->step, q->zv, q->zv_set, &q->k, &zone);
    }
    q->zv_set = 1;
    x->mv = q->zv;
#ifdef PROFILE_ZLOG
    zlog_zv(zch, q->zv);
#endif
    return zone;
}

static int zone_virtual(int zch, const struct sampler_cfg *s, int n)
{
    struct zctx x;
    int zone;

    zctx_get(&x, zch, s, n);
    zone = zone_virtual_x(&x, zch, s);
    return zone >= 0 ? zone : zsel_zone(x.minv, n, x.mv);
}

/* Zone 1's centre: where the first RANDOM / ADVANCE trigger of a load lands. */
static int zone_first_volts(int zch, const struct sampler_cfg *s, int n)
{
    const struct zone_cfg *zl = zone_list(zch);
    int16_t minv[ZONES];
    int lo, hi;

    for (int i = 0; i < n; i++) {
        minv[i] = zl[i].minv;
    }
    zsel_span(minv, n, s->range, &lo, &hi);
    return zsel_centre(minv, n, 0, lo, hi);
}

/* Loads zone z of channel zch (its sample, side and positions; s gives
 * the channel parameters) into v; the position is kept unless start. */
/* m x unit; skips libgcc's int64 conversions when there is no mod. */
static int64_t pmod_at(float m, int64_t unit)
{
    return m == 0.0f ? 0 : (int64_t)(m * (float)unit);
}

static int sv_zone(struct svoice *v, const struct sampler_cfg *s, int zch, int z, int start)
{
    const struct sample *sm = zone_sample(zch, z);
    const struct zone_cfg *zc = zsrc(zch, z);

    if (!sm) {
        return 0;
    }
    /* Position mods (stock, measured): a fifth of the sample per volt at
     * 1.00; the start is read at the trigger, the others live. */
    int64_t fr = sm->frames, unit = fr * FRAME / 5;
    int64_t a = (int64_t)zc->start * FRAME + pmod_at(v->pmod[0], unit);
    int64_t e = (zc->end == POS_END ? fr : zc->end) * FRAME + pmod_at(v->pmod[1], unit);
    e = e > fr * FRAME ? fr * FRAME : e < FRAME ? FRAME : e;
    a = a >= e ? e - FRAME : a < 0 ? 0 : a;
    a &= ~(FRAME - 1);
    e &= ~(FRAME - 1);
    if (e <= 0) {
        return 0;
    }
    /* LoopLength is a length even with LoopLengthIsEnd (stock, measured):
     * that flag only says which end stays put when the start moves. A
     * modulated start keeps the length and stops where the end meets the
     * sample's end. */
    int64_t ls = (int64_t)zc->loop_start * FRAME + pmod_at(v->pmod[2], unit), len;
    if (zc->loop_len == POS_END) {
        len = fr * FRAME - (int64_t)zc->loop_start * FRAME;
    } else {
        len = (int64_t)zc->loop_len << 27;
    }
    int64_t le;
    if (v->pmod[2] == 0.0f && v->pmod[3] == 0.0f) {
        le = ls + len > fr * FRAME ? fr * FRAME : ls + len;
        ls = ls > le - 4 * FRAME ? le - 4 * FRAME : ls;
        ls = ls < 0 ? 0 : ls;
    } else {
        len += pmod_at(v->pmod[3], unit);
        len = len < 4 * FRAME ? 4 * FRAME : len > fr * FRAME ? fr * FRAME : len;
        ls = ls > fr * FRAME - len ? fr * FRAME - len : ls < 0 ? 0 : ls;
        le = ls + len;
        le = le > fr * FRAME ? fr * FRAME : le;
    }
    v->zone = (uint8_t)z;
    v->smp = (int16_t)(sm - samples);
    v->x = sm->plane[zmirrored(zch, z) ? sm->plane[1] != sm->plane[0] && !(zc->side & 1) : zc->side & 1];
    v->pmax = ((int64_t)fr - 1) * FRAME;
    v->start = a;
    v->end = e;
    v->lstart = ls;
    v->lend = le;
    v->rev = s->reverse ^ revcv[zch];
    /* Reads are half a frame before the start in the direction of play
     * (stock, measured: bit-exact against its output; every frame at
     * unison is the average of two); the trigger frame already reads one
     * step on. */
    if (start) {
        v->pos = v->rev ? (v->end - FRAME / 2 > a ? v->end - FRAME / 2 : a) : v->start - FRAME / 2;
    }
    if (v->pos < -FRAME / 2 || v->pos > (v->rev ? v->pmax + FRAME / 2 : fr * FRAME)) {
        v->pos = v->pos < 0 ? -FRAME / 2 : v->rev ? v->pmax + FRAME / 2 : fr * FRAME;
    }
    CHK_VOICE(v);
    return 1;
}

/* Splice smoothing (stock, measured): the step at a splice is added back
 * to the output and decays by 1/64 a frame (time constant 64 frames). */
#define SPLICE_K        (63.0f / 64.0f)

static float sv_value(const int32_t *x, int64_t pos, int k)
{
    return interp_at(x, pos, k);
}

static void sv_splice(struct svoice *v, float old, int64_t pos)
{
    v->sd += old - sv_value(v->x, pos, v->k);
}

static void sv_smooth(struct svoice *v, float *out, unsigned n)
{
    float d = v->sd;

    if (d == 0.0f) {
        return;
    }
    /* Ends at a frame, not at the end of a call: the same in any block size. */
    for (unsigned f = 0; f < n && d != 0.0f; f++) {
        out[f] += d;
        d *= SPLICE_K;
        d = d * d < 1e-12f ? 0.0f : d;
    }
    v->sd = d;
}

static void sv_trigger(struct svoice *v, const struct sampler_cfg *s, const struct zone_cfg *zones, int zch,
                       int pc, int n, int force)
{
    int z;

    if (force >= 0) {
        z = force;
    } else if (engine_zone_lock[zch] && engine_zone_lock[zch] <= n) {
        z = engine_zone_lock[zch] - 1;
    } else if (s->zones_rt == ZSEL_RANDOM || s->zones_rt == ZSEL_ADVANCE) {
        z = zone_virtual(zch, s, n);
    } else {
        z = zone_for(s, zones, pc, n, zch, -1);
    }
    float old = s->splice && v->on && !v->tail ? sv_value(v->x, v->pos > v->pmax ? v->pmax : v->pos, v->k) : 0.0f;
    if (!sv_zone(v, s, zch, z, 1)) {
        v->on = 0;
        zc[zch].carry = 0;
        return;
    }
    if (s->splice && v->on && !v->tail) {
        sv_splice(v, old, v->pos);
    } else {
        v->sd = 0.0f;
    }
    if (!s->attack_from_current || !v->on) {
        v->env = 0.0f;
    }
    v->on = 1;
    v->tail = 0;
    v->stage = ENV_ATTACK;
    v->looping = s->loop_mode != LOOP_OFF;
    if (zc[zch].carry) {
        struct zchan *q = &zc[zch];

        if (s->attack_from_current || q->carry_hand) {
            v->env = q->carry_env;
        }
        if (q->carry_hand) {
            v->stage = q->carry_stage;
        }
        q->carry = 0;
    }
}

/* While a voice loops, reads at positions inside the loop see it as
 * periodic (stock's taps read past the loop, so a single-cycle loop clicks
 * every cycle; ours is deliberately better). A loop that fits is copied
 * once per call with its wraps around it; a longer one per run of reads
 * near its ends. */
#define WIN_MAX         (AUDIO_BLOCK * 64 + 2 * SAMPLE_GUARD + 4)

struct swin {
    const int32_t *loop;        /* the whole loop's copy, frame 0; 0 if too long */
    uint8_t tried;
    int32_t w[WIN_MAX];
};

/* Frames a..b, a read of the loop ls..le - 1 seen as periodic, into d. */
static int32_t *sv_copy(const int32_t *x, int ls, int le, int a, int b, int32_t *d)
{
    int len = le - ls;

    for (int i = a; i <= b;) {
        int src = i < ls ? le - 1 - (ls - 1 - i) % len : i < le ? i : ls + (i - le) % len;
        int n = i < ls ? ls - i : le - src;
        n = n < le - src ? n : le - src;
        n = n < b - i + 1 ? n : b - i + 1;
        const int32_t *p = x + src;
        int k = 0;
        for (; k + 4 <= n; k += 4) {
            vst1q_s32(d + k, vld1q_s32(p + k));
        }
        for (; k < n; k++) {
            d[k] = p[k];
        }
        d += n;
        i += n;
    }
    return d;
}

/* Where frame base is read from for reads (all inside the loop) touching
 * frames base + lo .. base + hi. */
static const int32_t *sv_wrapped(const struct svoice *v, struct swin *s, int64_t base, int lo, int hi)
{
    int ls = (int)(v->lstart >> 32), le = (int)((v->lend + FRAME - 1) >> 32), len = le - ls;
    int a = (int)base + lo, b = (int)base + hi;

    if ((b < le && a >= ls) || len < 4) {
        return v->x + base;
    }
    /* The first run copies only its own frames when that is less. */
    if (!s->tried && hi - lo + 1 < len + INTERP_REACH_LO + INTERP_REACH_HI) {
        s->tried = 1;
        s->loop = 0;
    } else if (s->tried < 2) {
        s->tried = 2;
        s->loop = len + INTERP_REACH_LO + INTERP_REACH_HI <= WIN_MAX ?
                  sv_copy(v->x, ls, le, ls - INTERP_REACH_LO, le - 1 + INTERP_REACH_HI, s->w), s->w + INTERP_REACH_LO - ls : 0;
    }
#ifdef A8_DEBUG
    chk_lo = s->w;
    chk_hi = s->loop ? s->w + len + INTERP_REACH_LO + INTERP_REACH_HI : s->w + (hi - lo + 1);
#endif
    if (s->loop) {
        return s->loop + base;
    }
    if (hi - lo + 1 > WIN_MAX) {
        return v->x + base;
    }
    sv_copy(v->x, ls, le, a, b, s->w);
    return s->w - lo;
}

#ifdef A8_DEBUG
#define CHK_UNWINDOW(v) chk_voice(v)
#else
#define CHK_UNWINDOW(v) ((void)0)
#endif

static int sv_in_loop(const struct svoice *v, int64_t pos)
{
    return v->looping && pos >= v->lstart && pos < v->lend;
}

static void sv_run(const struct svoice *v, const int32_t *x, const int64_t *q, const uint16_t *kk, float *out,
                   unsigned n)
{
#ifdef A8_DEBUG
    for (unsigned f = 0; f < n; f++) {
        CHK_SPAN(x + (q[f] >> 32) - INTERP_REACH_LO, INTERP_REACH_LO + INTERP_REACH_HI + 1);
    }
#endif
    interp_run(v->slot, x, q, kk, out, n);
    CHK_UNWINDOW(v);
}

/* interp_run over positions q (relative to frame base, monotonic if mono)
 * that may leave the loop: runs inside it read it periodically, runs
 * outside read the sample. */
static void sv_interp(struct svoice *v, int64_t base, const int64_t *q, const uint16_t *kk, float *out, unsigned n,
                      int mono, struct swin *win)
{
    int64_t qa = q[0] < q[n - 1] ? q[0] : q[n - 1], qb = q[0] < q[n - 1] ? q[n - 1] : q[0];

    for (unsigned f = 1; !mono && f < n; f++) {
        qa = q[f] < qa ? q[f] : qa;
        qb = q[f] > qb ? q[f] : qb;
    }
    int64_t pa = base * FRAME + qa, pb = base * FRAME + qb;
    if (!v->looping || pb < v->lstart || pa >= v->lend ||
        (base + (qa >> 32) - INTERP_REACH_LO >= v->lstart >> 32 &&
         base + (qb >> 32) + INTERP_REACH_HI < (v->lend + FRAME - 1) >> 32)) {
        sv_run(v, v->x + base, q, kk, out, n);
        return;
    }
    const int64_t ls = v->lstart - base * FRAME, le = v->lend - base * FRAME;
    for (unsigned f = 0, e; f < n; f = e) {
        int in = q[f] >= ls && q[f] < le;
        qa = qb = q[f];
        if (mono) {
            /* steps < 64 frames: a run never spans AUDIO_BLOCK * 64 */
            for (e = f + 1; e < n && (q[e] >= ls && q[e] < le) == in; e++) {
            }
            qa = q[f] < q[e - 1] ? q[f] : q[e - 1];
            qb = q[f] < q[e - 1] ? q[e - 1] : q[f];
        } else {
            for (e = f + 1; e < n && (q[e] >= ls && q[e] < le) == in; e++) {
                int64_t a = q[e] < qa ? q[e] : qa, b = q[e] > qb ? q[e] : qb;
                if ((b >> 32) - (a >> 32) > AUDIO_BLOCK * 64) {
                    break;
                }
                qa = a;
                qb = b;
            }
        }
        const int32_t *x = in ? sv_wrapped(v, win, base, (int)(qa >> 32) - INTERP_REACH_LO,
                                           (int)(qb >> 32) + INTERP_REACH_HI) : v->x + base;
        sv_run(v, x, q + f, kk + f, out + f, e - f);
    }
}

/* The next frame (read at v->pos + ds) is past the loop/end: wraps it
 * (returns 1 to go on; v->pos is then one ds short of the wrapped read) or
 * starts the tail. */
static int sv_boundary(struct svoice *v, int64_t ds)
{
    int64_t pos = v->pos + ds, w = pos;

    DIAG_IRQ(DT_IRQ_SV_BOUNDARY, v->ch | (v->slot + 1) << 8);

    float old = v->splice && v->looping ? sv_value(v->x, pos < 0 ? 0 : pos > v->pmax ? v->pmax : pos, v->k) : 0.0f;
    int wrap = 0;

    if (!v->rev) {
        if (v->looping && pos >= v->lstart && v->lend > v->lstart) {
            w = v->lstart + (pos - v->lend) % (v->lend - v->lstart);
            wrap = 1;
        } else if (v->looping && pos < v->lstart) {
            w = v->lstart;
            wrap = 1;
        }
    } else if (v->looping && pos < v->lend && v->lend > v->lstart) {
        int64_t r = (v->lstart - pos) % (v->lend - v->lstart);
        w = r ? v->lend - r : v->lstart;
        wrap = 1;
    }
    if (wrap) {
        v->pos = w - ds;
        if (v->splice) {
            sv_splice(v, old, w);
        }
        return 1;
    }
    v->tail = 1;
    return 0;
}

/* Past the end: stock holds the last value and lets it die away (time
 * constant ~5.4 ms, measured) instead of stepping to zero. */
static void sv_tail(struct svoice *v, float *out, unsigned o, unsigned n)
{
    for (unsigned f = o; f < n; f++) {
        v->last *= v->tail ? END_DECAY : 0.0f;
        out[f] = v->last;
    }
    if (v->tail && v->last * v->last < ENV_OFF * ENV_OFF) {
        v->on = 0;
    }
}

static int64_t sv_limit(const struct svoice *v)
{
    return v->rev ? (v->looping ? v->lstart : v->start) : (v->looping ? v->lend : v->end);
}

/* Plays n frames of v into out (unscaled) at a constant step (Q25, > 0);
 * returns frames written before it ended (the rest zeroed). Each frame
 * advances, then reads (stock). */
static unsigned sv_play(struct svoice *v, int32_t step, int kern, float *out, unsigned n)
{
    const int64_t d = (int64_t)step << 7, ds = v->rev ? -d : d;
    unsigned o = 0;
    int guard = 0;
    struct swin win;

    win.tried = 0;
    v->k = (uint16_t)kern;

    while (o < n && v->on && !v->tail && guard++ < 64) {
        int64_t pos = v->pos, lim = sv_limit(v), room = v->rev ? pos - lim : lim - pos - 1;
        unsigned k = n - o;

        if (room < d * k) {
            k = room < d ? 0 : (unsigned)(room / d);
        }
        if (!k) {
            if (sv_boundary(v, ds)) {
                continue;
            }
            break;
        }
        int64_t last = pos + ds * k, base = (v->rev ? last : pos + ds) >> 32;
        int64_t q[AUDIO_BLOCK];
        uint16_t kk[AUDIO_BLOCK];
        int64_t r = pos - base * FRAME;
        for (unsigned f = 0; f < k; f++) {
            r += ds;
            q[f] = r;
            kk[f] = (uint16_t)kern;
        }
        if (v->unread) {
            memset(out + o, 0, k * sizeof(*out));
        } else {
            sv_interp(v, base, q, kk, out + o, k, 1, &win);
            sv_smooth(v, out + o, k);
        }
        for (unsigned f = 0; v->trace && f < k; f++) {
            v->trace[o + f] = base * FRAME + q[f];
        }
        v->pos = last;
        o += k;
        v->last = out[o - 1];
    }
    sv_tail(v, out, o, n);
    return o;
}

/* The same with a step per frame (Q25, signed: below zero plays
 * backwards, LinFM shuttle), if off a position offset per frame (Q16
 * frames; phase mod; reads outside a loop as stock does, but stays inside
 * the sample), Aliasing per frame (ax: interp_alias_x values) and splice
 * smoothing. Backwards stops at the start (forward again from there). */
static unsigned sv_play_steps(struct svoice *v, const int32_t *steps, const int32_t *off, const float *fbi,
                              const float *fbg, const int16_t *ax, float *out, unsigned n)
{
    unsigned o = 0;
    int guard = 0;
    int64_t q[AUDIO_BLOCK];
    struct swin win;
    uint16_t kk[AUDIO_BLOCK];
    int32_t smin = 0;

    win.tried = 0;
    for (unsigned f = 0; f < n; f++) {
        uint32_t a = steps[f] < 0 ? 0u - (uint32_t)steps[f] : (uint32_t)steps[f];
        smin = steps[f] < smin ? steps[f] : smin;
        kk[f] = (uint16_t)interp_kernel(ax[f], a);
    }
    if (n) {
        v->k = kk[n - 1];
    }
    while (o < n && v->on && !v->tail && guard++ < 64) {
        int64_t p = v->pos, lim = sv_limit(v), base = p >> 32;
        unsigned k = 0;

        if (!off && !fbi && smin >= 0 && !v->rev && !v->trace) {
            const int64_t b = base * FRAME;
            while (o + k < n) {
                int64_t np = p + (int64_t)steps[o + k] * 128;
                if (np >= lim) {
                    break;
                }
                p = np;
                q[k++] = p - b;
            }
        } else if (!off && !fbi && smin >= 0) {
            while (o + k < n) {
                int64_t d = (int64_t)steps[o + k] * 128, np = v->rev ? p - d : p + d;
                if (v->rev ? np < lim : np >= lim) {
                    break;
                }
                p = np;
                if (v->trace) {
                    v->trace[o + k] = p;
                }
                q[k++] = p - base * FRAME;
            }
        }
        while (o + k < n && (off || fbi || smin < 0)) {
            int32_t st = steps[o + k];
            int64_t d = (int64_t)st * 128, np = v->rev ? p - d : p + d;
            if (st < 0) {
                int64_t b = v->rev ? (v->looping && p < v->lend ? v->lend - FRAME : v->end - FRAME) :
                                     (v->looping && p >= v->lstart ? v->lstart : v->start);
                np = v->rev ? (np > b ? b : np) : (np < b ? b : np);
            } else if (v->rev ? np < lim : np >= lim) {
                break;
            }
            p = np;
            if (v->trace) {
                v->trace[o + k] = p;
            }
            int64_t a = p;
            if (off || fbi) {
                a += (int64_t)(off ? off[o + k] : (int32_t)(fbi[o + k] * v->fb * 65536.0f)) * 65536;
                a = a < 0 ? 0 : a > v->pmax ? v->pmax : a;
            }
            q[k] = a - base * FRAME;
            if (fbi) {
                int i = (int)(q[k] >> 32);
                const int32_t *x = sv_in_loop(v, a) ?
                                   sv_wrapped(v, &win, base, i - INTERP_REACH_LO, i + INTERP_REACH_HI) : v->x + base;
                CHK_SPAN(x + i - INTERP_REACH_LO, INTERP_REACH_LO + INTERP_REACH_HI + 1);
                out[o + k] = interp_at(x, q[k], kk[o + k]) + v->sd;
                CHK_UNWINDOW(v);
                v->sd *= SPLICE_K;
                v->fb = out[o + k] * fbg[o + k];
            }
            k++;
            if (p - base * FRAME > ((int64_t)1 << 46) || p - base * FRAME < -((int64_t)1 << 46)) {
                break;
            }
        }
        if (!k) {
            int64_t d = (int64_t)steps[o] * 128;
            if (sv_boundary(v, v->rev ? -d : d)) {
                continue;
            }
            break;
        }
        if (!fbi && v->unread) {
            memset(out + o, 0, k * sizeof(*out));
        } else if (!fbi) {
            sv_interp(v, base, q, kk + o, out + o, k, !off && smin >= 0, &win);
            sv_smooth(v, out + o, k);
        }
        v->pos = p;
        o += k;
        v->last = out[o - 1];
    }
    sv_tail(v, out, o, n);
    return o;
}

/* Stock's envelope (measured in the emulator): the attack approaches full
 * level exponentially with a time constant of Attack; the release falls
 * 47.5 dB per Release time, exponentially. Per-frame factors. */
#define REL_DB          47.2f

static float env_attack(uint32_t tenth_ms)
{
    return tenth_ms ? 1.0f - fast_exp2(-14426.95f / ((float)tenth_ms * AUDIO_RATE)) : 1.0f;
}

static float env_release(uint32_t tenth_ms)
{
    return tenth_ms ? fast_exp2(-REL_DB * 0.166096f * 10000.0f / ((float)tenth_ms * AUDIO_RATE)) : 0.0f;
}

/* Frames of a block (bit per frame) trigger source src was held. */
static uint32_t held_word(int src, uint32_t block)
{
    const struct held_hist *h = &held_hist[block % HELD_BLOCKS];

    if (src < 8) {
        return h->gate[src];
    }
    return (src < TRIG_SRC_LATCH ? (h->buttons >> (src - 8)) & 1 :
            src < TRIG_SRC_AUTO ? (h->latched >> (src - TRIG_SRC_LATCH)) & 1 : 0) ? ~0u : 0u;
}

/* Frames of this block trigger source src is held, as it was d frames ago
 * (the note's start delay). */
static uint32_t fired_held(int src, unsigned d)
{
    unsigned q = d / AUDIO_BLOCK, r = d % AUDIO_BLOCK;
    uint32_t a = held_word(src, block_now - q);

    return r ? a << r | held_word(src, block_now - q - 1) >> (AUDIO_BLOCK - r) : a;
}

/* Frames from `from` (of n) that held stays set. */
static unsigned held_run(uint32_t held, unsigned from, unsigned n)
{
    uint32_t m = ~(held >> from);
    unsigned k = m ? (unsigned)__builtin_ctz(m) : 32u;

    return k < n ? k : n;
}

/* Per frame: attack e += (1 - e) a; release e *= r while above ENV_OFF,
 * then 0 (ended); buf *= e. In NEON lanes: with FPSCR's flush-to-zero and
 * default NaN the same results as VFP, without its unpipelined latency. */
static float env_run(struct svoice *v, float e, float a, float r, float *buf, unsigned from, unsigned n, int *ended)
{
    float32x2_t ev = vdup_n_f32(e);

    if (v->stage == ENV_ATTACK) {
        const float32x2_t one = vdup_n_f32(1.0f), av = vdup_n_f32(a);
        if (vget_lane_f32(vmla_f32(ev, vsub_f32(one, ev), av), 0) == e) {
            /* settled (it stops one step short of 1.0): a constant gain */
            unsigned f = from;
            for (; f + 4 <= n; f += 4) {
                vst1q_f32(buf + f, vmulq_n_f32(vld1q_f32(buf + f), e));
            }
            for (; f < n; f++) {
                buf[f] *= e;
            }
            return e;
        }
        for (unsigned f = from; f < n; f++) {
            ev = vmla_f32(ev, vsub_f32(one, ev), av);
            vst1_lane_f32(buf + f, vmul_f32(vld1_dup_f32(buf + f), ev), 0);
        }
    } else {
        const float32x2_t rv = vdup_n_f32(r), off = vdup_n_f32(ENV_OFF);
        uint32x2_t live = vdup_n_u32(~0u);
        for (unsigned f = from; f < n; f++) {
            /* e >= 0: ordered as its bits (vcgt_f32 compiles to VFP compares) */
            uint32x2_t m = vcgt_s32(vreinterpret_s32_f32(ev), vreinterpret_s32_f32(off));
            live = vand_u32(live, m);
            ev = vreinterpret_f32_u32(vand_u32(vreinterpret_u32_f32(vmul_f32(ev, rv)), m));
            vst1_lane_f32(buf + f, vmul_f32(vld1_dup_f32(buf + f), ev), 0);
        }
        if (!vget_lane_u32(live, 0)) {
            *ended = 1;
        }
    }
    return vget_lane_f32(ev, 0);
}

/* Envelope over buf[from..n) and the gate logic; held: frames still held.
 * Returns 1 if the voice dies away within, to stop after it has played. */
static int sv_env(struct svoice *v, const struct sampler_cfg *s, int src, unsigned held, float *buf, unsigned from, unsigned n,
                  float at_k, float rl_k)
{
    uint32_t at = (uint32_t)((float)s->attack * at_k), rl = (uint32_t)((float)s->release * rl_k);
    if (at != v->at_ms || !v->at_c) {
        v->at_ms = at;
        v->at_c = env_attack(at);
    }
    if (rl != v->rl_ms || !v->rl_c) {
        v->rl_ms = rl;
        v->rl_c = env_release(rl);
    }
    float a = v->at_c, r = v->rl_c;
    float e = v->env;
    int ended = 0;
    unsigned k = held < from ? from : held < n ? held : n;

    e = env_run(v, e, a, r, buf, from, k, &ended);
    /* Gated: the gate's fall releases. One shot: only an unlatch does. */
    if (k < n && v->stage != ENV_RELEASE &&
        (s->play_mode == PLAY_GATED || (src >= TRIG_SRC_LATCH && src < TRIG_SRC_AUTO))) {
        v->stage = ENV_RELEASE;
    }
    /* Loop gated, either play mode: the gate's fall leaves the loop at its
     * end and the rest of the sample plays (stock). */
    if (k < n && s->loop_mode == LOOP_GATED) {
        v->looping = 0;
    }
    v->env = env_run(v, e, a, r, buf, k, n, &ended);
    return ended;
}

/* Stock's scales at 1.00, measured in the emulator: PitchCV 2 oct/V,
 * ExpFM 0.2 oct/V; LinFM adds 0.4 frames per output frame per volt whatever
 * the pitch and the file's rate (below zero it plays backwards: shuttle);
 * ExpAM 6 dB per 5 V;
 * LinAM the level times 1 + 0.2/V. */
static float smod(const struct sampler_cfg *s, int i, int pc)
{
    return s->mod[i].src ? engine_cv(s->mod[i].src, pc) * (float)s->mod[i].amt * 0.01f : 0.0f;
}

/* A route's voltage at each frame of the block, 0 when off. */
static float hold_buf[12][AUDIO_BLOCK] __attribute__((aligned(16)));
static unsigned hold_n;

/* A held input as a constant buffer (a block has at most nine routes). */
static const float *hold_frames(int src, int ch)
{
    float *b = hold_buf[hold_n++ % 12];
    float v = engine_cv(src, ch);

    for (unsigned f = 0; f < AUDIO_BLOCK; f++) {
        b[f] = v;
    }
    return b;
}

static __attribute__((noinline)) const float *route_held(int src, int ch)
{
    return (src >= CV_REL_A && src <= CV_REL_C) || (src >= CV_ABS && src < CV_SRC_COUNT) ? hold_frames(src, ch) : 0;
}

static inline __attribute__((always_inline)) const float *route_frames(int src, int ch)
{
    if (__builtin_expect(cv_hold && (cv_hold_all || cv_pitch), 0)) {
        return route_held(src, ch);
    }
    if (src >= CV_REL_A && src <= CV_REL_C) {
        return cv_frames(ch * 3 + (src - CV_REL_A));
    }
    if (src >= CV_ABS && src < CV_SRC_COUNT) {
        return cv_frames(src - CV_ABS);
    }
    return 0;
}

/* Audio-rate routes of a sample voice: pitch (PitchCV, ExpFM, LinFM) and
 * level (MLevelMod, ExpAM, LinAM) per frame. */
struct sroutes {
    const float *pitch, *expfm, *linfm, *level, *expam, *linam;
    int32_t ap, ap3, ae;        /* PitchCV, ExpFM amounts (Q15) */
    int16_t al;                 /* LinFM */
    float kv, kx, ka;
};

static void sroutes_get(struct sroutes *r, const struct channel_cfg *c, int pc)
{
    const struct sampler_cfg *s = &c->s;

    hold_n = 0;
    cv_pitch = 1;
    r->pitch = route_frames(c->mod[D_PITCH].src, pc);
    r->expfm = route_frames(s->mod[SM_EXPFM].src, pc);
    r->linfm = route_frames(s->mod[SM_LINFM].src, pc);
    cv_pitch = 0;
    r->level = route_frames(c->mod[D_LEVEL].src, pc);
    r->expam = route_frames(s->mod[SM_EXPAM].src, pc);
    r->linam = route_frames(s->mod[SM_LINAM].src, pc);
    r->ap = pitch_amount(c->mod[D_PITCH].amt);
    r->ap3 = (r->ap + 4) >> 3;
    r->ae = pitch_amount(s->mod[SM_EXPFM].amt);
    r->al = (int16_t)pitch_amount(s->mod[SM_LINFM].amt);
    r->kv = per_volt(D_LEVEL) * (float)c->mod[D_LEVEL].amt * 0.01f;
    r->kx = 12.04f * (float)s->mod[SM_EXPAM].amt * 0.01f;
    r->ka = 0.2f * (float)s->mod[SM_LINAM].amt * 0.01f;
}

/* fast_exp2 on 4 lanes (same polynomial), -32 < x < 32. Float vector
 * compares would be scalarised by GCC (not IEEE on NEON), so floor() is a
 * truncation of x + 32. */
static inline float32x4_t exp2_4(float32x4_t x)
{
    int32x4_t i = vsubq_s32(vcvtq_s32_f32(vaddq_f32(x, vdupq_n_f32(32.0f))), vdupq_n_s32(32));
    float32x4_t xi = vcvtq_f32_s32(i);
    float32x4_t f = vsubq_f32(x, xi);
    float32x4_t p = vmlaq_n_f32(vdupq_n_f32(0.0013333f), f, 0.0001540f);
    p = vmlaq_f32(vdupq_n_f32(0.0096181f), p, f);
    p = vmlaq_f32(vdupq_n_f32(0.0555041f), p, f);
    p = vmlaq_f32(vdupq_n_f32(0.2402265f), p, f);
    p = vmlaq_f32(vdupq_n_f32(0.6931472f), p, f);
    p = vmlaq_f32(vdupq_n_f32(1.0f), p, f);
    int32x4_t e = vshlq_n_s32(i, 23);
    return vreinterpretq_f32_s32(vaddq_s32(vreinterpretq_s32_f32(p), e));
}

/* CV volts as stock's signed 16-bit values (1 V = 6553.6), in 32-bit lanes. */
static inline int32x4_t cv16(const float *v)
{
    float32x4_t x = vmulq_n_f32(vld1q_f32(v), 6553.6f);
    float32x4_t h = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_f32(x), vdupq_n_u32(0x80000000u)),
                                                    vreinterpretq_u32_f32(vdupq_n_f32(0.5f))));
    return vmovl_s16(vqmovn_s32(vcvtq_s32_f32(vaddq_f32(x, h))));
}

/* Per-frame steps (Q25) over the whole block from the log-pitch lp
 * (pitch.h): PitchCV and ExpFM added to it, LinFM to the step. */
static void sroutes_steps(const struct sroutes *r, int32_t lp, int32_t *steps, unsigned frames)
{
    const int32x4_t base = vdupq_n_s32(lp);

    for (unsigned f = 0; f < frames; f += 4) {
        int32x4_t e = vdupq_n_s32(0), cp = e;
        if (r->expfm) {
            e = vrshrq_n_s32(vmulq_n_s32(cv16(r->expfm + f), r->ae), 3);
        }
        if (r->pitch) {
            cp = cv16(r->pitch + f);
            e = vaddq_s32(e, vmulq_n_s32(cp, r->ap));
        }
        e = vmlaq_n_s32(vrshrq_n_s32(e, 1), cp, r->ap3);
        int32x4_t st = pitch_step4(vqaddq_s32(e, base));
        if (r->linfm) {
            int16x4_t l = vqrdmulh_n_s16(vmovn_s32(cv16(r->linfm + f)), r->al);
            st = vqaddq_s32(st, vshll_n_s16(l, 11));
        }
        vst1q_s32(steps + f, st);
    }
}

/* buf[from..to) = pre[0..) times per-frame gains over the whole block. */
static void sroutes_gain(const struct sroutes *r, const struct channel_cfg *c, int zone_tenths, float *buf,
                         const float *pre, unsigned from, unsigned to)
{
    const float32x4_t lo = vdupq_n_f32(SLEVEL_MIN), hi = vdupq_n_f32(LEVEL_MAX), zero = vdupq_n_f32(0.0f);
    const float32x4_t base = vdupq_n_f32((float)c->level), zl = vdupq_n_f32((float)zone_tenths);
    const float32x4_t kv = vdupq_n_f32(r->kv), kx = vdupq_n_f32(r->kx), ka = vdupq_n_f32(r->ka);
    const float32x4_t kdb = vdupq_n_f32(0.1f / 6.0205999f), sc = vdupq_n_f32(SAMPLE_SCALE);
    const float32x4_t am0 = vdupq_n_f32(c->s.linam_ext_env ? 0.0f : 1.0f);
    const int32x4_t off_db = vdupq_n_s32(SLEVEL_MIN);
    float g[AUDIO_BLOCK] __attribute__((aligned(16)));
    unsigned frames = (to + 3u) & ~3u;

    for (unsigned f = from & ~3u; f < frames; f += 4) {
        float32x4_t db = base;
        if (r->level) {
            db = vmlaq_f32(db, vld1q_f32(r->level + f), kv);
        }
        db = vaddq_f32(vminq_f32(vmaxq_f32(db, lo), hi), zl);
        if (r->expam) {
            db = vmlaq_f32(db, vld1q_f32(r->expam + f), kx);
        }
        uint32x4_t off = vcleq_s32(vcvtq_s32_f32(db), off_db);
        float32x4_t gv = vmulq_f32(exp2_4(vmulq_f32(db, kdb)), sc);
        if (r->linam) {
            gv = vmulq_f32(gv, vmaxq_f32(vmlaq_f32(am0, vld1q_f32(r->linam + f), ka), zero));
        } else {
            gv = vmulq_f32(gv, am0);
        }
        off = vorrq_u32(off, vmvnq_u32(vceqq_f32(gv, gv)));       /* NaN: silent */
        vst1q_f32(g + f, vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(gv), off)));
    }
    if (!from) {
        for (unsigned f = 0; f < frames; f += 4) {
            vst1q_f32(buf + f, vmulq_f32(vld1q_f32(pre + f), vld1q_f32(g + f)));
        }
        return;
    }
    for (unsigned f = from; f < to; f++) {
        buf[f] = pre[f - from] * g[f];
    }
}

/* Phase mod: PMIndex 1.00 = 256 frames, PMIndexMod 51.2 frames/V at 1.00
 * (stock); the modulator at full scale (a channel before its level, a
 * sampling input; a CV at PM_CV_FS volts) moves the read position by the
 * index. */
#define PM_FRAMES       256.0f
#define PM_MOD_FRAMES   51.2f
#define PM_CV_FS        5.0f

static const float *pm_channel(int src)
{
    return chmod[(chout_done >> src) & 1 ? chout_cur : chout_cur ^ 1u][src];
}

/* Offsets for each frame of the block: 1 (offq, Q16 frames);
 * 0 when phase mod is off; 2 for the channel itself as the source (off =
 * the index as floats, frames per unit of its own last output frame). */
static int pm_offsets(const struct channel_cfg *c, int out_ch, int pc, float *off, int32_t *offq, unsigned frames)
{
    float in[AUDIO_BLOCK] __attribute__((aligned(16)));
    const struct sampler_cfg *s = &c->s;
    const float *iv = route_frames(s->mod[SM_PMINDEX].src, pc), *m = 0;
    float base = (float)s->pm_index * (PM_FRAMES / 100.0f), ik = PM_MOD_FRAMES * (float)s->mod[SM_PMINDEX].amt * 0.01f;
    float mk = 1.0f;
    int src = s->pm_source;

    if (!s->pm_index && !iv) {
        return 0;
    }
    if (src == out_ch) {
        m = 0;
    } else if (src < CHANNELS) {
        m = pm_channel(src);
    } else if (src == PM_CV) {
        m = route_frames(s->mod[SM_PHASE].src, pc);
        mk = (float)s->mod[SM_PHASE].amt * (0.01f / PM_CV_FS);
        if (!m) {
            return 0;
        }
    } else if (src == PM_LEFT || src == PM_RIGHT) {
        int side = src == PM_RIGHT;
        for (unsigned f = 0; f < frames; f++) {
            in[f] = (float)sample_in[f][side] * (1.0f / 2147483648.0f);
        }
        m = in;
    } else {
        return 0;
    }
    const float32x4_t zero = vdupq_n_f32(0.0f), top = vdupq_n_f32(PM_FRAMES);
    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t ix = vdupq_n_f32(base);
        if (iv) {
            ix = vminq_f32(vmaxq_f32(vmlaq_n_f32(ix, vld1q_f32(iv + f), ik), zero), top);
        }
        if (m) {
            vst1q_s32(offq + f, vcvtq_n_s32_f32(vmulq_f32(vmulq_n_f32(vld1q_f32(m + f), mk), ix), 16));
        } else {
            vst1q_f32(off + f, ix);
        }
    }
    return m ? 1 : 2;
}

/* Grains (Tallent, fw/tallent/grains.c) on a sample channel: its voice
 * plays on and steers them, and they replace its output before Bits and
 * the envelope. A pair's master renders both sides and the Stereo/Right
 * channel takes its own (render_order puts the master first). */
static int grain_pair(int ch)
{
    return ch + 1 < CHANNELS && preset.ch[ch + 1].mode == MODE_STEREO;
}

static int grain_dep(int ch)
{
    return preset.ch[ch].mode == MODE_STEREO && param_ch(ch) == ch - 1 &&
           (fx_grain(ch - 1) || tlock_pair(ch - 1)) ? ch - 1 : -1;
}

static void grain_rest(int ch)
{
    struct grain_state *s = &grain_st[ch];

    for (unsigned n = 0; n < GRAINS; n++) {
        s->grains[n].phase_step = 0;
    }
    s->heard = GRAIN_PARKED;
}

static void grain_part(int ch, int ix, int rix, const struct grain_tuning *t, const struct svoice *v,
                       const int64_t *trace, const int32_t *steps, int32_t step, float *pre, unsigned from, unsigned n)
{
    const struct sample *sm = &samples[v->smp];
    int64_t s = v->start >> 32, e = v->end >> 32, ls = v->lstart >> 32, le = v->lend >> 32;
    int64_t a = v->rev ? e - le : ls - s, len = le - ls;
    int pair = grain_pair(ch);
    const int32_t *left = pair ? sm->plane[0] : v->x;
    struct grain_zone z;
    uint32_t at[AUDIO_BLOCK];
    int32_t st[AUDIO_BLOCK], gl[AUDIO_BLOCK], gr[AUDIO_BLOCK];

    z.pcm = v->rev ? left + e - 1 : left + s;
    z.dir = v->rev ? -1 : 1;
    z.right = pair ? (int32_t)(sm->plane[1] - sm->plane[0]) : 0;
    z.frames = (uint32_t)(e - s);
    z.loop = 0;
    z.turn = z.frames;
    if (a >= 0 && a < e - s && len > 0 && len < e - s - a) {
        z.loop = (uint32_t)a;
        z.turn = (uint32_t)(a + len);
    }
    for (unsigned f = 0; f < n; f++) {
        int64_t fr = (trace[f] + FRAME / 2) >> 32;
        at[f] = trace[f] == INT64_MIN ? GRAIN_PARKED : (uint32_t)(v->rev ? e - 1 - fr : fr - s);
        st[f] = steps ? steps[f] : step;
    }
    grain_render(&grain_st[ix], t, &z, pair, at, st, gl, gr, n);
    for (unsigned f = 0; f < n; f++) {
        pre[f] = (float)gl[f] * (1.0f / 2147483648.0f);
    }
    if (pair) {
        for (unsigned f = 0; f < n; f++) {
            grain_right[rix][from + f] = (float)gr[f] * (1.0f / 2147483648.0f);
        }
        grain_right_ok[rix] = 1;
        right_ok_set = 1;
    }
}

/* How a part of a block renders the voice: at a constant step (sv_play)
 * or a step per frame; the arrays start at the part's first frame. */
struct svr {
    int per_frame, kern;
    int32_t step;
    const int32_t *steps, *po;
    const float *fbi, *ev;
    const int16_t *ax;
};

static int32_t svr_step(const struct svr *r, unsigned f)
{
    return r->per_frame ? r->steps[f] : r->step;
}

/* Frames o..o + k of the part into out[o..]. */
static void sv_render(struct svoice *v, const struct svr *r, float *out, unsigned o, unsigned k)
{
    if (r->per_frame) {
        sv_play_steps(v, r->steps + o, r->po ? r->po + o : 0, r->fbi ? r->fbi + o : 0, r->ev + o, r->ax + o, out + o, k);
    } else {
        sv_play(v, r->step, r->kern, out + o, k);
    }
}

static void tl_q31s(const float *in, int32_t *out, unsigned n)
{
    unsigned f = 0;

    for (; f + 4 <= n; f += 4) {
        vst1q_s32(out + f, vcvtq_n_s32_f32(vld1q_f32(in + f), 31));
    }
    for (; f < n; f++) {
        float x = in[f] * 2147483648.0f;
        out[f] = x >= 2147483520.0f ? 0x7fffffff : x <= -2147483648.0f ? (int32_t)0x80000000 : (int32_t)x;
    }
}

static int32_t tl_q31(float x)
{
    x *= 2147483648.0f;
    return x >= 2147483520.0f ? 0x7fffffff : x <= -2147483648.0f ? (int32_t)0x80000000 : (int32_t)x;
}

/* What rendering changes in a voice, to render a run again. */
struct sv_mark {
    int64_t pos;
    float last, fb, sd;
    uint16_t k;
    uint8_t on, tail;
};

static void sv_mark(const struct svoice *v, struct sv_mark *m)
{
    *m = (struct sv_mark){ v->pos, v->last, v->fb, v->sd, v->k, v->on, v->tail };
}

static void sv_unmark(struct svoice *v, const struct sv_mark *m)
{
    v->pos = m->pos;
    v->last = m->last;
    v->fb = m->fb;
    v->sd = m->sd;
    v->k = m->k;
    v->on = m->on;
    v->tail = m->tail;
}

/* Time Lock (Tallent, fw/src/tlock.c): the voice renders in runs up to
 * the frames where its lock may move it; each frame then goes through the
 * lock (Q31) and a move sets where the next frame reads. A run that went
 * past a move (the lock re-engaged inside it) is rendered again up to the
 * move from the voice as it was. A wait (the slice ran out) holds the voice
 * without reading it. */
static void tl_render(int ch, int rix, struct svoice *v, const struct svr *r, float *pre, unsigned from, unsigned n)
{
    struct tlock_ch L;
    int64_t trace[AUDIO_BLOCK];
    float spare[AUDIO_BLOCK];
    unsigned o = 0;

    if (!v->on || v->tail || v->rev ||
        !tlock_begin(ch, v->zone, v->start, v->end, v->lstart, v->lend, v->looping, svr_step(r, 0), &L)) {
        tlock_idle(ch);
        sv_render(v, r, pre, 0, n);
        return;
    }
    if (L.pair) {
        if (!tl_right_ok[rix]) {
            for (unsigned f = 0; f < AUDIO_BLOCK; f++) {
                tl_rgain[rix][f] = TL_NONE;
                tl_rwrite[rix][f] = INT64_MIN;
            }
        }
        tl_right_ok[rix] = 1;
        right_ok_set = 1;
    }
    for (unsigned f = 0; f < n; f++) {
        trace[f] = INT64_MIN;
    }
    while (o < n) {
        int standing, moved = 0;
        unsigned k = timelock_quiet(L.l, L.z, L.k ? L.k + from + o : 0, n - o, &standing), i;
        struct sv_mark was;

        /* A voice that moved by itself (a trigger, a zone switch) engages
         * the lock again on its first frame: that frame alone first. */
        if (!timelock_follows(L.l, L.z, L.zone, v->pos + (int64_t)svr_step(r, o) * 128, svr_step(r, o))) {
            k = 1;
            standing = 0;
        }
        sv_mark(v, &was);

        if (standing) {
            for (i = 0; i < k; i++) {
                trace[o + i] = v->pos + (int64_t)svr_step(r, o + i) * 128;
                pre[o + i] = 0.0f;
            }
        } else {
            v->trace = trace + o;
            sv_render(v, r, pre, o, k);
            v->trace = 0;
        }
        int32_t x[AUDIO_BLOCK] __attribute__((aligned(16)));
        struct lock_out lo[AUDIO_BLOCK];
        int64_t to;
        int ended;

        unsigned stage = prof_to(PS_TL);
        tl_q31s(pre + o, x, k);
        i = timelock_run(L.l, L.z, L.zone, L.pair, L.own, L.k ? L.k + from + o : 0, trace + o,
                         r->per_frame ? r->steps + o : 0, r->step, x, lo, L.streams, k, &to, &moved);
        ended = moved < 0;
        moved = moved > 0;
        for (unsigned j = 0; j < i; j++) {
            if (lo[j].mixed) {
                pre[o + j] = (float)x[j] * (1.0f / 2147483648.0f);
            }
        }
        prof_to(stage);
        if (L.pair) {
            for (unsigned j = 0; j < i; j++) {
                tl_rgain[rix][from + o + j] = lo[j].mixed ? lo[j].gain : TL_NONE;
                tl_rsum[rix][from + o + j] = lo[j].right;
            }
            if (moved) {
                tl_rwrite[rix][from + o + i - 1] = to;
            }
        }
        if (moved) {
            if (!standing && i < k) {
                sv_unmark(v, &was);
                sv_render(v, r, spare, o, i);
            }
            v->pos = to;
        }
        if (ended) {
            /* the voice ended: the rest plays out unlocked */
            tlock_idle(ch);
            if (o + k < n) {
                sv_render(v, r, pre, o + k, n - o - k);
            }
            return;
        }
        o += i;
    }
}

/* A Stereo/Right channel whose master's lock moved and mixed it. */
static void tl_right(int ch, struct svoice *v, const struct svr *r, float *pre, unsigned from, unsigned n)
{
    unsigned o = 0;

    while (o < n) {
        unsigned k = 1;
        while (o + k < n && tl_rwrite[ch][from + o + k - 1] == INT64_MIN) {
            k++;
        }
        sv_render(v, r, pre, o, k);
        if (tl_rwrite[ch][from + o + k - 1] != INT64_MIN && v->on && !v->tail) {
            v->pos = tl_rwrite[ch][from + o + k - 1];
        }
        o += k;
    }
    for (unsigned f = 0; f < n; f++) {
        if (tl_rgain[ch][from + f] != TL_NONE) {
            struct lock_out lo = { tl_rgain[ch][from + f], tl_rsum[ch][from + f], 1 };
            pre[f] = (float)timelock_right(tl_q31(pre[f]), &lo) * (1.0f / 2147483648.0f);
        }
    }
}

/* inst >= 0: zone inst's own voice (MIX XFADE / ALL) instead of the channel's
 * shared one, playing that zone. */
static int sampler_render(int out_ch, int pc, const struct channel_cfg *c, int trig, unsigned off,
                          float *buf, unsigned frames, int force, int inst)
{
    /* Stereo/Right: the master's channel parameters, its own zones (stock). */
    const struct sampler_cfg *s = &c->s;
    const struct zone_cfg *zones = zone_list(out_ch);
    struct zinst *zin = inst >= 0 ? &zi[out_ch][inst] : 0;
    struct svoice *v = zin ? &zin->sv : &sv[out_ch];
    int n = zone_count(out_ch), ix = IX(out_ch, inst), rix = IX(out_ch + 1 < CHANNELS ? out_ch + 1 : out_ch, inst);
    int src = zin ? zin->src : engine_status.trigger_src[out_ch];
    unsigned delay = zin ? zin->delay : note_delay[out_ch];
    const struct grain_tuning *gt = out_ch == pc ? fx_grain(pc) : 0;
    int gright = out_ch == pc + 1 && fx_grain(pc);

    force = zin ? inst : force;
    if (!gt) {
        grain_live[ix] = 0;
    } else if (!grain_live[ix]) {
        grain_start(&grain_st[ix], gt, (u32)out_ch);
        grain_live[ix] = 1;
    }

    /* Reverse CV (ours): XOR with Reverse, Schmitt at 1.7/1.5 V, per block. */
    if (s->rev_cv) {
        float rv = engine_cv(s->rev_cv, pc);
        revcv[out_ch] = rv >= PCV_ON ? 1 : rv <= PCV_OFF ? 0 : revcv[out_ch];
    } else {
        revcv[out_ch] = 0;
    }

    if (!n) {
        v->on = 0;
        trig = 0;
    }
    if (!trig && !v->on) {
        if (gt) {
            grain_rest(ix);
        }
        tlock_idle(ix);
        return 0;
    }
    if (v->on && !sv_current(v)) {
        v->on = 0;
    }
    DIAG_IRQ(DT_IRQ_SV_ZONE, out_ch);
    if (v->on) {
        CHK_VOICE(v);
    }
    /* Realtime zone switches are always smoothed (stock); reversing while
     * playing keeps the position, so there is no step to smooth. */
    if (v->on && !zin && s->zones_rt == ZSEL_CONT) {
        int z = zone_for(s, zones, pc, n, out_ch, v->zone);
        if (z != v->zone && !zsrc(out_ch, z)->machine) {
            float old = sv_value(v->x, v->pos > v->pmax ? v->pmax : v->pos, v->k);
            if (!sv_zone(v, s, out_ch, z, 0)) {
                v->on = 0;
            } else {
                v->pos = v->pos < 0 ? 0 : v->pos > v->pmax ? v->pmax : v->pos;
                sv_splice(v, old, v->pos);
            }
        }
    }
    /* Loop mode is live (stock): OFF leaves the loop at its end, NORMAL
     * joins it if the voice hasn't passed it; GATED follows the gate
     * (sv_env). */
    if (v->on && !v->tail) {
        if (s->loop_mode == LOOP_OFF) {
            v->looping = 0;
        } else if (s->loop_mode == LOOP_NORMAL && !v->looping && v->lend > v->lstart &&
                   (v->rev ? v->pos > v->lstart : v->pos < v->lend)) {
            v->looping = 1;
        }
    }
    /* Reverse CV (ours): flips where the voice is; a flip that lands
     * outside the loop wraps with a splice (always smoothed). */
    if (v->on && !v->tail && v->rev != (s->reverse ^ revcv[out_ch])) {
        v->rev = s->reverse ^ revcv[out_ch];
        v->pos = v->pos < 0 ? 0 : v->pos > v->pmax ? v->pmax : v->pos;
        if (v->looping && (v->rev ? v->pos < sv_limit(v) : v->pos >= sv_limit(v))) {
            uint8_t keep = v->splice;
            v->splice = 1;
            sv_boundary(v, 0);
            v->splice = keep;
        }
    }
    struct sctl *k = &sctl[ix];
    if (trig || !k->ok || ctl_block(out_ch)) {
        (void)modulated(c, pc, D_PITCH, c->pitch, SPITCH_MIN, 14400);
        k->level = modulated(c, pc, D_LEVEL, c->level, SLEVEL_MIN, LEVEL_MAX) + (int)(12.04f * smod(s, SM_EXPAM, pc));
        /* External envelope: 0 V silent, +5 V unity (scale assumed, unmeasured). */
        k->am = (s->linam_ext_env ? 0.0f : 1.0f) + 0.2f * smod(s, SM_LINAM, pc);
        k->bits = modulated(c, pc, D_BITS, c->bits, BITS_MIN, BITS_MAX);
        /* AttackMod/ReleaseMod: the time doubles per volt at 1.00 (stock, measured). */
        k->at_k = s->mod[SM_ATTACK].src ? fast_exp2(smod(s, SM_ATTACK, pc)) : 1.0f;
        k->rl_k = s->mod[SM_RELEASE].src ? fast_exp2(smod(s, SM_RELEASE, pc)) : 1.0f;
        for (int i = 0; i < 4; i++) {
            float m = smod(s, SM_SSTART + i, pc);
            v->pmod[i] = m >= -10.0f && m <= 10.0f ? m : 0.0f;
        }
        k->ok = 1;
    }
    int level = k->level, bits = k->bits;
    float am = k->am, at_k = k->at_k, rl_k = k->rl_k;
    unsigned at = trig ? off : frames;
    unsigned done = 0;
    float pre[AUDIO_BLOCK + 4] __attribute__((aligned(16)));
    int32_t steps[AUDIO_BLOCK] __attribute__((aligned(16)));
    uint32_t held = fired_held(src, delay);
    struct sroutes rr;

    sroutes_get(&rr, c, pc);
    int live_pts = s->mod[SM_SEND].src || s->mod[SM_LSTART].src || s->mod[SM_LLEN].src;
    if (live_pts && v->on && !trig && !sv_zone(v, s, out_ch, v->zone, 0)) {
        v->on = 0;
    }
    float pmo[AUDIO_BLOCK] __attribute__((aligned(16)));
    int32_t pmq[AUDIO_BLOCK] __attribute__((aligned(16)));
    int pm = pm_offsets(c, out_ch, pc, pmo, pmq, frames);
    /* AliasingMod: 20 points per volt at 1.00, per frame (stock, measured). */
    int16_t ax[AUDIO_BLOCK];
    const float *avf = route_frames(s->mod[SM_ALIAS].src, pc);
    int alias_x = interp_alias_x(s->aliasing), alias_rt = avf && s->mod[SM_ALIAS].amt;
    float ak = 13107.2f * (float)s->mod[SM_ALIAS].amt * 0.01f;
    for (unsigned f = 0; f < frames; f++) {
        ax[f] = (int16_t)alias_x;
    }
    for (unsigned f = 0; alias_rt && f < frames; f++) {
        float x = (float)alias_x + ak * avf[f];
        ax[f] = (int16_t)(x >= 32767.0f ? 32767 : x <= -32768.0f ? -32768 : (int)(x + (x < 0 ? -0.5f : 0.5f)));
    }
    int pitch_rt = rr.pitch || rr.expfm || rr.linfm, level_rt = rr.level || rr.expam || rr.linam;
    for (int part = 0; part < 2; part++) {
        unsigned from = part ? at : 0, to = part ? frames : at;
        if (part && trig) {
            sv_trigger(v, s, zones, out_ch, pc, n, force);
        }
        if (from >= to) {
            continue;
        }
        if (!v->on) {
            for (unsigned f = from; f < to; f++) {
                buf[f] = 0.0f;
            }
            continue;
        }
        const struct sample *sm = &samples[v->smp];
        const struct zone_cfg *zc = zsrc(out_ch, v->zone);
        if (v->rate != sm->rate) {
            v->rate = sm->rate;
            v->rate_lp = pitch_rate(sm->rate);
        }
        int32_t lp = pitch_cents(c->pitch + zc->pitch) + v->rate_lp;
        v->splice = s->splice;
        const int32_t *po = pm == 1 && !gt && !gright ? pmq + from : 0;
        const float *fbi = pm == 2 && !gt && !gright ? pmo + from : 0;
        /* The envelope first (ev), then gain x envelope into buf, so a
         * channel modulating itself can use each frame's output (before
         * the level) for the next. */
        float ev[AUDIO_BLOCK + 4] __attribute__((aligned(16)));
        for (unsigned f = 0; f < AUDIO_BLOCK + 4; f++) {
            ev[f] = 1.0f;
        }
        DIAG_IRQ(DT_IRQ_SV_ENV, out_ch);
        unsigned hold = held_run(held, from, to - from);
        int ended = sv_env(v, s, src, part && trig && !hold ? to - from : hold, ev, 0,
                           to - from, at_k, rl_k);
        if (level_rt) {
            sroutes_gain(&rr, c, zc->level, buf, ev, from, to);
        } else {
            int db = level + zc->level;
            if (!k->g_ok || k->g_db != db || k->g_am != am) {
                k->g = db <= SLEVEL_MIN ? 0.0f : fast_exp2((float)db * (0.1f / 6.0205999f)) * SAMPLE_SCALE *
                                                 (am > 0.0f ? am : 0.0f);
                k->g_db = db;
                k->g_am = am;
                k->g_ok = 1;
            }
            scale_frames(buf + from, ev, k->g, to - from);
        }
        int64_t trace[AUDIO_BLOCK];
        const int32_t *gsteps = steps + from;
        int32_t gstep = 0;
        if (gt) {
            for (unsigned f = 0; f < to - from; f++) {
                trace[f] = INT64_MIN;
            }
            v->trace = trace;
        }
        v->unread = gt || gright;
        struct svr sr = { 1, 0, 0, steps + from, po, fbi, ev, ax + from };
        if (pitch_rt) {
            sroutes_steps(&rr, lp, steps, frames);
            DIAG_IRQ(DT_IRQ_SV_STEPS, out_ch);
        } else {
            int32_t step = pitch_step(lp);
            if (pm || alias_rt || step <= 0) {
                for (unsigned f = from; f < to; f++) {
                    steps[f] = step;
                }
                DIAG_IRQ(DT_IRQ_SV_STEPS, out_ch);
            } else {
                DIAG_IRQ(DT_IRQ_SV_PLAY, out_ch);
                sr.per_frame = 0;
                sr.step = step;
                sr.kern = interp_kernel(ax[from], (uint32_t)step);
                gsteps = 0;
                gstep = step;
            }
        }
        if (gt || gright) {
            sv_render(v, &sr, pre, 0, to - from);
        } else if (out_ch == pc + 1 && tl_right_ok[ix]) {
            tl_right(ix, v, &sr, pre, from, to - from);
        } else if (out_ch == pc) {
            tl_render(ix, rix, v, &sr, pre, from, to - from);
        } else {
            sv_render(v, &sr, pre, 0, to - from);
        }
        v->trace = 0;
        if (gt) {
            unsigned was = prof_to(PS_GRN);
            grain_part(out_ch, ix, rix, gt, v, trace, gsteps, gstep, pre, from, to - from);
            prof_to(was);
        } else if (gright) {
            for (unsigned f = from; f < to; f++) {
                pre[f - from] = grain_right_ok[ix] ? grain_right[ix][f] : 0.0f;
            }
        }
        sample_bits(pre, to - from, bits);
        if ((pm_srcs >> out_ch) & 1) {
            mul_frames(chmod[chout_cur][out_ch] + from, pre, ev, to - from);
        }
        mul_frames(buf + from, buf + from, pre, to - from);
        if (ended) {
            v->on = 0;
        }
        if (!zin) {
            engine_status.zone[out_ch] = v->zone;
        }
        done = 1;
    }
    return done || v->on;
}

/* The channel envelope after a machine, as a gain per frame into ev, the
 * voice retriggered at frame off if trig (was_on: it was sounding).
 * Returns 0 if the gain is 1 over the whole block (ev untouched). */
static int machine_env(struct svoice *v, int src, unsigned delay, const struct sampler_cfg *s, int trig,
                       unsigned off, int was_on, int hand, float at_k, float rl_k, float *ev, unsigned frames,
                       int *ended)
{
    uint32_t held = fired_held(src, delay);
    int releases = s->play_mode == PLAY_GATED || (src >= TRIG_SRC_LATCH && src < TRIG_SRC_AUTO);
    unsigned at = trig ? off : frames;

    *ended = 0;
    if (trig && at == 0 && !hand) {
        v->stage = ENV_ATTACK;
    }
    if (v->stage == ENV_ATTACK && !(uint32_t)((float)s->attack * at_k) &&
        !(releases && held_run(held, 0, frames) < frames)) {
        v->env = 1.0f;
        return 0;
    }
    for (int part = 0; part < 2; part++) {
        unsigned from = part ? at : 0, to = part ? frames : at;
        if (part && trig) {
            if (!(s->attack_from_current || hand) || !was_on) {
                v->env = 0.0f;
            }
            if (!hand) {
                v->stage = ENV_ATTACK;
            }
            *ended = 0;
        }
        if (from >= to) {
            continue;
        }
        unsigned f = from;
        for (; f < to && (f & 3); f++) {
            ev[f] = 1.0f;
        }
        for (; f + 4 <= to; f += 4) {
            vst1q_f32(ev + f, vdupq_n_f32(1.0f));
        }
        for (; f < to; f++) {
            ev[f] = 1.0f;
        }
        unsigned hold = held_run(held, from, to - from);
        *ended |= sv_env(v, s, src, part && trig && !hold ? to - from : hold, ev + from, 0, to - from, at_k, rl_k);
    }
    return 1;
}

/* Machine output through the sample interpolation kernels (Aliasing),
 * MDELAY frames behind the Hermite path's read; win holds MHIST frames of
 * history, then the block's. pos: per-frame Q16 positions, else frac + f * step. */
static void machine_alias(int slot, const float *win, const uint32_t *pos, uint32_t frac, uint32_t step,
                          int alias_x, const int16_t *ax, float *out, unsigned frames)
{
    int64_t q[AUDIO_BLOCK];
    uint16_t kk[AUDIO_BLOCK];
    int k0 = interp_kernel(alias_x, step << 9);

    k0 = k0 < INTERP_SHORT ? k0 : INTERP_SHORT;
    for (unsigned f = 0; f < frames; f++) {
        uint32_t p = pos ? pos[f] : frac + f * step;
        int k = ax ? interp_kernel(ax[f], step << 9) : k0;
        q[f] = ((int64_t)((p >> 16) + MHIST - 3 - MDELAY) << 32) | (int64_t)((p & 0xffffu) << 16);
        kk[f] = (uint16_t)(k < INTERP_SHORT ? k : INTERP_SHORT);
    }
    interp_run_f(slot, win, q, kk, out, frames);
}

/* buf times gain, ramped linearly from g0 (exclusive) to g1, through voice_clip (voices.h). */
static void machine_trim(float *buf, unsigned frames, float g0, float g1)
{
    const float32x4_t top = vdupq_n_f32(1.5f), k = vdupq_n_f32(4.0f / 27.0f), one = vdupq_n_f32(1.0f);
    const uint32x4_t sign = vdupq_n_u32(0x80000000u);
    const float32x4_t lane = {1.0f, 2.0f, 3.0f, 4.0f};
    const float32x4_t d = vdupq_n_f32((g1 - g0) / (float)frames);
    float32x4_t g = vmlaq_f32(vdupq_n_f32(g0), lane, d), step = vmulq_f32(d, vdupq_n_f32(4.0f));

    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t x = vmulq_f32(vld1q_f32(buf + f), g);
        float32x4_t a = vminq_f32(vabsq_f32(x), top);
        float32x4_t y = vmulq_f32(a, vmlsq_f32(one, vmulq_f32(a, a), k));
        vst1q_f32(buf + f, vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(y),
                                                           vandq_u32(vreinterpretq_u32_f32(x), sign))));
        g = vaddq_f32(g, step);
    }
}

static const struct channel_cfg *cfg_of(int ch)
{
    return (eff_on >> ch) & 1 ? &eff[ch] : &preset.ch[param_ch(ch)];
}

/* Only the fields before the zones are read through cfg_of (zones are the
 * playing channel's own; EQ, filter, grain, Time Lock go by the master). */
#define EFF_WORDS (offsetof(struct channel_cfg, s.zone) / 4)
_Static_assert(offsetof(struct channel_cfg, s.zone) % 4 == 0, "word copy");

static void copy_words(void *d, const void *s, unsigned n)
{
    uint32_t *p = d;
    const uint32_t *q = s;

    while (n--) {
        *p++ = *q++;
    }
}

/* Stereo/Right channels with offsets: the master's parameters with them. */
static void pair_effective(void)
{
    eff_on = 0;
    for (int ch = 1; ch < CHANNELS; ch++) {
        const struct channel_cfg *rc = &preset.ch[ch];
        int pc;

        if (rc->mode != MODE_STEREO || !preset_has_offsets(rc) || (pc = param_ch(ch)) == ch) {
            continue;
        }
        struct channel_cfg *e = &eff[ch];
        const int16_t *o = rc->ofs;
        int m = chan_kind(ch);

        copy_words(e, &preset.ch[pc], EFF_WORDS);
        e->pitch = (int16_t)preset_offset_apply(PO_PITCH, m, e->pitch, o[PO_PITCH]);
        e->level = (int16_t)preset_offset_apply(PO_LEVEL, m, e->level, o[PO_LEVEL]);
        e->mix = (int16_t)preset_offset_apply(PO_MIX, m, e->mix, o[PO_MIX]);
        e->bits = (int16_t)preset_offset_apply(PO_BITS, m, e->bits, o[PO_BITS]);
        if (o[PO_ATTACK]) {
            e->s.attack = env_time(preset_offset_apply(PO_ATTACK, m, env_index(e->s.attack), o[PO_ATTACK]));
        }
        if (o[PO_RELEASE]) {
            e->s.release = env_time(preset_offset_apply(PO_RELEASE, m, env_index(e->s.release), o[PO_RELEASE]));
        }
        e->s.aliasing = (uint8_t)preset_offset_apply(PO_ALIAS, m, e->s.aliasing, o[PO_ALIAS]);
        e->s.pm_index = (int16_t)preset_offset_apply(PO_PMINDEX, m, e->s.pm_index, o[PO_PMINDEX]);
        e->s.start_delay = (uint16_t)preset_offset_apply(PO_DELAY, m, e->s.start_delay, o[PO_DELAY]);
        eff_on |= (uint8_t)(1u << ch);
    }
}

#define CHUNK           32u     /* TRX and PI internal block */
#ifndef MACHINE_AHEAD
#define MACHINE_AHEAD   (AUDIO_BLOCK < 32)
#endif

/* n frames of a machine: first those rendered ahead, then the voice. */
static void machine_pull(struct rt *r, const mdkit_voice *v, float *dst, unsigned n)
{
    unsigned k = r->fifo_n < n ? r->fifo_n : n;

    if (k) {
        memcpy(dst, r->fifo, k * sizeof(float));
        r->fifo_n = (uint8_t)(r->fifo_n - k);
        memmove(r->fifo, r->fifo + k, r->fifo_n * sizeof(float));
    }
    if (n > k) {
        v->render(r->state, dst + k, n - k);
        r->phase = (uint8_t)((r->phase + n - k) % CHUNK);
    }
}

/* Internal blocks a render of n frames from phase p starts. */
static unsigned chunk_starts(unsigned p, unsigned n)
{
    unsigned first = (CHUNK - p) % CHUNK;

    return n > first ? (n - first - 1) / CHUNK + 1 : 0;
}

static void render_ahead(int ch, int z)
{
    struct rt *r = &zi[ch][z].r;
    unsigned m = (CHUNK - r->phase) % CHUNK + 1u;

    mdkit_noise_salt = r->salt;
    voices[r->machine]->ops->render(r->state, r->fifo + r->fifo_n, m);
    r->fifo_n = (uint8_t)(r->fifo_n + m);
    r->phase = (uint8_t)((r->phase + m) % CHUNK);
    chunk_cost += r->cost;
#ifdef TRIG_TRACE
    chunk_n++;
#endif
#ifdef CHUNK_TRACE
    chunk_trace[block_now % 4096] |= (uint16_t)(256u << ch);
#endif
}

/* Chunked voices due to start an internal block next block: some start
 * it now (rendering ahead), costliest first, while that lowers the heavier
 * of the two blocks or keeps this one under the mean (by worst_us). A
 * trigger landing before that block's start then waits for the next. */
static void machines_ahead(void)
{
    uint8_t due[CHANNELS * ZONES];
    unsigned nd = 0, next = 0, rate = 0;

    if (!MACHINE_AHEAD) {
        return;
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        for (unsigned zm = zc[ch].chunked; zm; zm &= zm - 1) {
            int z = __builtin_ctz(zm);
            const struct rt *r = &zi[ch][z].r;

            rate += r->cost * r->need;
            if (r->fifo_n + (CHUNK - r->phase) % CHUNK < r->need + 2u) {    /* next block's need may be one more */
                unsigned j = nd++;
                for (; j && zi[due[j - 1] / ZONES][due[j - 1] % ZONES].r.cost < r->cost; j--) {
                    due[j] = due[j - 1];
                }
                due[j] = (uint8_t)(ch * ZONES + z);
                next += r->cost;
            }
        }
    }
    unsigned mean = rate / CHUNK;
    for (unsigned i = 0; i < nd; i++) {
        unsigned c = zi[due[i] / ZONES][due[i] % ZONES].r.cost;
        if (chunk_cost + c < next || chunk_cost + c <= mean) {
            render_ahead(due[i] / ZONES, due[i] % ZONES);
            next -= c;
        }
    }
}

/* The envelope finished: a new machine, or a hush (a preset load), starts from rest. */
static void env_rest(struct svoice *v)
{
    v->env = 0.0f;
    v->stage = ENV_RELEASE;
}

/* A machine's envelope level as VF_ENV_IN voices take it (Q31). */
static int32_t env_q31(float e)
{
    return e >= 1.0f ? INT32_MAX : (int32_t)(e * 2147483648.0f);
}

/* The level a trigger leaves an instance's envelope at (machine_env's restart). */
static float env_after_trigger(const struct svoice *v, const struct sampler_cfg *s, float at_k, int was_on, int hand)
{
    if (hand) {
        return !was_on ? 0.0f : v->stage == ENV_ATTACK && !(uint32_t)((float)s->attack * at_k) ? 1.0f : v->env;
    }
    if (!(uint32_t)((float)s->attack * at_k)) {
        return 1.0f;
    }
    return s->attack_from_current && was_on ? v->env : 0.0f;
}

/* Which of the machine zones in cand are sounding on out_ch (bit per zone). */
static uint8_t machines_on(int out_ch, uint8_t cand)
{
    uint8_t m = 0;

    for (; cand; cand &= (uint8_t)(cand - 1)) {
        int z = __builtin_ctz(cand);
        const struct rt *r = &zi[out_ch][z].r;
        m |= (uint8_t)((r->machine && !r->asleep) << z);
    }
    return m;
}

static void cut_inst(int out_ch, int z)
{
    struct rt *r = &zi[out_ch][z].r;

    sleep_voice(r);
    r->fade = 0;
    zc[out_ch].mach &= (uint8_t)~(1u << z);
    zc[out_ch].chunked &= (uint8_t)~(1u << z);
}

static void cut_sample(int out_ch, int inst)
{
    int ix = IX(out_ch, inst);

    (inst >= 0 ? &zi[out_ch][inst].sv : &sv[out_ch])->on = 0;
    if (grain_live[ix]) {
        grain_rest(ix);
        grain_live[ix] = 0;
    }
    tlock_idle(ix);
}

/* One machine zone's instance: n frames into buf, 48 kHz, post-level;
 * returns 0 if it is asleep. trig starts the voice `off` frames into the
 * block; inherit: it takes over a sounding envelope (AttackFromCurrent keeps
 * it), hand: the envelope and its stage continue (CONTINUOUS). */
static int inst_render(int out_ch, int z, int trig, unsigned off, int inherit, int hand, float *buf, unsigned frames)
{
    int ch = param_ch(out_ch);
    const struct channel_cfg *c = cfg_of(out_ch);
    struct zinst *in = &zi[out_ch][z];
    struct rt *r = &in->r;
    const struct zone_cfg *zm = zsrc(out_ch, z);
    const struct voice_desc *vd = voices[r->machine];
    const mdkit_voice *v;
    float win[MHIST + SRC_MAX + 4] __attribute__((aligned(16)));
    float *src = win + MHIST;

    if (!vd) {
        return 0;
    }
    DIAG_IRQ(DT_IRQ_MACHINE, out_ch);
    prof_to(PS_MAC);
    v = vd->ops;
    mdkit_noise_salt = r->salt;
    int pitch_in = vd->flags & VF_PITCH_IN;
    if (trig || !r->ctl_ok || ctl_block(out_ch)) {
        int right = preset.ch[out_ch].mode == MODE_STEREO;
        for (unsigned i = 0; i < vd->nparams && i < CONTROLS; i++) {
            int cv = zm->ctrl[i];
            if (right) {
                cv = preset_offset_apply(PO_CTRL + (int)i, 1, cv, preset.ch[out_ch].ofs[PO_CTRL + i]);
            }
            cv_pitch = vd->params[i].tag == TAG_PITCH;
            int val = mod_calc(&zm->mod[i], ch, D_CTRL + (int)i, cv, 0, 127);
            cv_pitch = 0;
            if (val != r->applied[i]) {
                engine_zvalue[out_ch][z][i] = (int16_t)val;
                v->set_control(r->state, i, (unsigned)val);
                r->applied[i] = (uint8_t)val;
            }
        }
        r->ctl_cents = modulated(c, ch, D_PITCH, c->pitch + zm->pitch, -4800, pitch_in ? MPITCH_MAX : 2400);
        if (pitch_in) {
            voice_set_pitch(vd, r->state, (int32_t)((int64_t)r->ctl_cents * 65536 / 1200));
        }
        r->ctl_level = modulated(c, ch, D_LEVEL, c->level + zm->level, LEVEL_MIN, LEVEL_MAX);
        r->ctl_bits = modulated(c, ch, D_BITS, c->bits, BITS_MIN, BITS_MAX);
        r->ctl_at_k = c->s.mod[SM_ATTACK].src ? fast_exp2(smod(&c->s, SM_ATTACK, ch)) : 1.0f;
        r->ctl_rl_k = c->s.mod[SM_RELEASE].src ? fast_exp2(smod(&c->s, SM_RELEASE, ch)) : 1.0f;
        r->ctl_ok = 1;
        sctl[out_ch].ok = 0;
        if (r->relatch && v->latch) {
            v->latch(r->state);
        }
        r->relatch = 0;
    }
    if (r->asleep && v->idle) {
        r->idle_acc += frames * (unsigned)VOICE_RATE;
        unsigned blocks = r->idle_acc / (AUDIO_RATE * CHUNK);
        if (blocks) {
            r->idle_acc -= blocks * AUDIO_RATE * CHUNK;
            v->idle(r->state, blocks);
        }
    }
    if (vd->flags & VF_SOURCE_IN) {
        int32_t cents[CHANNELS];

        for (int i = 0; i < CHANNELS; i++) {
            cents[i] = source_cents(i);
        }
        voice_set_source(vd, r->state, voice_source(vd, (unsigned)r->applied[voice_source_ctl(vd)], out_ch, cents));
    }
    if (vd->flags & VF_WAVES) {
        uint32_t gen = wavelist_gen(ch);
        const struct wave_set *ws = wavelist_set(ch);

        if (ws != r->waves || gen != r->waves_gen) {
            voice_set_waves(vd, r->state, ws);
            r->waves = ws;
            r->waves_gen = gen;
        }
        voice_set_tempo(vd, r->state, delay_bpm10());
    }
    int was_on = !r->asleep || inherit;
    if (vd->flags & VF_ENV_IN) {
        if (!was_on && !trig && r->state) {
            float ev[AUDIO_BLOCK] __attribute__((aligned(16)));
            int ended;
            machine_env(&in->sv, in->src, in->delay, &c->s, 0, 0, 0, 0, r->ctl_at_k, r->ctl_rl_k, ev, frames, &ended);
        }
        int32_t e = env_q31(in->sv.env);
        int32_t env_after = trig ? env_q31(env_after_trigger(&in->sv, &c->s, r->ctl_at_k, was_on, hand)) : e;
        voice_set_env(vd, r->state, e, env_after);
    }
    int cents = r->ctl_cents;
    if (trig) {
        if (!off) {
            v->trigger(r->state);
        }
        wake(r);
        r->fade = 0;
    }
    int level = r->ctl_level, bits = r->ctl_bits;
    if (r->asleep) {
        return 0;
    }

    int skey = pitch_in ? INT32_MIN : cents;
    if (!(r->memo & 1) || r->step_key != skey) {
        float stepf = (VOICE_RATE / AUDIO_RATE) * (pitch_in ? 1.0f : fast_exp2((float)cents * (1.0f / 1200.0f)));
        uint32_t st = (uint32_t)(stepf * 65536.0f);
        r->step_val = st > MAX_STEP ? MAX_STEP : st < 1 ? 1 : st;
        r->step_key = skey;
        r->memo |= 1;
    }
    uint32_t step = r->step_val;
    /* Pitch CV changes ramp the step over the block (no zipper). */
    uint32_t s0 = trig || !r->step ? step : r->step, pos[AUDIO_BLOCK];
    uint32_t end;
    if (s0 != step) {
        int32_t d = (int32_t)(step - s0);
        uint32_t p = r->frac;
        for (unsigned f = 0; f < frames; f++) {
            pos[f] = p;
            p += s0 + (uint32_t)(d * (int32_t)(f + 1) / (int32_t)frames);
        }
        end = p;
    } else {
        end = r->frac + step * frames;
    }
    r->step = step;
    unsigned need = end >> 16;
    float peak;

    int chunked = vd->family == FAM_TRX || vd->family == FAM_PI;
    if (chunked) {
        unsigned avail = r->fifo_n + (CHUNK - r->phase) % CHUNK;
        chunk_cost += need > avail ? chunk_starts(r->phase, need - r->fifo_n) * vd->worst_us : 0u;
#ifdef TRIG_TRACE
        chunk_n += need > avail ? chunk_starts(r->phase, need - r->fifo_n) : 0u;
#endif
#ifdef CHUNK_TRACE
        chunk_trace[block_now % 4096] |= need > avail ? (uint16_t)(1u << out_ch) : 0u;
#endif
        r->cost = vd->worst_us;
    }
#ifdef TRIG_TRACE
    if (trig && chunked) {
        unsigned at = off ? (r->frac + off * step) >> 16 : 0u;
        at = at < need ? at : need;
        trig_trace[0][vd->family]++;
        trig_trace[1][vd->family] += r->fifo_n >= at + (r->phase ? r->phase : CHUNK);
    }
#endif
    if (trig && off) {
        unsigned at = (r->frac + off * step) >> 16;
        at = at < need ? at : need;
        machine_pull(r, v, src, at);
        v->trigger(r->state);
        machine_pull(r, v, src + at, need - at);
    } else {
        machine_pull(r, v, src, need);
    }
    r->chunked = (uint8_t)chunked;
    zc[out_ch].chunked = (uint8_t)(zc[out_ch].chunked | chunked << z);
    r->need = (uint8_t)need;
    peak = need ? peak_abs(src, need) * vd->gain : 0.0f;
    memcpy(win, r->hist, sizeof(r->hist));
    /* AliasingMod: as on sample channels. Aliasing 0 without a route keeps
     * the Hermite resampler. */
    const struct sampler_cfg *s = &c->s;
    const float *avf = route_frames(s->mod[SM_ALIAS].src, ch);
    int alias_rt = avf && s->mod[SM_ALIAS].amt;
    if (s->aliasing || alias_rt) {
        int16_t ax[AUDIO_BLOCK];
        int alias_x = interp_alias_x(s->aliasing);
        float ak = 13107.2f * (float)s->mod[SM_ALIAS].amt * 0.01f;
        for (unsigned f = 0; alias_rt && f < frames; f++) {
            float x = (float)alias_x + ak * avf[f];
            ax[f] = (int16_t)(x >= 32767.0f ? 32767 : x <= -32768.0f ? -32768 : (int)(x + (x < 0 ? -0.5f : 0.5f)));
        }
        machine_alias(in->sv.slot, win, s0 != step ? pos : 0, r->frac, step, alias_x, alias_rt ? ax : 0, buf, frames);
    } else if (s0 != step) {
        resample_pos(win + MHIST - 4, pos, buf, frames);
    } else {
        resample(win + MHIST - 4, r->frac, step, buf, frames);
    }
    memcpy(r->hist, win + need, sizeof(r->hist));
    r->frac = end & 0xffffu;
    if (!(r->memo & 2) || r->level_key != level) {
        r->level_val = db_gain(level);
        r->level_key = level;
        r->memo |= 2;
    }
    float gain = r->level_val, g0 = trig || r->gain < 0.0f ? gain : r->gain;
    float ev[AUDIO_BLOCK] __attribute__((aligned(16)));
    int ended, env = machine_env(&in->sv, in->src, in->delay, s, trig, off, was_on, hand, r->ctl_at_k, r->ctl_rl_k, ev,
                                 frames, &ended);
    if ((pm_srcs >> out_ch) & 1) {
        float *m = chmod[chout_cur][out_ch];
        memcpy(m, buf, frames * sizeof(float));
        machine_trim(m, frames, vd->gain, vd->gain);
        for (unsigned f = 0; f < frames; f++) {
            m[f] = env ? m[f] * ev[f] : m[f];
        }
    }
    /* Level drives the clipper; the envelope after it is a clean VCA. */
    machine_trim(buf, frames, vd->gain * g0, vd->gain * gain);
    r->gain = gain;
    if (bits < BITS_MAX) {
        if (!(r->memo & 4) || r->bits_key != bits) {
            r->bits_q = bits_levels(bits);
            r->bits_iq = 1.0f / r->bits_q;
            r->bits_key = bits;
            r->memo |= 4;
        }
        apply_bits(buf, frames, r->bits_q, r->bits_iq);
    }
    if (env) {
        for (unsigned f = 0; f < frames; f += 4) {
            vst1q_f32(buf + f, vmulq_f32(vld1q_f32(buf + f), vld1q_f32(ev + f)));
        }
    }
    if (r->fade) {
        float g = (float)r->fade * (1.0f / FADE_BLOCKS), dg = 1.0f / (FADE_BLOCKS * (float)frames);
        for (unsigned f = 0; f < frames; f++) {
            buf[f] *= g - dg * (float)f;
        }
        if (!--r->fade) {
            sleep_voice(r);
        }
    }
    if (ended) {
        sleep_voice(r);
        return 1;
    }

    /* A wave machine still waiting for its waves is silent, not finished: it must be awake when they arrive. */
    if (peak < QUIET_LEVEL && !((vd->flags & VF_BUSY) && voice_busy(vd, r->state)) &&
        !((vd->flags & VF_WAVES) && !r->waves)) {
        if (++r->quiet > QUIET_BLOCKS) {
            sleep_voice(r);
        }
    } else {
        r->quiet = 0;
    }
    return 1;
}

/* The zone a trigger on a channel with machine zones plays. The generator
 * is drawn only where sv_trigger draws, never for a lone machine zone. */
static int zone_pick(int out_ch, const struct channel_cfg *c, int pc, int n)
{
    const struct sampler_cfg *s = &c->s;
    int lock = engine_zone_lock[out_ch];

    if (lock && lock <= n) {
        return lock - 1;
    }
    if (n == 1) {
        return 0;
    }
    if (s->zones_rt == ZSEL_RANDOM || s->zones_rt == ZSEL_ADVANCE) {
        return zone_virtual(out_ch, s, n);
    }
    return zone_for(s, zone_list(out_ch), pc, n, out_ch, -1);
}

#ifdef PROFILE_ZLOG
#ifndef PROFILE_EVERY
#define PROFILE_EVERY 375
#endif
void profile_zlog(const char *label, uint32_t v);

static void zlog_line_at(const char *tag, int ch, int z, uint32_t block)
{
    profile_zlog(tag, (uint32_t)ch);
    profile_zlog(" ", (uint32_t)z);
    profile_zlog(" ", block);
    profile_zlog("\n", 0xffffffffu);
}

static void zlog_line(const char *tag, int ch, int z)
{
    zlog_line_at(tag, ch, z, block_now);
}

/* A stolen instance's channel: the sounding mask logs on the next block too. */
static unsigned zx_pend;

static void zlog_trigger(int ch, int z)
{
    zlog_line("ZT ", ch, z);
}

/* The virtual voltage of a RANDOM / ADVANCE trigger, offset by 10000. */
static void zlog_zv(int ch, int zv)
{
    zlog_line("ZV ", ch, zv + 10000);
}

static void zlog_pick(int ch, const struct zpick *p, int xfade)
{
    zlog_trigger(ch, p->a);
    if (xfade && p->b >= 0) {
        profile_zlog("ZB ", (uint32_t)ch);
        profile_zlog(" ", (uint32_t)p->b);
        profile_zlog(" ", (uint32_t)(p->t * 1000.0f + 0.5f));
        profile_zlog("\n", 0xffffffffu);
    }
}

static void zlog_window(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        if ((zx_pend >> ch) & 1) {
            zlog_line("ZM ", ch, zc[ch].mach | zc[ch].smp);
        }
    }
    zx_pend = 0;
    if ((block_now + 1) % (PROFILE_EVERY * BLOCKS_PER_32) != 0) {
        return;
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        unsigned m = zc[ch].mach | zc[ch].smp | (sv[ch].on ? 1u << sv[ch].zone : 0u);

        profile_zlog("ZS ", (uint32_t)ch);
        profile_zlog(" ", m);
        profile_zlog(" ", block_now);
        profile_zlog("\n", 0xffffffffu);
        m = 0;
        for (int z = 0; z < ZONES; z++) {
            m |= (engine_status.zpeak[ch][z] > 0.001f ? 1u : 0u) << z;
        }
        profile_zlog("ZP ", (uint32_t)ch);
        profile_zlog(" ", m);
        profile_zlog(" ", zc[ch].cur);
        profile_zlog("\n", 0xffffffffu);
        zlog_line("ZN ", ch, engine_value[ch][D_PAN] + 1000);
        for (int z = 0; z < ZONES; z++) {
            if ((zc[ch].mach >> z) & 1) {
                profile_zlog("ZC ", (uint32_t)ch);
                profile_zlog(" ", (uint32_t)z);
                profile_zlog(" ", (uint32_t)(zi[ch][z].r.ctl_cents + 10000));
                profile_zlog("\n", 0xffffffffu);
            }
        }
        m = 0;
        for (int z = -1; z < ZONES; z++) {
            const struct grain_state *g = &grain_st[IX(ch, z)];
            unsigned live = 0;

            for (unsigned k = 0; k < GRAINS; k++) {
                live += g->grains[k].phase_step != 0;
            }
            m |= (live ? 1u : 0u) << (z + 1);
        }
        zlog_line("ZG ", ch, m);
        m = 0;
        for (int z = 0; z < ZONES; z++) {
            m |= (unsigned)(((zc[ch].mach | zc[ch].smp) >> z & 1) && zi[ch][z].sv.stage == ENV_RELEASE) << z;
        }
        zlog_line("ZR ", ch, m);
    }
}
#endif

/* Adds the smoothing offset d to out[from..n), decaying as sv_smooth; returns it. */
static inline float smooth_run(float d, float *out, unsigned from, unsigned n)
{
    if (d == 0.0f) {
        return 0.0f;
    }
    for (unsigned f = from; f < n && d != 0.0f; f++) {
        out[f] += d;
        d *= SPLICE_K;
        d = d * d < 1e-12f ? 0.0f : d;
    }
    return d;
}

/* Zone z, picked by a trigger or a CONTINUOUS hand-over (hand), takes over
 * from whatever sounds: the old sources are cut and, with SpliceSmoothing,
 * the step between the old last output and the new first frame decays as
 * a splice does. oldm: machine instances sounding; the shared sample voice
 * counts as old when z is a machine zone. Returns 0 if nothing sounds. */
static int zone_take(int out_ch, int pc, const struct channel_cfg *c, int z, int hand, unsigned off, uint8_t msnd,
                     float *buf, unsigned frames)
{
    struct zchan *q = &zc[out_ch];
    struct svoice *v = &sv[out_ch];
    int m = zsrc(out_ch, z)->machine, done;
    uint8_t oldm = msnd & (uint8_t)(m ? ~(1u << z) : 0xffu);
    int olds = m && v->on;
    unsigned at = hand ? 0 : off;

    if (!oldm && !olds) {
        if (m) {
            zi[out_ch][z].src = engine_status.trigger_src[out_ch];
            zi[out_ch][z].delay = note_delay[out_ch];
            zi[out_ch][z].born = block_now;
            done = inst_render(out_ch, z, 1, at, 0, 0, buf, frames);
        } else {
            DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
            prof_to(PS_SMP);
            done = sampler_render(out_ch, pc, c, 1, at, buf, frames, z, -1);
        }
        q->zsd = done ? smooth_run(q->zsd, buf, 0, frames) : 0.0f;
        return done;
    }
    float ob[AUDIO_BLOCK + 4] __attribute__((aligned(16)));
    float nb[AUDIO_BLOCK + 4] __attribute__((aligned(16)));
    float oenv = olds ? v->env : 0.0f;
    uint8_t ostage = olds ? v->stage : ENV_ATTACK;
    int osrc = engine_status.trigger_src[out_ch], spliced = olds && !v->tail, old_ok = 0;
    unsigned odelay = note_delay[out_ch];

    for (int k = 0; k < ZONES; k++) {
        if ((oldm >> k) & 1) {
            oenv = zi[out_ch][k].sv.env;
            ostage = zi[out_ch][k].sv.stage;
            osrc = zi[out_ch][k].src;
            odelay = zi[out_ch][k].delay;
            spliced = 1;
        }
    }
    if (at) {
        for (int k = 0; k < ZONES; k++) {
            if (!((oldm >> k) & 1)) {
                continue;
            }
            if (inst_render(out_ch, k, 0, 0, 0, 0, old_ok ? nb : ob, frames)) {
                for (unsigned f = 0; old_ok && f < at; f++) {
                    ob[f] += nb[f];
                }
                old_ok = 1;
            }
        }
        if (olds) {
            DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
            prof_to(PS_SMP);
            if (sampler_render(out_ch, pc, c, 0, 0, old_ok ? nb : ob, frames, -1, -1)) {
                for (unsigned f = 0; old_ok && f < at; f++) {
                    ob[f] += nb[f];
                }
                old_ok = 1;
            }
        }
    }
    float *pm = chmod[chout_cur][out_ch];
    float pm_old[AUDIO_BLOCK] __attribute__((aligned(16)));
    int keep_pm = at && old_ok && ((pm_srcs >> out_ch) & 1);

    if (keep_pm) {
        memcpy(pm_old, pm, sizeof(pm_old[0]) * at);
    }
    for (int k = 0; k < ZONES; k++) {
        if ((oldm >> k) & 1) {
            cut_inst(out_ch, k);
        }
    }
    if (olds) {
        cut_sample(out_ch, -1);
    }
    if (m) {
        struct zinst *in = &zi[out_ch][z];

        in->src = (uint8_t)(hand ? osrc : engine_status.trigger_src[out_ch]);
        in->delay = (uint16_t)(hand ? odelay : note_delay[out_ch]);
        in->born = block_now;
        in->sv.env = oenv;
        in->sv.stage = ostage;
        done = inst_render(out_ch, z, 1, at, 1, hand, buf, frames);
    } else {
        q->carry = 1;
        q->carry_hand = (uint8_t)hand;
        q->carry_env = oenv;
        q->carry_stage = ostage;
        sctl[out_ch].ok = 0;
        DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
        prof_to(PS_SMP);
        done = sampler_render(out_ch, pc, c, 1, at, buf, frames, z, -1);
        q->carry = 0;
    }
    if (!done) {
        for (unsigned f = at; f < frames; f++) {
            buf[f] = 0.0f;
        }
    }
    if (keep_pm) {
        memcpy(pm, pm_old, sizeof(pm_old[0]) * at);
    }
    if (old_ok) {
        smooth_run(q->zsd, ob, 0, at);
    }
    float lastold = at ? (old_ok ? ob[at - 1] : 0.0f) : q->last;
    q->zsd = done && spliced && c->s.splice ? lastold - buf[at] : 0.0f;
    for (unsigned f = 0; f < at; f++) {
        buf[f] = old_ok ? ob[f] : 0.0f;
    }
    q->zsd = smooth_run(q->zsd, buf, at, frames);
    return done || old_ok;
}

/* No pick: every sounding instance (and the current zone's machine, which
 * keeps its controls and clock running asleep) into buf, summed. */
static int zone_sum(int out_ch, int pc, const struct channel_cfg *c, uint8_t msnd, float *buf, unsigned frames)
{
    struct zchan *q = &zc[out_ch];
    int cur_m = zsrc(out_ch, q->cur)->machine, done = 0;
    float tmp[AUDIO_BLOCK + 4] __attribute__((aligned(16)));

    unsigned set = msnd;

    if (cur_m && !((msnd >> q->cur) & 1) && inst_ready(out_ch, q->cur, cur_m)) {
        set |= 1u << q->cur;
    }
    for (; set; set &= set - 1) {
        int k = __builtin_ctz(set);

        if (inst_render(out_ch, k, 0, 0, 0, 0, done ? tmp : buf, frames)) {
            for (unsigned f = 0; done && f < frames; f++) {
                buf[f] += tmp[f];
            }
            done = 1;
        }
    }
    if (sv[out_ch].on || !cur_m) {
        DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
        prof_to(PS_SMP);
        if (sampler_render(out_ch, pc, c, 0, 0, done ? tmp : buf, frames, -1, -1)) {
            for (unsigned f = 0; done && f < frames; f++) {
                buf[f] += tmp[f];
            }
            done = 1;
        }
    }
    return done;
}

#define PEAK_DECAY      BLOCK_DECAY(0.97f)  /* meters */

static float decay_peak(float old, float now)
{
    old *= PEAK_DECAY;
    return now > old ? now : old;
}

static int xfade_width(const struct sampler_cfg *s, int pc, const struct zchan *q)
{
    float w = (float)s->width;

    if (s->mod[SM_WIDTH].src) {
        hold_begin(s, q->hold_set ? q->hold_last : 0);
        w += 20.0f * smod(s, SM_WIDTH, pc);
        hold_end();
    }
    return w <= 0.0f ? 0 : w >= 100.0f ? 100 : (int)(w + 0.5f);
}

/* Zone Lock first; RANDOM and ADVANCE draw as on a trigger; else the zone
 * CV (live: HOLD never touches it). cur: the sounding zone under CONTINUOUS,
 * else -1. */
static void zpick_get(int zch, const struct sampler_cfg *s, int pc, int n, int xfade, int cur, struct zpick *p)
{
    struct zctx x;
    int lock = engine_zone_lock[zch], zone = -1, mmv = 0;

    p->b = -1;
    p->t = 0.0f;
    if (lock && lock <= n) {
        p->a = p->cur = lock - 1;
        return;
    }
    zctx_get(&x, zch, s, n);
    if (s->zones_rt == ZSEL_RANDOM || s->zones_rt == ZSEL_ADVANCE) {
        zone = zone_virtual_x(&x, zch, s);
    } else {
        mmv = zone_mmv(s, pc);
        x.mv = zsel_mv100(mmv);
    }
    if (zone >= 0) {
        p->a = p->cur = zone;
        return;
    }
    p->cur = s->zones_rt >= ZSEL_RANDOM ? zsel_zone(x.minv, n, x.mv) : zone_hyst(zch, x.minv, n, mmv, cur);
    if (xfade) {
        int w = xfade_width(s, pc, &zc[zch]);

        zsel_pair(x.minv, n, x.lo, x.hi, x.mv, w, &p->a, &p->b, &p->t);
        if (w <= 0) {
            p->a = p->cur;
        }
    } else {
        p->a = p->cur;
    }
}

static uint8_t zbit(int z)
{
    return z >= 0 ? (uint8_t)(1u << z) : 0u;
}

/* The newest note's instance among the sounding set. */
static int zi_newest(int out_ch, uint8_t set)
{
    int best = -1;

    for (; set; set &= (uint8_t)(set - 1)) {
        int z = __builtin_ctz(set);

        if (best < 0 || (int32_t)(zi[out_ch][z].born - zi[out_ch][best].born) >= 0) {
            best = z;
        }
    }
    return best;
}

/* One instance for frames into buf, post-level; trig starts it at frame
 * `at`. A sample zone's voice is its own; entering ones carry the envelope
 * of the note they join. */
static int minst_render(int out_ch, int pc, const struct channel_cfg *c, int z, int trig, unsigned at, int inherit,
                        int hand, float *buf, unsigned frames)
{
    struct zinst *in = &zi[out_ch][z];
    int done;

    hold_begin(&c->s, in->held ? in->hold : 0);
    if (zsrc(out_ch, z)->machine) {
        done = inst_render(out_ch, z, trig, at, inherit, hand, buf, frames);
    } else {
        struct zchan *q = &zc[out_ch];

        if (inherit && trig) {
            q->carry = 1;
            q->carry_hand = (uint8_t)hand;
            q->carry_env = in->sv.env;
            q->carry_stage = in->sv.stage;
        }
        DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
        prof_to(PS_SMP);
        done = sampler_render(out_ch, pc, c, trig, at, buf, frames, -1, z);
        q->carry = 0;
    }
    hold_end();
    return done;
}

/* A sample instance joining a note part-way: it picks up at `from`'s
 * position (clamped into its own range), with its envelope and stage. */
static int sample_enter(int out_ch, int z, const struct channel_cfg *c, const struct svoice *from)
{
    struct svoice *v = &zi[out_ch][z].sv;

    v->pos = from->pos;
    if (!sv_zone(v, &c->s, out_ch, z, 0)) {
        return 0;
    }
    v->pos = v->pos < v->start ? v->start : v->pos >= v->end ? v->end - FRAME : v->pos;
    v->sd = 0.0f;
    v->on = 1;
    v->tail = 0;
    v->env = from->env;
    v->stage = from->stage;
    v->looping = c->s.loop_mode != LOOP_OFF;
    sctl[IX(out_ch, z)].ok = 0;
    return 1;
}

/* sin(x * pi/2) on 0..1: the equal-power fade starts at a finite slope (sqrt's
 * infinite one makes the entering zone jump in). */
static inline float qsin(float x)
{
    float x2 = x * x;

    return x * (1.5707963f - x2 * (0.6459640f - x2 * 0.0751677f));
}

static void mix_add(float *dst, const float *src, float g0, float g1, unsigned from, unsigned to, unsigned frames)
{
    unsigned f = from;

    if (g0 == 1.0f && g1 == 1.0f) {
        for (; f + 4 <= to; f += 4) {
            vst1q_f32(dst + f, vaddq_f32(vld1q_f32(dst + f), vld1q_f32(src + f)));
        }
        for (; f < to; f++) {
            dst[f] += src[f];
        }
        return;
    }
    float d = (g1 - g0) / (float)frames;
    const float32x4_t vg0 = vdupq_n_f32(g0), vd = vdupq_n_f32(d), four = vdupq_n_f32(4.0f);
    float32x4_t idx = { (float)(f + 1), (float)(f + 2), (float)(f + 3), (float)(f + 4) };

    for (; f + 4 <= to; f += 4) {
        float32x4_t g = vmlaq_f32(vg0, vd, idx);

        vst1q_f32(dst + f, vmlaq_f32(vld1q_f32(dst + f), vld1q_f32(src + f), g));
        idx = vaddq_f32(idx, four);
    }
    for (; f < to; f++) {
        dst[f] += src[f] * (g0 + d * (float)(f + 1));
    }
}

/* A channel with MIX XFADE or ALL: every zone's instance (sample voices and
 * machines alike) sounds on its own envelope; the pick fires the instances,
 * XFADE weighting the pair equal-power. */
static int zmulti_render(int out_ch, int pc, const struct channel_cfg *c, int n, int trig, unsigned off, float *buf,
                         unsigned frames)
{
    struct zchan *q = &zc[out_ch];
    const struct sampler_cfg *s = &c->s;
    const int xfade = s->zmix == ZX_XFADE;
    struct zpick p = { q->pa ? q->pa - 1 : 0, q->pb - 1, q->cur, q->pt };
    uint8_t fire = 0, doomed = 0, snd, idle = 0, upd = 0, spliced = 0, ring = 0;
    int hand = 0, from = -1, picked = 0, done = 0;
    unsigned at = 0;

    for (unsigned m = q->mach; m; m &= m - 1) {
        int k = __builtin_ctz(m);
        const struct rt *r = &zi[out_ch][k].r;

        if (r->asleep) {
            q->mach &= (uint8_t)~(1u << k);
        } else if (k >= n || zsrc(out_ch, k)->machine != r->machine) {
            cut_inst(out_ch, k);
        }
    }
    for (unsigned m = q->smp; m; m &= m - 1) {
        int k = __builtin_ctz(m);

        if (k >= n || zsrc(out_ch, k)->machine || !zi[out_ch][k].sv.on) {
            cut_sample(out_ch, k);
            q->smp &= (uint8_t)~(1u << k);
        }
    }
    if (q->cur >= n) {
        q->cur = 0;
    }
    if (q->pa > n || q->pb > n) {
        q->pa = q->pb = 0;
        q->pt = 0.0f;
    }
    snd = q->mach | q->smp;
    if (trig) {
        uint8_t set, need = 0;

        hold_take(q, pc, s);
        if (q->want && q->want <= n) {
            p.a = q->want - 1;
            p.b = q->want_b - 1;
            p.t = q->want_t;
            p.cur = p.a;
        } else {
            zpick_get(out_ch, s, pc, n, xfade, -1, &p);
        }
        set = xfade ? (uint8_t)(zbit(p.a) | zbit(p.b)) : zbit(p.a);
        for (unsigned m = set; m; m &= m - 1) {
            int k = __builtin_ctz(m), mm = zsrc(out_ch, k)->machine;

            need |= (uint8_t)((mm && !inst_ready(out_ch, k, mm)) << k);
        }
        if (need) {
            q->want = (uint8_t)(p.a + 1);
            q->want_b = (uint8_t)(p.b + 1);
            q->want_t = p.t;
            defer_hit |= (uint8_t)(1u << out_ch);
#ifdef PROFILE_ZLOG
            zlog_line("ZD ", out_ch, p.a);
#endif
        } else {
            q->want = 0;
            picked = 1;
            fire = set;
            at = off;
            doomed = xfade ? (uint8_t)(snd & ~fire) : 0u;
            from = (snd & fire) ? zi_newest(out_ch, snd & fire) : doomed ? zi_newest(out_ch, doomed) : -1;
            if (xfade) {
                q->pa = (uint8_t)(p.a + 1);
                q->pb = (uint8_t)(p.b + 1);
                q->pt = p.t;
            }
        }
    } else if (s->zones_rt == ZSEL_CONT && snd) {
        zpick_get(out_ch, s, pc, n, xfade, zi_newest(out_ch, snd), &p);
        if (xfade) {
            uint8_t want = (uint8_t)(zbit(p.a) | zbit(p.b)), ent = want & ~snd, need = 0;

            for (unsigned m = ent; m; m &= m - 1) {
                int k = __builtin_ctz(m), mm = zsrc(out_ch, k)->machine;

                need |= (uint8_t)((mm && !inst_ready(out_ch, k, mm)) << k);
            }
            if (!need) {
                fire = ent;
                doomed = snd & ~want;
                hand = 1;
                from = (want & snd) ? zi_newest(out_ch, want & snd) : doomed ? zi_newest(out_ch, doomed) : -1;
                q->pa = (uint8_t)(p.a + 1);
                q->pb = (uint8_t)(p.b + 1);
                q->pt = p.t;
                picked = fire || doomed;
            }
        } else {
            int f = zi_newest(out_ch, snd), mm = zsrc(out_ch, p.a)->machine;

            if (p.a != f && !(mm && !inst_ready(out_ch, p.a, mm))) {
                fire = zbit(p.a);
                doomed = zbit(f);
                hand = 1;
                from = f;
                picked = 1;
                ring = (uint8_t)(snd & fire);
#ifdef PROFILE_ZLOG
                if (ring) {
                    zlog_line("ZK ", out_ch, p.a);
                }
#endif
            }
        }
    }
    if (picked) {
        q->cur = (uint8_t)p.cur;
#ifdef PROFILE_ZLOG
        zlog_pick(out_ch, &p, xfade);
#endif
    }

    float tmp[AUDIO_BLOCK + 4] __attribute__((aligned(16)));
    float pms[AUDIO_BLOCK] __attribute__((aligned(16)));
    const int pm_on = (pm_srcs >> out_ch) & 1;
    float *pm = chmod[chout_cur][out_ch], oenv = 0.0f;
    uint8_t ostage = ENV_ATTACK;
    const struct zinst *fi = from >= 0 ? &zi[out_ch][from] : 0;
    const struct svoice *fsv = fi && !zsrc(out_ch, from)->machine && fi->sv.on ? &fi->sv : 0;
    struct svoice from_copy;

    if (fi) {
        oenv = fi->sv.env;
        ostage = fi->sv.stage;
    }
    if (fsv) {
        from_copy = *fsv;
        fsv = &from_copy;
    }
    const float ringd = ring && s->splice ? zi[out_ch][__builtin_ctz(ring)].tail : 0.0f;

    for (unsigned m = fire; m; m &= m - 1) {
        int k = __builtin_ctz(m);
        struct zinst *in = &zi[out_ch][k];

        in->src = (uint8_t)(hand && fi ? fi->src : engine_status.trigger_src[out_ch]);
        in->delay = (uint16_t)(hand && fi ? fi->delay : note_delay[out_ch]);
        in->born = hand && fi ? fi->born : block_now;
        in->held = 1;
        memcpy(in->hold, hand && fi ? fi->hold : q->hold_last, sizeof(in->hold));
        if (!(((snd & ~ring) >> k) & 1)) {
            in->g = -1.0f;
            in->sv.env = oenv;
            in->sv.stage = ostage;
        }
    }
    if (xfade && q->pa) {
        uint8_t keep = (uint8_t)(zbit(q->pa - 1) | zbit(q->pb - 1));

        for (unsigned m = keep & ~(snd | fire); m; m &= m - 1) {
            int k = __builtin_ctz(m), mm = zsrc(out_ch, k)->machine;

            idle |= (uint8_t)((mm && inst_ready(out_ch, k, mm)) << k);
        }
    } else if (!((snd | fire) >> q->cur & 1) && zsrc(out_ch, q->cur)->machine &&
               inst_ready(out_ch, q->cur, zsrc(out_ch, q->cur)->machine)) {
        idle |= zbit(q->cur);
    }
    for (unsigned f = 0; f < frames; f++) {
        buf[f] = 0.0f;
        pms[f] = 0.0f;
    }
    const float ga = q->pb ? qsin(1.0f - q->pt) : 1.0f, gb = q->pb ? qsin(q->pt) : 1.0f;

    for (unsigned m = snd | fire | idle; m; m &= m - 1) {
        int k = __builtin_ctz(m);
        struct zinst *in = &zi[out_ch][k];
        uint8_t b = zbit(k);
        int isf = (fire & b) != 0, isd = (doomed & b) && !isf, was = ((snd & ~ring) & b) != 0;
        int mach = zsrc(out_ch, k)->machine, enter = 0, rendered;
        unsigned lo = 0, hi = frames;

        if (isd && !at && !hand) {
            spliced |= (mach ? 1 : !in->sv.tail) ? 1 : 0;
            continue;
        }
        if (isf && hand && !mach && fsv) {
            enter = sample_enter(out_ch, k, c, fsv);
        }
        if (pm_on) {
            memset(pm, 0, sizeof(chmod[0][0]));
        }
        rendered = minst_render(out_ch, pc, c, k, isf && !enter, hand ? 0 : at, isf && from >= 0, hand && isf, tmp,
                                frames);
        if (!rendered) {
            continue;
        }
        if (isd) {
            hi = hand ? frames : at;
        } else if (isf && !was && !hand) {
            lo = at;
        }
        float g1 = !xfade || !q->pb ? 1.0f : (int)(q->pa - 1) == k ? ga : (int)(q->pb - 1) == k ? gb : 1.0f;
        float g0 = was && in->g >= 0.0f ? in->g : g1;

        if (hand) {
            g1 = isd ? 0.0f : g1;
            g0 = was ? g0 : 0.0f;
        }

        mix_add(buf, tmp, g0, g1, lo, hi, frames);
        if (pm_on) {
            for (unsigned f = lo; f < hi; f++) {
                pms[f] += pm[f];
            }
        }
        in->g = g1;
        in->tail = tmp[frames - 1] * g1;
        in->peak = peak_abs(tmp, frames) * (g0 > g1 ? g0 : g1) * 2.0f;
        engine_status.zpeak[out_ch][k] = decay_peak(engine_status.zpeak[out_ch][k], in->peak);
        zp_live[out_ch] |= b;
        upd |= b;
        done |= !isd || at > 0 || hand;
        if (isd) {
            spliced |= (mach ? 1 : !in->sv.tail) ? 1 : 0;
        }
    }
    if (pm_on) {
        memcpy(pm, pms, sizeof(pms));
    }
    int new_done = 0;

    for (unsigned m = fire; m; m &= m - 1) {
        int k = __builtin_ctz(m);

        new_done |= zsrc(out_ch, k)->machine ? !zi[out_ch][k].r.asleep : zi[out_ch][k].sv.on;
    }
    for (unsigned m = doomed & ~fire; m; m &= m - 1) {
        int k = __builtin_ctz(m);

        if (zsrc(out_ch, k)->machine) {
            cut_inst(out_ch, k);
        } else {
            cut_sample(out_ch, k);
        }
    }
    done = done != 0;
    if (picked && !hand && doomed) {
        float lastold;

        smooth_run(q->zsd, buf, 0, at);
        lastold = at ? buf[at - 1] : q->last;
        q->zsd = done && new_done && spliced && s->splice ? lastold - buf[at] : 0.0f;
        q->zsd = smooth_run(q->zsd, buf, at, frames);
    } else {
        q->zsd += ringd;
        q->zsd = done ? smooth_run(q->zsd, buf, 0, frames) : 0.0f;
    }
    if (done) {
        q->last = buf[frames - 1];
    }
    uint8_t mfire = 0;

    for (unsigned m = fire; m; m &= m - 1) {
        mfire |= (uint8_t)(zsrc(out_ch, __builtin_ctz(m))->machine ? m & -m : 0);
    }
    q->mach = machines_on(out_ch, (uint8_t)((q->mach | mfire) & ~doomed));
    uint8_t was_smp = (uint8_t)(q->smp | fire);

    q->smp = 0;
    for (int k = 0; k < ZONES; k++) {
        if (zsrc(out_ch, k)->machine) {
            continue;
        }
        if (zi[out_ch][k].sv.on) {
            q->smp |= (uint8_t)(1u << k);
        } else if ((was_smp >> k) & 1) {
            cut_sample(out_ch, k);
        }
    }
    q->upd = upd;
    engine_status.zone[out_ch] = q->cur;
    return done;
}

/* A channel with machine zones: the pick, the take-over of the sounding
 * source by the picked zone's, then each sounding instance summed. */
static int zchannel_render(int out_ch, int pc, const struct channel_cfg *c, int n, int trig, unsigned off, float *buf,
                           unsigned frames)
{
    struct zchan *q = &zc[out_ch];
    const struct sampler_cfg *s = &c->s;
    int z = -1, hand = 0, done;

    for (unsigned mm = q->mach; mm; mm &= mm - 1) {
        int k = __builtin_ctz(mm);
        const struct rt *r = &zi[out_ch][k].r;

        if (r->asleep) {
            q->mach &= (uint8_t)~(1u << k);
        } else if (k >= n || zsrc(out_ch, k)->machine != r->machine) {
            cut_inst(out_ch, k);
        }
    }
    if (q->cur >= n) {
        q->cur = 0;
    }
    int cur_m = zsrc(out_ch, q->cur)->machine;
    uint8_t msnd = q->mach;

    if (trig) {
        z = q->want && q->want <= n ? q->want - 1 : zone_pick(out_ch, c, pc, n);
    } else if (s->zones_rt == ZSEL_CONT && (sv[out_ch].on || msnd)) {
        int zn = zone_for(s, zone_list(out_ch), pc, n, out_ch, q->cur);

        if (zn != q->cur && (cur_m || zsrc(out_ch, zn)->machine)) {
            z = zn;
            hand = 1;
        }
    }
    int m = z >= 0 ? zsrc(out_ch, z)->machine : 0;
    if (m && !inst_ready(out_ch, z, m)) {
        if (trig) {
            q->want = (uint8_t)(z + 1);
            defer_hit |= (uint8_t)(1u << out_ch);
#ifdef PROFILE_ZLOG
            zlog_line("ZD ", out_ch, z);
#endif
        }
        z = -1;
    }
    if (z >= 0) {
        q->want = 0;
        q->cur = (uint8_t)z;
        engine_status.zone[out_ch] = (uint8_t)z;
#ifdef PROFILE_ZLOG
        zlog_trigger(out_ch, z);
#endif
        done = zone_take(out_ch, pc, c, z, hand, off, msnd, buf, frames);
    } else {
        done = zone_sum(out_ch, pc, c, msnd, buf, frames);
        q->zsd = done ? smooth_run(q->zsd, buf, 0, frames) : 0.0f;
    }
    if (done) {
        q->last = buf[frames - 1];
    }
    if (cur_m || z >= 0) {
        engine_status.zone[out_ch] = q->cur;
    }
    q->mach = machines_on(out_ch, (uint8_t)(q->mach | (z >= 0 && m ? 1u << z : 0u)));
    if (sv[out_ch].on && !q->mach) {
        q->cur = sv[out_ch].zone;
    }
    return done;
}

/* Renders one channel into buf (48 kHz, post-level); returns 0 if silent. A
 * trigger starts the voice `off` frames into the block; one that waits for
 * its machine to be prepared sets its bit in defer_hit. */
static int channel_render_zones(int out_ch, int trig, unsigned off, float *buf, unsigned frames);

static int channel_render(int out_ch, int trig, unsigned off, float *buf, unsigned frames)
{
    const uint8_t was = engine_status.zone[out_ch];

    fx_zone_frame[out_ch] = FX_ZONE_NONE;
    int r = channel_render_zones(out_ch, trig, off, buf, frames);

    if (engine_status.zone[out_ch] != was) {
        fx_zone_frame[out_ch] = (uint8_t)(trig && off < frames ? off : 0);
    }
    return r;
}

static int channel_render_zones(int out_ch, int trig, unsigned off, float *buf, unsigned frames)
{
    int pc = param_ch(out_ch);
    const struct channel_cfg *c = cfg_of(out_ch);
    struct zchan *q = &zc[out_ch];

    if (q->ready) {
        inst_swap(out_ch);
    }
    int n = zone_count(out_ch);

    if (c->s.zones_rt >= ZSEL_RANDOM && n) {
        engine_status.zone_volts[out_ch] = q->zv_set ? q->zv : (int16_t)zone_first_volts(out_ch, &c->s, n);
    } else if (c->s.zones_cv) {
        float zv = cv_live(c->s.zones_cv, pc) * 100.0f;

        engine_status.zone_volts[out_ch] = (int16_t)(zv + (zv < 0.0f ? -0.5f : 0.5f));
    } else {
        engine_status.zone_volts[out_ch] = 0;
    }
    int multi = c->s.zmix != ZX_ONE && n > 1, r;

    if (out_ch == pc) {
        const int on = (ta_hold_on >> pc) & 1;

        if (c->s.hold == ZH_ALL) {
            if (q->hold_set && !on) {
                fx_hold(pc, q->hold_last);
            }
        } else if (on) {
            fx_hold_release(pc);
        }
    }

    if (multi != q->multi) {
        if (multi) {
            cut_sample(out_ch, -1);
        } else {
            for (int z = 0; z < ZONES; z++) {
                cut_sample(out_ch, z);
            }
            q->smp = 0;
        }
        q->multi = (uint8_t)multi;
    }
    if (multi) {
        r = zmulti_render(out_ch, pc, c, n, trig, off, buf, frames);
        zc[out_ch].zsd = zc[out_ch].zsd;
        return r;
    }
    if (trig && c->s.hold != ZH_NONE) {
        hold_take(q, pc, &c->s);
    }
    hold_begin(&c->s, q->hold_set ? q->hold_last : 0);
    if (n && (mach_mask >> out_ch) & 1) {
        r = zchannel_render(out_ch, pc, c, n, trig, off, buf, frames);
        hold_end();
        return r;
    }
    for (unsigned mm = q->mach; mm; mm &= mm - 1) {
        cut_inst(out_ch, __builtin_ctz(mm));
    }
    q->zsd = 0.0f;
    DIAG_IRQ(DT_IRQ_SAMPLER, out_ch);
    prof_to(PS_SMP);
    r = sampler_render(out_ch, pc, c, trig, off, buf, frames, -1, -1);
    hold_end();
    q->cur = sv[out_ch].zone;
#ifdef PROFILE_ZLOG
    static uint8_t zl_last[CHANNELS];

    if (sv[out_ch].on && (trig || sv[out_ch].zone != zl_last[out_ch])) {
        zl_last[out_ch] = sv[out_ch].zone;
        zlog_trigger(out_ch, sv[out_ch].zone);
    }
#endif
    return r;
}

/* Mix level after MixMod; sample channels stop at stock's +6 dB
 * (measured). Fader mode (stock, measured): the CV is biased down 5 V, so
 * 0 V is -50 dB at 1.00 and +5 V the set level. */
static int mix_level(const struct channel_cfg *c, int ch)
{
    const struct mod *m = &c->mod[D_MIX];
    int hi = (mach_mask >> ch) & 1 ? LEVEL_MAX : SLEVEL_MAX;

    if (c->s.mixmod_fader && m->src != CV_OFF) {
        float dv = (engine_cv(m->src, ch) - 5.0f) * per_volt(D_MIX) * (float)m->amt * 0.01f;
        int v = clampi(c->mix + (int)(dv + (dv < 0 ? -0.5f : 0.5f)), MIX_MIN, hi);
        engine_value[ch][D_MIX] = (int16_t)v;
        return v;
    }
    return modulated(c, ch, D_MIX, c->mix, MIX_MIN, hi);
}

/* Crossfade groups (stock, measured): the members in channel order split
 * -5..+5 V evenly, positive toward the lowest channel; each hands over to
 * the next over the group's width centred on their boundary, fading in as
 * x(2 - x) (0.75 each at the boundary). g[f] per frame; 0 if ch is in no
 * group. A group without a CV sits at 0 V. */
#define XF_SPAN 10.0f

static int xfade_gains(int ch, float *g, unsigned frames)
{
    int grp = preset.ch[ch].s.xfade, n = 0, k = 0;

    if (!grp) {
        return 0;
    }
    for (int c = 0; c < CHANNELS; c++) {
        if (preset.ch[c].s.xfade == grp) {
            k = c == ch ? n : k;
            n++;
        }
    }
    int in = preset.xfade_cv[grp - 1];
    const float *v = in ? cv_hold && cv_hold_all ? hold_frames(CV_ABS + in - 1, 0) : cv_frames(in - 1) : 0;
    float w = (float)preset.xfade_width[grp - 1] * 0.01f, iw = 1.0f / w;
    float hi = 5.0f - XF_SPAN * (float)k / (float)n, lo = 5.0f - XF_SPAN * (float)(k + 1) / (float)n;
    const float32x4_t zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f), two = vdupq_n_f32(2.0f);
    const float32x4_t ah = vdupq_n_f32(k ? hi * iw + 0.5f : 2.0f), bl = vdupq_n_f32(k < n - 1 ? 0.5f - lo * iw : 2.0f);
    const float32x4_t ka = vdupq_n_f32(k ? iw : 0.0f), kb = vdupq_n_f32(k < n - 1 ? iw : 0.0f);
    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t x = v ? vld1q_f32(v + f) : zero;
        float32x4_t a = vminq_f32(vmaxq_f32(vmlsq_f32(ah, x, ka), zero), one);
        float32x4_t b = vminq_f32(vmaxq_f32(vmlaq_f32(bl, x, kb), zero), one);
        a = vmulq_f32(a, vsubq_f32(two, a));
        b = vmulq_f32(b, vsubq_f32(two, b));
        vst1q_f32(g + f, vmulq_f32(a, b));
    }
    return 1;
}

/* Channel ch's phase mod source channel, or -1 (none, or itself). */
static int pm_dep(int ch)
{
    const struct channel_cfg *c = &preset.ch[param_ch(ch)];
    int src = c->s.pm_source;

    if (src >= CHANNELS || src == ch || (!c->s.pm_index && !c->s.mod[SM_PMINDEX].src) || !has_sample_zone(&c->s)) {
        return -1;
    }
    return src;
}

/* Phase mod sources render before their carriers; a cycle takes the last
 * block of the channel that closes it. */
static void render_order(int *order)
{
    uint8_t state[CHANNELS] = { 0 };
    int n = 0;

    pm_srcs = 0;
    for (int ch = 0; ch < CHANNELS; ch++) {
        int d = pm_dep(ch);
        pm_srcs |= (uint8_t)(d >= 0 ? 1u << d : 0u);
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        int stack[CHANNELS], sp = 0;

        if (state[ch]) {
            continue;
        }
        stack[sp++] = ch;
        state[ch] = 1;
        while (sp) {
            int c = stack[sp - 1], d = pm_dep(c);
            if (d < 0 || state[d]) {
                d = grain_dep(c);
            }
            if (d >= 0 && !state[d]) {
                state[d] = 1;
                stack[sp++] = d;
                continue;
            }
            state[c] = 2;
            order[n++] = c;
            sp--;
        }
    }
}

/* Per zone meters: the current zone takes the channel's peak (MIX ONE). */
static void zone_peaks(int ch, float peak)
{
    unsigned live = zp_live[ch];
    int cur = zc[ch].cur;

    if (!live && peak < 0.0f) {
        return;
    }
    if (zc[ch].multi && peak >= 0.0f) {
        for (unsigned m = live & ~zc[ch].upd; m; m &= m - 1) {
            int z = __builtin_ctz(m);
            float p = engine_status.zpeak[ch][z] * PEAK_DECAY;

            if (p < 1e-6f) {
                p = 0.0f;
                live &= ~(1u << z);
            }
            engine_status.zpeak[ch][z] = p;
        }
        zc[ch].upd = 0;
        zp_live[ch] = (uint8_t)live;
        return;
    }
    if (peak >= 0.0f) {
        float p = engine_status.zpeak[ch][cur];

        engine_status.zpeak[ch][cur] = decay_peak(p, peak);
        zi[ch][cur].peak = engine_status.zpeak[ch][cur];
        live |= 1u << cur;
    }
    for (unsigned m = live & ~(peak >= 0.0f ? 1u << cur : 0u); m; m &= m - 1) {
        int z = __builtin_ctz(m);
        float p = engine_status.zpeak[ch][z] * PEAK_DECAY;

        if (p < 1e-6f) {
            p = 0.0f;
            live &= ~(1u << z);
        }
        engine_status.zpeak[ch][z] = p;
    }
    zp_live[ch] = (uint8_t)live;
}

#ifdef TEST_FAULT
/* See main.c: 2 data abort (unaligned LDM), 3 spin, 5 data abort during
 * an OLED flush, 7 a trap, all in the audio IRQ. */
static void test_fault_irq(void)
{
    static const uint32_t words[3] __attribute__((aligned(4))) = { 0 };
    uint32_t a = (uint32_t)words + 1, x, y;

    if (time_us() < 3000000u) {
        return;
    }
    if (TEST_FAULT == 5 && (diag_main_tag >> 16) != DT_OLED_FLUSH) {
        return;
    }
    switch (TEST_FAULT) {
    case 2:
    case 5:
        __asm__ volatile("ldm %2, {%0, %1}" : "=r"(x), "=r"(y) : "r"(a) : "memory");
        break;
    case 3:
        for (;;) {
        }
    case 7:
        DIAG_TRAP(TRAP_TEST);
        break;
    }
}
#endif

/* Timestamped gate edges up to when the block before this one started
 * playing (audio_block_ticks), each at its frame in this block: gate_held,
 * the first rise per gate and its frame. Returns the levels at the end. */
static uint8_t gate_edges(unsigned frames, uint8_t *rising, uint8_t *rise_at)
{
    static uint8_t level;
    static int started;
    const uint32_t tpf = AUDIO_TICKS_PER_FRAME, all = frames < 32 ? (1u << frames) - 1u : ~0u;
    uint32_t end = audio_block_ticks(), start = end - frames * tpf;
    const struct gate_edge *e;

    if (!started || panel_gate_edge_lost()) {
        started = 1;
        level = panel_gates_now();
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        gate_held[ch] = (level >> ch) & 1 ? all : 0u;
    }
    while ((e = panel_gate_edge_peek()) && (int32_t)(e->t - end) < 0) {
        int32_t d = (int32_t)(e->t - start);
        unsigned f = d <= 0 ? 0 : (unsigned)d / tpf;
        uint32_t later = all & ~((1u << f) - 1u);
        uint8_t b = (uint8_t)(1u << e->ch);
        if (e->on) {
            gate_held[e->ch] |= later;
            if (!(*rising & b)) {
                *rising |= b;
                rise_at[e->ch] = (uint8_t)f;
            }
            level |= b;
        } else {
            gate_held[e->ch] &= ~later;
            level &= (uint8_t)~b;
        }
        panel_gate_edge_pop();
    }
    return level;
}

/* START DELAY of a channel in frames, with its CV (100 ms/V at 1.00). */
static unsigned start_delay_frames(int ch)
{
    const struct channel_cfg *c = cfg_of(ch);
    const struct mod *m = &c->s.mod[SM_DELAY];
    int t = c->s.start_delay;

    if (m->src != CV_OFF) {
        float dv = engine_cv(m->src, param_ch(ch)) * 1000.0f * (float)m->amt * 0.01f;
        t = clampi(t + (int)(dv + (dv < 0 ? -0.5f : 0.5f)), 0, SDELAY_MAX);
    }
    return ((unsigned)t * (AUDIO_RATE / 1000u) + 5u) / 10u;
}

/* Triggers through each channel's START DELAY: a delayed one waits in the
 * channel's queue, behind any already waiting (so the order is kept);
 * returns the channels firing in this block (off, src: their frame and
 * source). */
static uint8_t start_delays(uint8_t fire, uint8_t *off, uint8_t *src, unsigned frames)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        struct sd_queue *q = &sdq[ch];
        uint8_t b = (uint8_t)(1u << ch);

        if (fire & b) {
            unsigned d = start_delay_frames(ch);
            if (!d && !q->n) {
                note_delay[ch] = 0;
                continue;
            }
            fire &= (uint8_t)~b;
            if (q->n < SD_QUEUE) {
                unsigned i = (q->head + q->n++) % SD_QUEUE;
                q->at[i] = frame_now + off[ch] + d;
                q->delay[i] = (uint16_t)d;
                q->src[i] = src[ch];
            }
        }
        if (q->n && (int32_t)(q->at[q->head] - (frame_now + frames)) < 0) {
            int32_t at = (int32_t)(q->at[q->head] - frame_now);
            off[ch] = (uint8_t)(at < 0 ? 0 : at);
            src[ch] = q->src[q->head];
            note_delay[ch] = q->delay[q->head];
            q->head = (uint8_t)((q->head + 1) % SD_QUEUE);
            q->n--;
            fire |= b;
        }
    }
    return fire;
}

/* A channel's send source for fx_mix_render, Q31: the channel at a level
 * ramping g0 -> g over the block (Pre: 1). */
static void send_source(const float *buf, int ch, float g0, float g, unsigned frames)
{
    const float32x4_t i4 = { 1.0f / (float)frames, 2.0f / (float)frames, 3.0f / (float)frames,
                             4.0f / (float)frames };
    const float32x4_t step4 = vdupq_n_f32(4.0f / (float)frames);
    float32x4_t t = i4;

    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t gv = vmlaq_n_f32(vdupq_n_f32(g0), t, g - g0);
        int32x4_t w = vcvtq_s32_f32(vmulq_n_f32(vmulq_f32(vld1q_f32(buf + f), gv), 2147483648.0f));
        vst1q_lane_s32(&sends[f][ch], w, 0);
        vst1q_lane_s32(&sends[f + 1][ch], w, 1);
        vst1q_lane_s32(&sends[f + 2][ch], w, 2);
        vst1q_lane_s32(&sends[f + 3][ch], w, 3);
        t = vaddq_f32(t, step4);
    }
}

/* The mix through the sends' returns and the mix compressor, in Q31. */
static void mix_effects(float *ml, float *mr, unsigned flags, unsigned frames)
{
    int32_t m[AUDIO_BLOCK][2] __attribute__((aligned(16)));

    for (unsigned f = 0; f < frames; f += 4) {
        int32x4x2_t w = { { vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(ml + f), 2147483648.0f)),
                            vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(mr + f), 2147483648.0f)) } };
        vst2q_s32(&m[f][0], w);
    }
    fx_mix_render(m, (const int32_t (*)[CHANNELS])sends, frames, flags);
    for (unsigned f = 0; f < frames; f += 4) {
        int32x4x2_t w = vld2q_s32(&m[f][0]);
        vst1q_f32(ml + f, vmulq_n_f32(vcvtq_f32_s32(w.val[0]), 1.0f / 2147483648.0f));
        vst1q_f32(mr + f, vmulq_n_f32(vcvtq_f32_s32(w.val[1]), 1.0f / 2147483648.0f));
    }
}

/* Every voice stopped where it is (the overload guard, a hush). */
static void stop_voices(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        for (int z = 0; z < ZONES; z++) {
            sleep_voice(&zi[ch][z].r);
            zi[ch][z].r.fade = 0;
        }
        zc[ch].mach = 0;
        zc[ch].want = 0;
        zc[ch].zsd = zc[ch].last = 0.0f;
        sv[ch].on = 0;
        for (int z = 0; z < ZONES; z++) {
            zi[ch][z].sv.on = 0;
            env_rest(&zi[ch][z].sv);
            grain_rest(IX(ch, z));
            tlock_idle(IX(ch, z));
        }
        zc[ch].smp = 0;
        env_rest(&sv[ch]);
        grain_rest(ch);
        tlock_idle(ch);
        sdq[ch].n = 0;
    }
    memset(grain_live, 0, sizeof(grain_live));
}

/* A Stereo/Right channel's master (ch) has it as its right side. */
static int pair_right(int ch)
{
    return ch + 1 < CHANNELS && preset.ch[ch + 1].mode == MODE_STEREO && zc[ch + 1].multi ? ch + 1 : -1;
}

static void steal_inst(int ch, int z)
{
    struct zinst *in = &zi[ch][z];

    steal_tail[ch] += in->tail;
    in->tail = 0.0f;
    cut_inst(ch, z);
    cut_sample(ch, z);
    zc[ch].smp &= (uint8_t)~(1u << z);
}

/* Stops one note-older zone of a multi channel (the guard): its instances
 * (a Stereo/Right pair's two sides) render no more, and each side's last
 * output ramps to 0 over the next block. Returns the instances stopped. */
static int steal_one(void)
{
    struct steal_inst in[CHANNELS * ZONES * 2];
    struct steal_cand cand[CHANNELS * ZONES];
    int ni = 0;

    for (int ch = 0; ch < CHANNELS; ch++) {
        const struct zchan *q = &zc[ch];
        const int rc = pair_right(ch);
        const uint8_t sm = (uint8_t)(q->mach | q->smp), sr = rc >= 0 ? (uint8_t)(zc[rc].mach | zc[rc].smp) : 0u;

        if (!q->multi || preset.ch[ch].mode == MODE_STEREO) {
            continue;
        }
        for (int side = 0; side < 2; side++) {
            const int c = side ? rc : ch;

            for (unsigned m = side ? sr : sm; m; m &= m - 1) {
                int z = __builtin_ctz(m);
                const struct zinst *zz = &zi[c][z];

                in[ni++] = (struct steal_inst){
                    (int8_t)ch, (int8_t)z, (uint8_t)side,
                    (uint8_t)(zz->sv.stage == ENV_RELEASE || (!zsrc(c, z)->machine && zz->sv.tail)),
                    (uint8_t)(zz->r.fade != 0), zz->born, zz->peak
                };
            }
        }
    }
    int n = zsel_cands(in, ni, cand);
    int k = zsel_steal(cand, n);

    if (k < 0) {
        return 0;
    }
    const int ch = cand[k].ch, z = cand[k].z, rc = pair_right(ch);
    int got = 0;

    for (int side = 0; side < 2; side++) {
        const int c = side ? rc : ch;

        if (c < 0 || !(((zc[c].mach | zc[c].smp) >> z) & 1)) {
            continue;
        }
#ifdef PROFILE_ZLOG
        zlog_line_at("ZM ", c, zc[c].mach | zc[c].smp, block_now - 1u);
        zlog_line_at("ZX ", c, z, block_now - 1u);
        zx_pend |= 1u << c;
#endif
        steal_inst(c, z);
        engine_status.stolen++;
        got++;
    }
    return got;
}

static void hush_done(void)
{
    stop_voices();
    for (int ch = 0; ch < CHANNELS; ch++) {
        zc[ch].zv_set = 0;
        zc[ch].hold_set = 0;
        fx_hold_release(ch);
    }
    memset(fx_tail, 0, sizeof(fx_tail));
    mix_live = 0;
    hush_fade = 0;
    engine_status.awake = 0;
    engine_status.latched = 0;
    /* a channel's chout is a phase mod source next block */
    memset(chout, 0, sizeof(chout));
    memset(chmod, 0, sizeof(chmod));
    __asm__ volatile("dmb" ::: "memory");
    hushed = 1;
}

void engine_hush(void)
{
    uint32_t t0 = time_us(), b0 = audio_blocks();

    hush_req = 1;
    while (!hushed) {
        uint32_t t = time_us() - t0;
        if (!b0 || t > 50000u || (t > 5000u && audio_blocks() == b0)) {
            /* audio isn't running */
            uint32_t f;
            __asm__ volatile("mrs %0, cpsr\n cpsid i" : "=r"(f) :: "memory");
            if (!hushed) {
                hush_done();
            }
            __asm__ volatile("msr cpsr_c, %0" :: "r"(f) : "memory");
        }
    }
}

void engine_relatch(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        for (int z = 0; z < ZONES; z++) {
            zi[ch][z].r.relatch = 1;
            zi[ch][z].r.ctl_ok = 0;
        }
        zc[ch].zv_set = 0;
        zc[ch].hold_set = 0;
        fx_hold_release(ch);
    }
}

void engine_unhush(void)
{
    __asm__ volatile("dmb" ::: "memory");
    hush_req = 0;
}

/* The block's outputs scaled by a ramp g0 -> g1. */
static void hush_ramp(int32_t out[][AUDIO_OUTPUTS], int32_t mix[][2], unsigned frames, float g0, float g1)
{
    float d = (g1 - g0) / (float)frames;

    for (unsigned f = 0; f < frames; f++) {
        float g = g0 + d * (float)(f + 1);
        for (unsigned o = 0; o < AUDIO_OUTPUTS; o++) {
            out[f][o] = (int32_t)((float)out[f][o] * g);
        }
        mix[f][0] = (int32_t)((float)mix[f][0] * g);
        mix[f][1] = (int32_t)((float)mix[f][1] * g);
    }
}

void engine_render(int32_t out[][AUDIO_OUTPUTS], int32_t mix[][2],
                   const int32_t in[][2], unsigned frames)
{
    uint32_t start = time_ticks();
    DIAG_IRQ(DT_IRQ_CV, 0);
    interp_block();
#ifdef TEST_FAULT
    test_fault_irq();
#endif
    float ml[AUDIO_BLOCK] __attribute__((aligned(16))), mr[AUDIO_BLOCK] __attribute__((aligned(16)));
    uint8_t gates, rising = 0, rise_at[CHANNELS] = { 0 };
    prof_to(PS_RGT);
    if (panel_gate_irq()) {
        gates = gate_edges(frames, &rising, rise_at);
    } else {
        gates = panel_gates_now();
        uint8_t level_rise = gates & (uint8_t)~last_gates, edges = panel_gate_edges();
        /* Triggers come from the latched edges (short pulses between blocks
         * count, no double counting); if the edge latch never fires while gate
         * levels do rise, fall back to the levels. */
        static unsigned level_only_rises;
        static int use_levels, seen_edges;
        if (edges) {
            seen_edges = 1;
        } else if (level_rise && !seen_edges && ++level_only_rises >= 4) {
            use_levels = 1;
        }
        rising = use_levels ? level_rise : edges;
        for (int ch = 0; ch < CHANNELS; ch++) {
            gate_held[ch] = (gates >> ch) & 1 ? ~0u : 0u;
        }
    }
    uint8_t awake = 0;

    last_gates = gates;
    engine_status.gates = gates;
    panel_sample();
    prof_to(PS_RCV);
    cv_poll();
#ifdef PROFILE_CVWAVE
    cvwave();
#endif
    preset_cv_scan();
    prof_to(PS_RGT);
    DIAG_IRQ(DT_IRQ_TRIGGERS, 0);
    uint8_t fire = 0, latched = engine_status.latched;
    uint8_t off[CHANNELS] = { 0 }, tsrc[CHANNELS] = { 0 };
    unsigned salt0 = mdkit_noise_salt;
    pair_effective();
    {
        int8_t master[CHANNELS];
        uint8_t listens = 0, ui = 0;

        for (int ch = 0; ch < CHANNELS; ch++) {
            master[ch] = preset.ch[ch].mode == MODE_STEREO ? (int8_t)preset_param_channel(ch) : -1;
            listens |= (uint8_t)(is_master(ch) << ch);
            if (master[ch] >= 0) {
                if (ui_trig[ch]) {
                    ui_trig[ch] = 0;
                    ui |= (uint8_t)(1u << ch);
                }
                if (latch_req[ch]) {
                    latch_req[ch] = 0;
                    latch_req[master[ch]] = 1;
                }
            }
        }
        zsel_right_merge(master, CHANNELS, listens, &rising, rise_at, gate_held, &ui);
        for (int ch = 0; ch < CHANNELS; ch++) {
            ui_trig[ch] |= (ui >> ch) & 1;
        }
    }
    for (int ch = 0; ch < CHANNELS; ch++) {
        uint8_t group = 0, src = 0, b = (uint8_t)(1u << ch);
        unsigned at = 0;
        if (((rising & ~latched) >> ch) & 1 && !gate_wait[ch]) {
            gate_wait[ch] = (uint16_t)(gate_delay + rise_at[ch] + 1);
        }
        if (gate_wait[ch]) {
            if (gate_wait[ch] <= frames) {
                at = gate_wait[ch] - 1u;
                gate_wait[ch] = 0;
                if (!(latched & b)) {
                    group = gate_group(ch) & (uint8_t)~latched;
                    src = (uint8_t)ch;
                }
            } else {
                gate_wait[ch] = (uint16_t)(gate_wait[ch] - frames);
            }
        }
        if (latch_req[ch]) {
            latch_req[ch] = 0;
            if (latched & b) {
                latched &= (uint8_t)~b;
                for (int c = 0; c < CHANNELS; c++) {
                    for (int z = 0; z < ZONES; z++) {
                        struct zinst *in = &zi[c][z];

                        if (in->src == TRIG_SRC_LATCH + ch && in->r.machine && !in->r.asleep) {
                            in->r.fade = FADE_BLOCKS;
                        }
                    }
                }
            } else {
                latched |= b;
                ui_trig[ch] = 1;
            }
        }
        if (ui_trig[ch] || auto_trig[ch]) {
            src = (uint8_t)(ui_trig[ch] ? 8 + ch : TRIG_SRC_AUTO);
            if (latched & b) {
                src = (uint8_t)(TRIG_SRC_LATCH + ch);
            }
            ui_trig[ch] = auto_trig[ch] = 0;
            group = is_master(ch) ? gate_group(ch) : b;
            at = 0;
        }
        for (int c = 0; group >> c; c++) {
            if ((group >> c) & 1) {
                tsrc[c] = src;
                off[c] = (uint8_t)at;
            }
        }
        fire |= group;
    }
    /* After an overload trip a running sequencer would restart the one-shot
     * loops (grains) at once, and they would play on once the heavy voices
     * have died away. */
    if (overload_hold) {
        overload_hold--;
        fire = 0;
        latched = 0;
        deferred = 0;
        for (int c = 0; c < CHANNELS; c++) {
            sdq[c].n = 0;
            zc[c].want = 0;
        }
    }
    engine_status.latched = latched;
    {
        struct held_hist *h = &held_hist[block_now % HELD_BLOCKS];
        memcpy(h->gate, gate_held, sizeof(h->gate));
        uint8_t btn = (uint8_t)(engine_buttons | engine_virtual_buttons), merged = btn;

        for (int r = 0; r < CHANNELS; r++) {
            if (preset.ch[r].mode == MODE_STEREO && ((btn >> r) & 1)) {
                merged |= (uint8_t)(1u << preset_param_channel(r));
            }
        }
        h->buttons = merged;
        h->latched = latched;
    }
    fire = start_delays(fire, off, tsrc, frames);
    for (int c = 0; c < CHANNELS; c++) {
        if ((fire >> c) & 1) {
            engine_status.trigger_src[c] = tsrc[c];
        }
    }
    fire |= deferred;
    prof_to(PS_REST);
    if (hushed && !hush_req) {
        hushed = 0;
        fire |= hush_fire;
        hush_fire = 0;
    }
    if (hush_req) {
        if (!hushed && !hush_fade) {
            hush_fade = HUSH_BLOCKS;
        }
        hush_fire |= fire;
        fire = 0;
    }
    if (hushed) {
        memset(out, 0, sizeof(out[0]) * frames);
        memset(mix, 0, sizeof(mix[0]) * frames);
        for (int ch = 0; ch < CHANNELS; ch++) {
            engine_status.peak[ch] *= PEAK_DECAY;
            zone_peaks(ch, -1.0f);
        }
        engine_status.voices = 0;
        overload_run = 0;
        frame_now += frames;
        block_now++;
        return;
    }
    for (unsigned f = 0; f < frames; f++) {
        ml[f] = mr[f] = 0.0f;
    }
    int order[CHANNELS];
    render_order(order);
    sample_in = in;
    chout_cur ^= 1u;
    chout_done = 0;
    if (right_ok_set) {
        memset(grain_right_ok, 0, sizeof(grain_right_ok));
        memset(tl_right_ok, 0, sizeof(tl_right_ok));
        right_ok_set = 0;
    }
    prof_to(PS_TL);
    tlock_block(frames, in);
    prof_to(PS_REST);
    uint8_t live = 0, lanes, comp_lanes;
    int fx = fx_busy(&lanes);
    unsigned mixfx = fx_mix_busy(frames, &comp_lanes);
    if (mixfx & FXM_EFFECTS) {
        memset(sends, 0, sizeof(sends));
    }
    mach_mask = 0;
    for (int ch = 0; ch < CHANNELS; ch++) {
        mach_mask |= (uint8_t)(has_machine_zone(ch) << ch);
    }
    for (int i = 0; i < CHANNELS; i++) {
        int ch = order[i];
        int trig = (fire >> ch) & 1, ok;
        float *buf = chout[chout_cur][ch];
        uint8_t b = (uint8_t)(1u << ch);
        if ((pm_srcs >> ch) & 1) {
            memset(chmod[chout_cur][ch], 0, sizeof(chmod[0][0]));
        }

        vslot = param_ch(ch) != ch ? ch : -1;
        zc[ch].chunked = 0;
        defer_hit &= (uint8_t)~b;
        ok = channel_render(ch, trig, off[ch], buf, frames);
        vslot = -1;
        if (trig) {
            if (((defer_hit >> ch) & 1) && ++defer_age[ch] < DEFER_BLOCKS) {
                deferred |= b;
            } else {
                deferred &= (uint8_t)~b;
                defer_age[ch] = 0;
                zc[ch].want = 0;
                engine_status.triggers[ch]++;
            }
        }
        if (steal_tail[ch] != 0.0f) {
            if (ok <= 0) {
                memset(buf, 0, sizeof(float) * frames);
            }
            const float d = steal_tail[ch] / (float)frames;
            float r = steal_tail[ch];

            for (unsigned f = 0; f < frames; f++) {
                r -= d;
                buf[f] += r;
            }
            steal_tail[ch] = 0.0f;
            ok = 1;
        }
        chout_done |= b;
        if (ok <= 0) {
            for (unsigned f = 0; f < frames; f++) {
                buf[f] = 0.0f;
            }
            if (((lanes >> ch) & 1) && fx_tail[ch]) {
                live |= b;
            }
            continue;
        }
        {
            float xg[AUDIO_BLOCK] __attribute__((aligned(16)));
            const int held = cfg_of(ch)->s.hold != ZH_NONE;

            if (held) {
                hold_begin(&cfg_of(ch)->s, zc[ch].hold_set ? zc[ch].hold_last : 0);
            }
            int xf = xfade_gains(param_ch(ch), xg, frames);
            if (held) {
                hold_end();
            }
            if (xf) {
                for (unsigned f = 0; f < frames; f += 4) {
                    vst1q_f32(buf + f, vmulq_f32(vld1q_f32(buf + f), vld1q_f32(xg + f)));
                }
            }
        }
        live |= b;
        awake |= b;
        fx_tail[ch] = FX_TAIL_BLOCKS;
    }
    prof_to(PS_MAC);
    machines_ahead();
    chunk_cost = 0;
#ifdef TRIG_TRACE
    chunk_hist[chunk_n < 16 ? chunk_n : 16]++;
    if (block_now & 1) {
        chunk_span[chunk_n + chunk_prev < 32 ? chunk_n + chunk_prev : 32]++;
    }
    chunk_prev = chunk_n;
    chunk_n = 0;
#endif
    mdkit_noise_salt = salt0;
    prof_to(PS_CFX);
    if (fx || (mixfx & FXM_CHANNELS)) {
        DIAG_IRQ(DT_IRQ_FX, 0);
        fx_render(chout[chout_cur], frames, fx, lanes | comp_lanes, mixfx, in);
    }
    if (fx) {
        for (int ch = 0; ch < CHANNELS; ch++) {
            if (((live & ~awake) >> ch) & 1 && peak_abs(chout[chout_cur][ch], frames) < QUIET_LEVEL) {
                fx_tail[ch]--;
            }
        }
    }
    prof_to(PS_MIX);
    const float32x4_t step4 = vdupq_n_f32(4.0f / (float)frames);
    const float32x4_t i4 = { 1.0f / (float)frames, 2.0f / (float)frames, 3.0f / (float)frames,
                             4.0f / (float)frames };
    for (int i = 0; i < CHANNELS; i++) {
        int ch = order[i];
        const struct channel_cfg *c = cfg_of(ch);
        float peak = 0.0f;
        float *buf = chout[chout_cur][ch];

        if (!((live >> ch) & 1)) {
            mix_live &= (uint8_t)~(1u << ch);
            for (unsigned f = 0; f < frames; f++) {
                out[f][ch] = 0;
            }
            if (ch == engine_scope_ch) {
                scope_capture(buf, frames);
            }
            engine_status.peak[ch] *= PEAK_DECAY;
            zone_peaks(ch, -1.0f);
            continue;
        }
        int was_live = (mix_live >> ch) & 1;
        float gl = mix_gl[ch], gr = mix_gr[ch], mg = mix_g[ch];
        if (!was_live || ((fire >> ch) & 1) || ctl_block(ch)) {
            const int held = c->s.hold != ZH_NONE;

            if (held) {
                hold_begin(&c->s, zc[ch].hold_set ? zc[ch].hold_last : 0);
            }
            /* A stereo pair (stock, measured): the first channel hard left, the
             * Stereo/Right one hard right, Pan ignored. */
            int pan = preset.ch[ch].mode == MODE_STEREO ? 100 :
                      ch + 1 < CHANNELS && preset.ch[ch + 1].mode == MODE_STEREO ? -100 :
                      modulated(&preset.ch[ch], ch, D_PAN, preset.ch[ch].pan, -100, 100);
            int mixdb = mix_level(c, ch);
            /* Stock's pan law (measured): g(x) = x(2 - x) per side, -2.5 dB at
             * the centre. */
            float p = (float)(pan + 100) * 0.005f, q = 1.0f - p;
            gr = p * (1.0f + q);
            gl = q * (1.0f + p);
            if (!((mix_memo >> ch) & 1) || mix_key[ch] != mixdb) {
                mix_val[ch] = fast_exp2((float)mixdb * (0.1f / 6.0205999f));
                mix_key[ch] = mixdb;
                mix_memo |= (uint8_t)(1u << ch);
            }
            if (held) {
                hold_end();
            }
            mg = c->mix_on && mixdb > MIX_MIN ? mix_val[ch] : 0.0f;
            gl *= mg;
            gr *= mg;
        }
        /* Pan/mix CV changes ramp over the block. */
        float gl0 = was_live ? mix_gl[ch] : gl, gr0 = was_live ? mix_gr[ch] : gr;
        float mg0 = was_live ? mix_g[ch] : mg;
        float32x4_t t = i4;
        mix_gl[ch] = gl;
        mix_gr[ch] = gr;
        mix_g[ch] = mg;
        if (mixfx & FXM_EFFECTS) {
            send_source(buf, ch, fx_send_pre(ch) ? 1.0f : mg0, fx_send_pre(ch) ? 1.0f : mg, frames);
        }
        mix_live |= (uint8_t)(1u << ch);
        float32x4_t pk = vdupq_n_f32(0.0f);
        for (unsigned f = 0; f < frames; f += 4) {
            float32x4_t s = vld1q_f32(buf + f);
            int32x4_t w = vcvtq_s32_f32(vmulq_n_f32(s, 2147483648.0f));    /* saturates */
            vst1q_lane_s32(&out[f][ch], w, 0);
            vst1q_lane_s32(&out[f + 1][ch], w, 1);
            vst1q_lane_s32(&out[f + 2][ch], w, 2);
            vst1q_lane_s32(&out[f + 3][ch], w, 3);
            float32x4_t l = vmlaq_n_f32(vdupq_n_f32(gl0), t, gl - gl0), r = vmlaq_n_f32(vdupq_n_f32(gr0), t, gr - gr0);
            vst1q_f32(ml + f, vmlaq_f32(vld1q_f32(ml + f), s, l));
            vst1q_f32(mr + f, vmlaq_f32(vld1q_f32(mr + f), s, r));
            t = vaddq_f32(t, step4);
            pk = vmaxq_f32(pk, vabsq_f32(s));
        }
        float32x2_t ph = vpmax_f32(vget_low_f32(pk), vget_high_f32(pk));
        peak = vget_lane_f32(vpmax_f32(ph, ph), 0);
        engine_status.peak[ch] = decay_peak(engine_status.peak[ch], peak * 2.0f);
        zone_peaks(ch, peak * 2.0f);
        if (ch == engine_scope_ch) {
            scope_capture(buf, frames);
        }
    }
    DIAG_IRQ(DT_IRQ_MIX, 0);
    if (mixfx & (FXM_MIX | FXM_EFFECTS)) {
        mix_effects(ml, mr, mixfx, frames);
    }
    float32x4_t pkl = vdupq_n_f32(0), pkr = pkl;
    int32x4_t pki = vdupq_n_s32(0);
    for (unsigned f = 0; f < frames; f += 4) {
        float32x4_t l = vld1q_f32(ml + f), r = vld1q_f32(mr + f);
        int32x4x2_t w = { { vcvtq_s32_f32(vmulq_n_f32(l, 2147483648.0f)),
                            vcvtq_s32_f32(vmulq_n_f32(r, 2147483648.0f)) } };
        vst2q_s32(&mix[f][0], w);                       /* interleaves L/R */
        pkl = vmaxq_f32(pkl, vabsq_f32(l));
        pkr = vmaxq_f32(pkr, vabsq_f32(r));
        pki = vmaxq_s32(pki, vqabsq_s32(vld1q_s32(&in[f][0])));
        pki = vmaxq_s32(pki, vqabsq_s32(vld1q_s32(&in[f + 2][0])));
    }
    float32x2_t hl = vpmax_f32(vget_low_f32(pkl), vget_high_f32(pkl));
    float32x2_t hr = vpmax_f32(vget_low_f32(pkr), vget_high_f32(pkr));
    float pl = vget_lane_f32(vpmax_f32(hl, hl), 0), pr = vget_lane_f32(vpmax_f32(hr, hr), 0);
    int32x2_t hi = vmax_s32(vget_low_s32(pki), vget_high_s32(pki));   /* lanes: L, R */
    float il = (float)vget_lane_s32(hi, 0) * (1.0f / 2147483648.0f);
    float ir = (float)vget_lane_s32(hi, 1) * (1.0f / 2147483648.0f);
    engine_status.mix_peak[0] = decay_peak(engine_status.mix_peak[0], pl);
    engine_status.mix_peak[1] = decay_peak(engine_status.mix_peak[1], pr);
    engine_status.in_peak[0] = decay_peak(engine_status.in_peak[0], il);
    engine_status.in_peak[1] = decay_peak(engine_status.in_peak[1], ir);
    engine_status.awake = awake;
#ifdef PROFILE_ZLOG
    zlog_window();
#endif
    frame_now += frames;
    block_now++;
    prof_to(PS_REST);
    if (hush_fade) {
        hush_ramp(out, mix, frames, (float)hush_fade / HUSH_BLOCKS, (float)(hush_fade - 1) / HUSH_BLOCKS);
        if (!--hush_fade) {
            hush_done();
        }
    }

    /* Render time and the overload guard per 32 frames (667 us). */
    static uint32_t win_ticks;
    static unsigned win_n;
    win_ticks += time_ticks() - start;
    if (++win_n < BLOCKS_PER_32) {
        return;
    }
    uint32_t us = win_ticks / 24u;
    win_ticks = 0;
    win_n = 0;
    engine_status.render_us_last = us;
    if (us > engine_status.render_us_max) {
        engine_status.render_us_max = us;
    }
    unsigned voices = 0;

    for (int ch = 0; ch < CHANNELS; ch++) {
        const struct zchan *q = &zc[ch];

        voices += (unsigned)__builtin_popcount(q->multi ? q->mach | q->smp : q->mach) + (!q->multi && sv[ch].on);
    }
    engine_status.voices = (uint8_t)voices;
    if (voices > engine_status.voices_max) {
        engine_status.voices_max = (uint8_t)voices;
    }
#ifdef TEST_GUARD_US
    us = TEST_GUARD_US * voices;
#endif
    int over = us > OVERLOAD_US;
    /* Sustained overload starves the main loop (and the UI): silence
     * everything until the next trigger rather than lock up. */
#ifdef TEST_OVERLOAD
    /* EXTRA=-DTEST_OVERLOAD=s: OVERLOAD_BLOCKS blocks over budget s seconds
     * after channel 1's first trigger. */
    static unsigned forced;
    static uint32_t first;
    if (!first && engine_status.triggers[0]) {
        first = time_us() | 1u;
    }
    if (first && forced < OVERLOAD_BLOCKS && time_us() - first > TEST_OVERLOAD * 1000000u) {
        forced++;
        over = 1;
    }
#endif
#ifdef TEST_STEAL
    /* EXTRA=-DTEST_STEAL=b: STEAL_SPANS spans over budget, b blocks after
     * channel 1's first trigger. */
    static unsigned forced_steal;
    static uint32_t first_steal;

    if (!first_steal && engine_status.triggers[0]) {
        first_steal = block_now + 1u;
    }
    if (first_steal && forced_steal < STEAL_SPANS && block_now + 1u - first_steal >= TEST_STEAL) {
        forced_steal++;
        over = 1;
    }
#endif
    if (over) {
        if (++overload_run >= OVERLOAD_BLOCKS) {
            stop_voices();
            overload_hold = OVERLOAD_HOLD;
            engine_status.overloads++;
            overload_run = 0;
        } else if (overload_run >= STEAL_SPANS) {
            int need = 1;

            if (us > OVERLOAD_US && voices) {
                need = (int)(((uint64_t)(us - OVERLOAD_US) * voices + us - 1u) / us);
            }
            while (need > 0) {
                int got = steal_one();

                if (!got) {
                    break;
                }
                need -= got;
            }
        }
    } else {
        overload_run = 0;
    }
}
