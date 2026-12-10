/* SPDX-License-Identifier: CC0-1.0
 * TRX-XT: self-contained drum synthesis.
 */
#include "mdkit_tables.h"
#include "mdkit_laws.h"
#include "mdkit_trx_xt.h"

/* ---- Default controls --------------------------------------------------- */
/* Active controls are in descriptor order; unused clock slots stay at 64. */
static const unsigned char mdkit_trx_xt_defaults[MDKIT_MAX_CONTROLS] = {
    64, 48, 48, 102, 64, 0, 0, 0
};


#define MD_MASK24 UINT32_C(0xffffff)
#define MD_MASK48 UINT64_C(0xffffffffffff)
#define MD_MASK56 UINT64_C(0xffffffffffffff)

static inline int64_t xt_signed_bits(uint64_t word, unsigned bits)
{
    return (int64_t)(word << (64u - bits)) >> (64u - bits);   /* local: LOCAL_CHANGES */
}
static inline int64_t xt_s24(uint32_t w) { return (int32_t)(w << 8) >> 8; }
static inline int64_t xt_s56(uint64_t a) { return xt_signed_bits(a & MD_MASK56, 56); }
static inline uint32_t xt_mid(uint64_t a) { return (uint32_t)((a >> 24) & MD_MASK24); }
static inline uint32_t xt_low(uint64_t a) { return (uint32_t)(a & MD_MASK24); }
static inline uint64_t xt_from24(uint32_t w)
{ return ((uint64_t)(xt_s24(w) * (INT64_C(1) << 24))) & MD_MASK56; }
static inline uint64_t xt_from48(uint64_t w)
{ return (uint64_t)xt_signed_bits(w & MD_MASK48, 48) & MD_MASK56; }

static inline uint64_t xt_setmid(uint64_t a, uint32_t w)
{ return (a & ~(UINT64_C(0xffffff) << 24)) | ((uint64_t)(w & MD_MASK24) << 24); }
static inline uint64_t xt_add(uint64_t a, uint64_t b) { return (a + b) & MD_MASK56; }
static inline uint64_t xt_sub(uint64_t a, uint64_t b) { return (a - b) & MD_MASK56; }

static inline uint64_t xt_asr(uint64_t a, unsigned n)
{
    return (uint64_t)(xt_s56(a) >> n) & MD_MASK56;   /* local: floor division (LOCAL_CHANGES) */
}
static inline uint64_t xt_mpy(uint32_t a, uint32_t b)
{ return (uint64_t)((int64_t)(int32_t)xt_s24(a) * (int32_t)xt_s24(b) * 2) & MD_MASK56; }







static inline uint64_t xt_and_mid(uint64_t a, uint32_t mask)
{ return xt_setmid(a, xt_mid(a) & mask); }
static inline uint64_t xt_pack48(uint32_t hi, uint32_t lo)
{ return ((uint64_t)(hi & MD_MASK24) << 24) | (lo & MD_MASK24); }
static inline uint32_t xt_acc_to_word(uint64_t a)
{
    /* local: bits 24..55 saturated to 24 bits (one ssat; LOCAL_CHANGES) */
    const int32_t v = (int32_t)(uint32_t)(a >> 24);
#ifdef __ARM_FEATURE_SAT
    return (uint32_t)__builtin_arm_ssat(v, 24) & 0xffffffu;
#else
    return (uint32_t)(v < -0x800000 ? -0x800000 : v > 0x7fffff ? 0x7fffff : v) & 0xffffffu;
#endif
}

static inline void xt_control_clock_seed(mdkit_control_clock *c, unsigned count,
                                         const unsigned char *knobs)
{
    c->count = count;
    for (unsigned i = 0; i < count; ++i) {
        const float v = (float)knobs[i];
        c->target[i] = c->raw[i] = c->current[i] = c->pending[i] = v;
    }
    c->block = 0; c->next_update = 0; c->publish_block = 0; c->pending_valid = 0;
}


static double xt_local_sin(double x)
{
    x -= 6.283185307179586476925286766559 * (double)(long long)(x / 6.283185307179586476925286766559
                                            + (x < 0.0 ? -0.5 : 0.5));
    if (x > 3.14159265358979323846 / 2.0) x = 3.14159265358979323846 - x;
    else if (x < -3.14159265358979323846 / 2.0) x = -3.14159265358979323846 - x;
    const double x2 = x * x;
    return x * (1.0 - x2 * (1.0 / 6.0 - x2 * (1.0 / 120.0 - x2 * (1.0 / 5040.0
        - x2 * (1.0 / 362880.0 - x2 * (1.0 / 39916800.0))))));
}

