/* SPDX-License-Identifier: CC0-1.0
 * mdkit_efm_bd.c - EFM-BD standalone voice
 */
#include "mdkit_tables.h"
#include "mdkit_laws.h"
#include <stdint.h>
#include "mdkit_efm_bd.h"

/* ---- Fixed-point helpers ------------------------------------------------
 *
 * 24-bit signed words with 56-bit accumulators. Products enter the high half
 * of the accumulator; rounded operations round the complete sum.
 */
#define MDKIT_MASK24 UINT32_C(0xffffff)
#define MDKIT_MASK48 UINT64_C(0xffffffffffff)
#define MDKIT_MASK56 UINT64_C(0xffffffffffffff)

static inline int64_t mdkit_signed_bits(uint64_t word, unsigned bits)
{
    return (int64_t)(word << (64u - bits)) >> (64u - bits);   /* local: LOCAL_CHANGES */
}

static inline int64_t mdkit_s24(uint32_t w)
{ return (int32_t)(w << 8) >> 8; }

static inline int64_t mdkit_s56(uint64_t a)
{
    return mdkit_signed_bits(a & MDKIT_MASK56, 56);
}

static inline uint32_t mdkit_mid(uint64_t a)
{
    return (uint32_t)((a >> 24) & MDKIT_MASK24);
}

static inline uint32_t mdkit_low(uint64_t a)
{
    return (uint32_t)(a & MDKIT_MASK24);
}

static inline uint64_t mdkit_from24(uint32_t w)
{
    return ((uint64_t)(mdkit_s24(w) * (INT64_C(1) << 24))) & MDKIT_MASK56;
}

static inline uint64_t mdkit_from48(uint64_t w)
{
    return (uint64_t)mdkit_signed_bits(w & MDKIT_MASK48, 48) & MDKIT_MASK56;
}

static inline uint64_t mdkit_setmid(uint64_t a, uint32_t w)
{
    return (a & ~(UINT64_C(0xffffff) << 24)) |
           ((uint64_t)(w & MDKIT_MASK24) << 24);
}

static inline uint64_t mdkit_add(uint64_t a, uint64_t b)
{
    return (a + b) & MDKIT_MASK56;
}

static inline uint64_t mdkit_sub(uint64_t a, uint64_t b)
{
    return (a - b) & MDKIT_MASK56;
}

static inline uint64_t mdkit_asl(uint64_t a, unsigned n)
{
    return (a << n) & MDKIT_MASK56;
}

static inline uint64_t mdkit_asr(uint64_t a, unsigned n)
{
    return (uint64_t)(mdkit_s56(a) >> n) & MDKIT_MASK56;   /* local: floor division (LOCAL_CHANGES) */
}

static inline uint64_t mdkit_mpy(uint32_t a, uint32_t b)
{
    return (uint64_t)((int64_t)(int32_t)mdkit_s24(a) * (int32_t)mdkit_s24(b) * 2) & MDKIT_MASK56;
}

static inline uint64_t mdkit_mpyr(uint32_t a, uint32_t b)
{
    uint64_t acc = mdkit_mpy(a, b);
    acc = (acc + (UINT64_C(1) << 23)) & MDKIT_MASK56;
    if ((acc & MDKIT_MASK24) == 0) acc &= ~(UINT64_C(1) << 24);
    return acc & ~UINT64_C(0xffffff);
}

static inline uint64_t mdkit_and_mid(uint64_t a, uint32_t mask)
{
    return mdkit_setmid(a, mdkit_mid(a) & mask);
}

static inline uint64_t mdkit_pack48(uint32_t hi, uint32_t lo)
{
    return ((uint64_t)(hi & MDKIT_MASK24) << 24) | (lo & MDKIT_MASK24);
}

static inline uint32_t mdkit_acc_to_word(uint64_t a)
{
    /* local: bits 24..55 saturated to 24 bits (one ssat; LOCAL_CHANGES) */
    const int32_t v = (int32_t)(uint32_t)(a >> 24);
#ifdef __ARM_FEATURE_SAT
    return (uint32_t)__builtin_arm_ssat(v, 24) & 0xffffffu;
#else
    return (uint32_t)(v < -0x800000 ? -0x800000 : v > 0x7fffff ? 0x7fffff : v) & 0xffffffu;
#endif
}

/* ---- Local coefficient construction ------------------------------------ */

static uint32_t bd_ptch(unsigned lane)
{
    const unsigned d = (lane >> 5) + 32u;
    return ((uint32_t)mdkit_law_pitch[d & 127u] << ((d >> 7) + 1u)) & MDKIT_MASK24;
}

static uint32_t bd_ramp_level(float ramp)
{
    return (UINT32_C(0xf00000) + ((unsigned)(128.0f * ramp) << 9)) & MDKIT_MASK24;
}

static uint32_t bd_decay(unsigned lane, unsigned rate)
{
    return mdkit_law_decay[147u + ((lane * rate) >> 12)] & MDKIT_MASK24;
}