static double xt_local_exp2(double x)
{

    long long n = (long long)x;
    const double f = x - (double)n;
    const double y = f * 0.69314718055994530942;
    double term = 1.0, sum = 1.0;
    for (unsigned k = 1; k <= 14; ++k) {
        term *= y / (double)k;
        sum += term;
    }
    double scale = 1.0;
    while (n > 0) { scale *= 2.0; --n; }
    while(n < 0) { scale *= 0.5; ++n; }
    return sum * scale;
}


static uint32_t xt_local_sine(uint16_t index)
{
    return mdkit_sine_xt[index & 0x7fffu];   /* local: table (LOCAL_CHANGES) */
}
enum { MDKIT_TRX_PUBLISH=1, MDKIT_TRX_TRIGGER=2, MDKIT_TRX_FIRST=4 };
static inline void xt_trx_events_init(mdkit_control_clock *c,xt_trx_events *e)
{

    xt_control_clock_seed(c,8,mdkit_trx_xt_defaults); c->next_update=2;
    e->targets=e->trigger=e->triggered=0;
    for(unsigned i=0;i<8;++i){e->queued[i]=mdkit_trx_xt_defaults[i];e->last_raw[i]=(unsigned)mdkit_trx_xt_defaults[i] * 128u;}
}
static inline void xt_trx_events_target(xt_trx_events *e,unsigned count,unsigned i,unsigned value)
{ if(i<count){e->queued[i]=value>127?127:value;e->targets|=1u<<i;} }
static inline unsigned xt_trx_events_boundary(mdkit_control_clock *c,xt_trx_events *e,int trigger_only)
{
    unsigned result=0;
    if(c->pending_valid && c->block>=c->publish_block){
        for(unsigned i=0;i<8;++i)c->current[i]=c->pending[i];
        c->pending_valid=0;result=MDKIT_TRX_PUBLISH;
    }
    if(c->block==c->next_update){
        int changed=0;
        for(unsigned i=0;i<8;++i){
            uint32_t raw=(uint32_t)(128.0f*c->raw[i]);
            c->pending[i]=c->raw[i];changed|=raw!=e->last_raw[i];e->last_raw[i]=raw;
            c->raw[i]=(float)((3*raw+128*(uint32_t)c->target[i])/4)/128.0f;
        }
        c->pending_valid=changed&&!trigger_only;c->publish_block=c->block+1;c->next_update+=12;
    }
    for(unsigned i=0;i<8;++i)if(e->targets&(1u<<i))c->target[i]=(float)e->queued[i];
    e->targets=0;
    if(e->trigger){
        for(unsigned i=0;i<8;++i)c->current[i]=c->raw[i];
        result=MDKIT_TRX_PUBLISH|MDKIT_TRX_TRIGGER|(e->triggered?0:MDKIT_TRX_FIRST);
        e->trigger=0;e->triggered=1;
    }
    ++c->block;return result;
}
static uint32_t xt_pitch_curve(unsigned i){ const unsigned d=i+96u; return (uint32_t)mdkit_law_pitch[d&127u]<<(d>>7); }
static void trx_xt_packet(const float k[8],uint32_t o[9]){unsigned r[8];for(unsigned j=0;j<8;++j)r[j]=(unsigned)(128.0f*k[j]);o[0]=mdkit_law_decay[200u+((r[1]*220u)>>14)];o[1]=xt_pitch_curve(r[0]>>6);o[2]=(r[2]+3u)>>6;o[3]=(8388607u-384u*r[5])&MD_MASK24;o[4]=(8388609u+384u*r[5])&MD_MASK24;o[5]=(r[6]*r[6]>>14)*2u;o[6]=8134709u+15u*r[3];o[7]=8388607u-256u*r[4];o[8]=4194304u+256u*r[4];}
#include "mdkit_trx_xt_rec.h"
static uint32_t xt_attack_shape(unsigned i){return i<64u?(uint32_t)trx_xt_rec[i]&MD_MASK24:0;}




static uint32_t xt_sine(uint16_t index){return xt_local_sine(index);}


static void xt_build_controls(mdkit_trx_xt *s, int full)
{
    uint32_t packet[9];trx_xt_packet(s->clock.current,packet);
    s->decay=packet[0];s->pitch=packet[1];s->ramp_amount=packet[2];
    s->fold_upper=packet[3];s->fold_lower=packet[4];s->fold_step=packet[5];s->ramp_decay=packet[6];
    if(full){s->damp_seed=packet[7];s->amplitude=packet[7];s->attack_gain=packet[8];}
}

static void xt_trx_xt_init(void *state)
{
    mdkit_trx_xt *s = (mdkit_trx_xt *)state;
    xt_trx_events_init(&s->clock,&s->events);
    s->pos = 0;
    s->amplitude = s->attack_gain = s->ramp = s->stage = 0;
    s->damp_seed = 0;
    s->phase_hi = s->phase_lo = 0;
    s->out_prev = s->dmp_a = s->dmp_b = 0;
    for (unsigned i = 0; i < 32; ++i) s->delay[i] = 0;
    s->have_block = 0;
    xt_build_controls(s,1);
}

static void xt_trx_xt_set_control(void *state, unsigned i, unsigned v)
{
    xt_trx_events_target(&((mdkit_trx_xt *)state)->events,7,i,v);
}


static void xt_apply_trigger(void *state)
{
    mdkit_trx_xt *s = (mdkit_trx_xt *)state;

    s->stage = 3;
    s->ramp  = 0x7ffcb9u;
    s->amplitude    = s->damp_seed;
    s->phase_hi = 0; s->phase_lo = 0;
    s->dmp_a = s->fold_upper;
    s->dmp_b = s->fold_lower;
    s->have_block = 0;
}
static void xt_trx_xt_trigger(void *state)
{ ((mdkit_trx_xt *)state)->events.trigger=1; }



static void xt_ring32(mdkit_trx_xt *s, uint32_t out[32])
{
    uint32_t x1 = s->out_prev;
    for (unsigned i = 0; i < 32; ++i) {
        const uint32_t a = xt_mid(xt_mpy(x1, 0x733333u));
        out[i] = a;
        x1 = a;
    }
}


static void xt_attack_window(mdkit_trx_xt *s, uint32_t out[32], unsigned first)
{
    const uint32_t scale = s->attack_gain;
    for (unsigned k = 0; k < 16; ++k) {
        const uint32_t w0 = xt_attack_shape(first + 2 * k);
        const uint32_t w1 = xt_attack_shape(first + 2 * k + 1);
        const uint32_t a = xt_mid(xt_mpy(scale, w0));
        const uint32_t b = xt_mid(xt_mpy(scale, w1));
        out[2 * k] = a;
        out[2 * k + 1] = b;
    }
}


static void xt_main(mdkit_trx_xt *s, uint32_t out[32])
{
    uint32_t ring[32];


    uint64_t a = xt_asr(xt_from24(s->pitch), 6);
    const uint32_t ring_sum = s->ramp;
    a = xt_add(a, xt_mpy(ring_sum, s->ramp_amount));
    s->ramp = xt_mid(xt_mpy(ring_sum, s->ramp_decay));


    uint32_t x1 = xt_mid(a);
    uint32_t x0 = xt_low(a);
    uint64_t phase = xt_from48(xt_pack48(s->phase_hi, s->phase_lo));
    for (unsigned i = 0; i < 32; ++i) {
        const uint16_t index = (uint16_t)(xt_mid(phase) & 0x7fffu);
        phase = xt_and_mid(phase,0x7fff);
        phase = xt_add(phase, xt_from48(xt_pack48(x1, x0)));
        x0 = xt_sine(index);
        ring[i] = x0;
    }
    s->phase_hi = xt_mid(phase);
    s->phase_lo = xt_low(phase);


    {
        uint32_t damping = s->amplitude;
        for (unsigned i = 0; i < 32; ++i) {
            const uint32_t filtered = xt_mid(xt_mpy(damping, ring[i]));
            damping = xt_mid(xt_mpy(damping, s->decay));
            ring[i] = filtered;
        }
        s->amplitude = damping;
    }


    {
        uint64_t lo = xt_from24(s->dmp_a);
        uint64_t hi = xt_from24(s->dmp_b);
        const uint64_t dist_a = xt_from24(s->fold_upper);
        const uint64_t dist_b = xt_from24(s->fold_lower);
        const uint64_t step_dt = xt_from24(s->fold_step);
        for (unsigned i = 0; i < 32; ++i) {
            uint64_t b = xt_sub(0, xt_from24(ring[i]));

            if (xt_s56(b) < xt_s56(dist_a)) {

                if (!(xt_s56(b) > xt_s56(dist_b))) {
                    b = xt_add(hi, step_dt);
                    lo = dist_a;
                    hi = xt_from24(xt_acc_to_word(b));
                }
            } else {
                b = xt_sub(lo, step_dt);
                hi = dist_b;
                lo = xt_from24(xt_acc_to_word(b));
            }
            out[i] = xt_acc_to_word(b);
        }
        s->dmp_a = xt_mid(lo);
        s->dmp_b = xt_mid(hi);
    }
    s->out_prev = out[31];
}