/* ---- Control clock ------------------------------------------------------ */

static void efm_clock_seed(mdkit_control_clock *c, unsigned count,
                          const unsigned char *knobs)
{
    c->count = count;
    for (unsigned i = 0; i < count; ++i) {
        const float v = (float)knobs[i];
        c->target[i] = c->raw[i] = c->current[i] = c->pending[i] = v;
    }
    c->block = 0;
    c->next_update = 0;
    c->publish_block = 0;
    c->pending_valid = 0;
}

/* Lanes hold lane/128 (14-bit lanes, exact in float). Before the first
 * render a control latches: it starts at its value instead of gliding. */
static void efm_clock_latch(mdkit_control_clock *c)
{
    for (unsigned i = 0; i < c->count; ++i)
        c->raw[i] = c->current[i] = c->pending[i] = c->target[i];
    c->pending_valid = 0;
}

static void efm_clock_target(mdkit_control_clock *c, unsigned index,
                            unsigned value)
{
    if (index < c->count)
        c->target[index] = (float)(value > 127u ? 127u : value);
    if (!c->block)
        efm_clock_latch(c);
}

static void efm_clock_boundary(mdkit_control_clock *c)
{
    if (c->pending_valid && c->block >= c->publish_block) {
        for (unsigned i = 0; i < c->count; ++i) c->current[i] = c->pending[i];
        c->pending_valid = 0;
    }
    if (c->block == c->next_update) {
        for (unsigned i = 0; i < c->count; ++i) {
            c->pending[i] = c->raw[i];
            c->raw[i] = (float)((3u * (uint32_t)(128.0f * c->raw[i]) + 128u * (uint32_t)c->target[i]) / 4u) / 128.0f;
        }
        c->pending_valid = 1;
        c->publish_block = c->block + 1;
        c->next_update += 12;
    }
    c->block += 1;
}

static uint32_t bd_sine(uint16_t index)
{
    return mdkit_sine_efm[index & 0x7fffu];   /* local: table (LOCAL_CHANGES) */
}

static void bd_core(const uint32_t y[9], uint32_t *fb, uint32_t *op1,
                    uint32_t *op2, uint64_t *l1, uint64_t *l2, uint64_t *l3,
                    uint32_t out[32])
{
    uint32_t x1 = y[1], x2 = y[2], x3 = y[3], x4 = y[4];
    uint32_t x5 = y[5], x6 = y[6], x8 = y[8];
    uint32_t x0f = *fb, x10 = *op1, x11 = *op2;
    uint64_t lb = *l1, ld = *l2, l12 = *l3;
    for (unsigned i = 0; i < 32; ++i) {
        uint32_t y1 = x0f, x0 = x8;
        uint64_t b = mdkit_mpy(x0, y1);
        uint32_t t1 = x1;
        uint64_t a = mdkit_mpy(y1, t1);
        x0f = mdkit_mid(b);
        b = mdkit_asl(a, 3);
        b = mdkit_add(b, mdkit_from24(t1));
        uint32_t y0 = x3;
        y1 = mdkit_mid(b);
        a = mdkit_mpy(y1, y0);
        const uint64_t xx = l12;
        a = mdkit_asr(a, 5);
        b = mdkit_from48(lb);
        b = mdkit_add(b, mdkit_from48(xx));
        b = mdkit_and_mid(b, 0x7fff);
        const uint16_t idx1 = (uint16_t)mdkit_mid(b);
        b = mdkit_sub(b, mdkit_from48(xx));
        b = mdkit_add(b, a);
        y0 = x6;
        x0 = bd_sine(idx1) & MDKIT_MASK24;
        lb = mdkit_pack48(mdkit_mid(b), mdkit_low(b));
        a = mdkit_mpy(y0, x0);
        y0 = x10;
        a = mdkit_asr(a, 8);
        t1 = x5;
        l12 = a & MDKIT_MASK48;
        b = mdkit_mpy(t1, y0);
        a = mdkit_mpyr(y0, x0);
        x10 = mdkit_mid(b);
        x0 = mdkit_mid(a);
        b = mdkit_mpyr(x0, y1);
        y0 = x4;
        t1 = mdkit_mid(b);
        b = mdkit_mpy(t1, y0);
        b = mdkit_asl(b, 3);
        b = mdkit_add(b, mdkit_from24(y1));
        a = mdkit_from48(ld);
        b = mdkit_asr(b, 8);
        const uint16_t idx2 = (uint16_t)mdkit_mid(a);
        a = mdkit_add(a, b);
        a = mdkit_and_mid(a, 0x7fff);
        x0 = bd_sine(idx2) & MDKIT_MASK24;
        ld = mdkit_pack48(mdkit_mid(a), mdkit_low(a));
        y0 = x11;
        y1 = x2;
        b = mdkit_mpy(y1, y0);
        a = mdkit_mpyr(y0, x0);
        x11 = mdkit_mid(b);
        out[i] = mdkit_mid(a);
    }
    *fb = x0f; *op1 = x10; *op2 = x11; *l1 = lb; *l2 = ld; *l3 = l12;
}