static void xt_trx_xt_render(void *state, float *out, unsigned frames)
{
    mdkit_trx_xt *s = (mdkit_trx_xt *)state;
    while (frames) {
        if (s->pos == 0u) {
            unsigned event=xt_trx_events_boundary(&s->clock,&s->events,0);
            if(event&MDKIT_TRX_PUBLISH)xt_build_controls(s,(event&MDKIT_TRX_TRIGGER)!=0);
            if(event&MDKIT_TRX_TRIGGER)xt_apply_trigger(s);
                    s->have_block = 0;
        }
        if (!s->events.triggered) {
            for(unsigned i=0;i<32;++i)s->block[i]=0;
            s->have_block=1;
        }
        if (!s->have_block) {

            const uint32_t st = s->stage;
            if (st == 0u) {
                xt_main(s, s->block);
            } else {
                uint32_t a = st - 1u;
                s->stage = a;
                if (a == 0u)      xt_attack_window(s, s->block, 32);
                else if (a - 1u == 0u) xt_attack_window(s, s->block, 0);
                else              xt_ring32(s, s->block);
            }
            s->have_block = 1;
        }
        unsigned n = 32u - s->pos;
        if (n > frames) n = frames;
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t w = s->block[s->pos + i] & MD_MASK24;
            out[i] = (float)(int32_t)((w & 0x800000u) ? (int32_t)w - 0x1000000 : (int32_t)w) / 8388608.0f;
        }
        out += n; frames -= n; s->pos += n;
        if (s->pos >= 32u) s->pos = 0;
    }
}

static const char *const xt_trx_xt_control_names[MDKIT_TRX_XT_CONTROLS] = {
    "PTCH", "DEC", "RAMP", "RDEC", "DAMP", "DIST", "DTYP"
};

static void trx_latch(void *state)
{
  mdkit_trx_xt *s = state;
  mdkit_control_clock *c = &s->clock;
  for (unsigned i = 0; i < 8; ++i) {
    if (s->events.targets & (1u << i))
      c->target[i] = (float)s->events.queued[i];
    c->raw[i] = c->current[i] = c->pending[i] = c->target[i];
    s->events.last_raw[i] = (unsigned)c->target[i] * 128u;
  }
  s->events.targets = 0;
  c->pending_valid = 0;
  xt_build_controls(s, 0);
}
static void trx_set(void *state, unsigned i, unsigned v)
{
  xt_trx_xt_set_control(state, i, v);
  if (!((mdkit_trx_xt *)state)->clock.block)
    trx_latch(state);
}
static void trx_idle(void *state, unsigned blocks)
{
  mdkit_trx_xt *s = state;
  unsigned published = 0;
  while (blocks--)
    published |= xt_trx_events_boundary(&s->clock, &s->events, 0) & MDKIT_TRX_PUBLISH;
  if (published)
    xt_build_controls(s, 0);
}
const mdkit_voice mdkit_voice_trx_xt = {
    "TRX-XT", 18u, MDKIT_TRX_XT_CONTROLS, xt_trx_xt_control_names, sizeof(mdkit_trx_xt), xt_trx_xt_init, trx_set, xt_trx_xt_trigger, xt_trx_xt_render, mdkit_trx_xt_defaults, trx_idle, trx_latch
};