static void bd_build_slots(const float k[MDKIT_EFM_BD_CONTROLS],
                           uint32_t y[9])
{
    unsigned l[MDKIT_EFM_BD_CONTROLS];
    for (unsigned i = 0; i < MDKIT_EFM_BD_CONTROLS; ++i)
        l[i] = (unsigned)(128.0f * k[i]);

    y[1] = bd_ptch(l[MDKIT_EFM_BD_PTCH]);
    y[2] = bd_decay(l[MDKIT_EFM_BD_DEC], 70u);
    y[3] = l[MDKIT_EFM_BD_MFRQ] << 9;
    if (y[3] < UINT32_C(0x10000)) y[3] = UINT32_C(0x10000);
    y[4] = l[MDKIT_EFM_BD_MOD] << 9;
    y[5] = bd_decay(l[MDKIT_EFM_BD_MDEC], 82u);
    y[6] = (l[MDKIT_EFM_BD_MFB] << 9) & MDKIT_MASK24;
    y[7] = bd_ramp_level(k[MDKIT_EFM_BD_RAMP]);
    y[8] = bd_decay(l[MDKIT_EFM_BD_RDEC], 75u);
}

/* ---- Default controls --------------------------------------------------- */

static const unsigned char mdkit_efm_bd_defaults[MDKIT_EFM_BD_CONTROLS] = {
    36, 76, 64, 55, 64, 64, 32, 127
};

static void mdkit_efm_bd_init(void *state)
{
    mdkit_efm_bd *s = (mdkit_efm_bd *)state;
    efm_clock_seed(&s->clock, MDKIT_EFM_BD_CONTROLS, mdkit_efm_bd_defaults);
    s->pos = 0;
    for (unsigned i = 0; i < 8; ++i) s->slot[i + 1] = 0;
    bd_build_slots(s->clock.current, s->slot);
    s->fb = s->op1_out = s->op2_out = 0;
    s->acc1 = s->acc2 = s->acc3 = 0;
    s->have_block = 0;
}

static void mdkit_efm_bd_set_control(void *state, unsigned index, unsigned value)
{
    efm_clock_target(&((mdkit_efm_bd *)state)->clock, index, value);
}

static void mdkit_efm_bd_trigger(void *state)
{
    mdkit_efm_bd *s = (mdkit_efm_bd *)state;
    s->op2_out = mdkit_acc_to_word(mdkit_add(mdkit_from24(0x50c335u), mdkit_from24(s->op2_out)));
    s->acc1 = s->acc2 = mdkit_pack48(4000u, 0);
    s->acc3 = 0;
    s->fb = bd_ramp_level(s->clock.current[MDKIT_EFM_BD_RAMP]);
    s->op1_out = UINT32_C(0x7fffff);
    s->have_block = 0;
    s->pos = 0;
}

static void mdkit_efm_bd_render(void *state, float *out, unsigned frames)
{
    mdkit_efm_bd *s = (mdkit_efm_bd *)state;
    while (frames) {
        if (s->pos == 0u) {
            efm_clock_boundary(&s->clock);
            bd_build_slots(s->clock.current, s->slot);
            s->have_block = 0;
        }
        if (!s->have_block) {
            bd_core(s->slot, &s->fb, &s->op1_out, &s->op2_out,
                    &s->acc1, &s->acc2, &s->acc3, s->block);
            s->have_block = 1;
        }
        unsigned n = 32u - s->pos;
        if (n > frames) n = frames;
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t w = s->block[s->pos + i] & MDKIT_MASK24;
            out[i] = (float)((w & 0x800000u)
                ? (int32_t)w - 0x1000000 : (int32_t)w) / 8388608.0f;
        }
        out += n;
        frames -= n;
        s->pos += n;
        if (s->pos >= 32u) s->pos = 0;
    }
}

static const char *const mdkit_efm_bd_control_names[MDKIT_EFM_BD_CONTROLS] = {
    "PTCH", "DEC", "RAMP", "RDEC", "MOD", "MFRQ", "MDEC", "MFB"
};

static void efm_latch(void *state)
{
    efm_clock_latch(&((mdkit_efm_bd *)state)->clock);
}

static void efm_idle(void *state, unsigned blocks)
{
    mdkit_efm_bd *s = (mdkit_efm_bd *)state;
    while (blocks--)
        efm_clock_boundary(&s->clock);
}

const mdkit_voice mdkit_voice_efm_bd = {
    "EFM-BD", 32u, MDKIT_EFM_BD_CONTROLS, mdkit_efm_bd_control_names, sizeof(mdkit_efm_bd), mdkit_efm_bd_init, mdkit_efm_bd_set_control, mdkit_efm_bd_trigger, mdkit_efm_bd_render, mdkit_efm_bd_defaults, efm_idle, efm_latch
};
