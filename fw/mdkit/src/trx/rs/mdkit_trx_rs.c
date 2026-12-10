/* SPDX-License-Identifier: CC0-1.0
 * TRX-RS standalone synthesis voice.
 */
#include "mdkit_tables.h"
#include "mdkit_laws.h"
#include "mdkit_trx_rs.h"

/* ---- Default controls --------------------------------------------------- */
/* Active controls are in descriptor order; unused clock slots stay at 64. */
static const unsigned char mdkit_trx_rs_defaults[MDKIT_MAX_CONTROLS] = {
    64, 32, 0, 0, 0, 0, 0, 0
};
#define trx_rs_MD_MASK24 UINT32_C(0xffffff)
#define trx_rs_MD_MASK48 UINT64_C(0xffffffffffff)
#define trx_rs_MD_MASK56 UINT64_C(0xffffffffffffff)
#define trx_rs_MD_VOICE_BLOCK 32u
enum { trx_rs_MD_TRX_PUBLISH=1,trx_rs_MD_TRX_TRIGGER=2,trx_rs_MD_TRX_FIRST=4 };
static inline int64_t trx_rs_md_signed_bits(uint64_t word, unsigned bits)
{
    return (int64_t)(word << (64u - bits)) >> (64u - bits);   /* local: LOCAL_CHANGES */
}
static inline int64_t trx_rs_md_s24(uint32_t w) { return (int32_t)(w << 8) >> 8; }
static inline int64_t trx_rs_md_s56(uint64_t a) { return trx_rs_md_signed_bits(a & trx_rs_MD_MASK56, 56); }
static inline uint32_t trx_rs_md_mid(uint64_t a) { return (uint32_t)((a >> 24) & trx_rs_MD_MASK24); }
static inline uint32_t trx_rs_md_low(uint64_t a) { return (uint32_t)(a & trx_rs_MD_MASK24); }
static inline uint64_t trx_rs_md_from24(uint32_t w)
{ return ((uint64_t)(trx_rs_md_s24(w) * (INT64_C(1) << 24))) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_from48(uint64_t w)
{ return (uint64_t)trx_rs_md_signed_bits(w & trx_rs_MD_MASK48, 48) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_to48(uint64_t a)
{
    int64_t v = trx_rs_md_s56(a);
    if(v < -INT64_C(0x800000000000)) v = -INT64_C(0x800000000000);
    if(v >  INT64_C(0x7fffffffffff)) v =  INT64_C(0x7fffffffffff);
    return (uint64_t)v & trx_rs_MD_MASK48;
}
static inline uint64_t trx_rs_md_setmid(uint64_t a, uint32_t w)
{ return (a & ~(UINT64_C(0xffffff) << 24)) | ((uint64_t)(w & trx_rs_MD_MASK24) << 24); }
static inline uint64_t trx_rs_md_add(uint64_t a, uint64_t b) { return (a + b) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_sub(uint64_t a, uint64_t b) { return (a - b) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_asl(uint64_t a, unsigned n) { return (a << n) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_asr(uint64_t a, unsigned n)
{
    return (uint64_t)(trx_rs_md_s56(a) >> n) & trx_rs_MD_MASK56;   /* local: floor division (LOCAL_CHANGES) */
}
static inline uint64_t trx_rs_md_mpy(uint32_t a, uint32_t b)
{ return (uint64_t)((int64_t)(int32_t)trx_rs_md_s24(a) * (int32_t)trx_rs_md_s24(b) * 2) & trx_rs_MD_MASK56; }
static inline uint64_t trx_rs_md_mac(uint64_t acc, uint32_t x, uint32_t y)
{
    return (acc + trx_rs_md_mpy(x, y)) & trx_rs_MD_MASK56;
}
static inline uint64_t trx_rs_md_and_mid(uint64_t a, uint32_t mask)
{ return trx_rs_md_setmid(a, trx_rs_md_mid(a) & mask); }
static inline uint64_t trx_rs_md_pack48(uint32_t hi, uint32_t lo)
{ return ((uint64_t)(hi & trx_rs_MD_MASK24) << 24) | (lo & trx_rs_MD_MASK24); }
static inline uint32_t trx_rs_md_acc_to_word(uint64_t a)
{
    /* local: bits 24..55 saturated to 24 bits (one ssat; LOCAL_CHANGES) */
    const int32_t v = (int32_t)(uint32_t)(a >> 24);
#ifdef __ARM_FEATURE_SAT
    return (uint32_t)__builtin_arm_ssat(v, 24) & 0xffffffu;
#else
    return (uint32_t)(v < -0x800000 ? -0x800000 : v > 0x7fffff ? 0x7fffff : v) & 0xffffffu;
#endif
}
static inline void trx_rs_md_control_clock_seed(mdkit_control_clock *trx_rs_c, unsigned count,
                                         const unsigned char *knobs)
{
    trx_rs_c->count = count;
    for (unsigned i = 0; i < count; ++i) {
        const float v = (float)knobs[i];
        trx_rs_c->target[i] = trx_rs_c->raw[i] = trx_rs_c->current[i] = trx_rs_c->pending[i] = v;
    }
    trx_rs_c->block = 0; trx_rs_c->next_update = 0; trx_rs_c->publish_block = 0; trx_rs_c->pending_valid = 0;
}
static inline void trx_rs_md_trx_events_init(mdkit_control_clock *trx_rs_c,mdkit_trx_rs_events *e)
{

    trx_rs_md_control_clock_seed(trx_rs_c,8,mdkit_trx_rs_defaults); trx_rs_c->next_update=2;
    e->targets=e->trigger=e->triggered=0;
    for(unsigned i=0;i<8;++i){e->queued[i]=mdkit_trx_rs_defaults[i];e->last_raw[i]=(unsigned)mdkit_trx_rs_defaults[i] * 128u;}
}
static inline void trx_rs_md_trx_events_target(mdkit_trx_rs_events *e,unsigned count,unsigned i,unsigned value)
{ if(i<count){e->queued[i]=value>127?127:value;e->targets|=1u<<i;} }
static inline unsigned trx_rs_md_trx_events_boundary(mdkit_control_clock *trx_rs_c,mdkit_trx_rs_events *e,int trigger_only)
{
    unsigned result=0;
    if(trx_rs_c->pending_valid && trx_rs_c->block>=trx_rs_c->publish_block){
        for(unsigned i=0;i<8;++i)trx_rs_c->current[i]=trx_rs_c->pending[i];
        trx_rs_c->pending_valid=0;result=trx_rs_MD_TRX_PUBLISH;
    }
    if(trx_rs_c->block==trx_rs_c->next_update){
        int changed=0;
        for(unsigned i=0;i<8;++i){
            uint32_t raw=(uint32_t)(128.0f*trx_rs_c->raw[i]);
            trx_rs_c->pending[i]=trx_rs_c->raw[i];changed|=raw!=e->last_raw[i];e->last_raw[i]=raw;
            trx_rs_c->raw[i]=(float)((3*raw+128*(uint32_t)trx_rs_c->target[i])/4)/128.0f;
        }
        trx_rs_c->pending_valid=changed&&!trigger_only;trx_rs_c->publish_block=trx_rs_c->block+1;trx_rs_c->next_update+=12;
    }
    for(unsigned i=0;i<8;++i)if(e->targets&(1u<<i))trx_rs_c->target[i]=(float)e->queued[i];
    e->targets=0;
    if(e->trigger){
        for(unsigned i=0;i<8;++i)trx_rs_c->current[i]=trx_rs_c->raw[i];
        result=trx_rs_MD_TRX_PUBLISH|trx_rs_MD_TRX_TRIGGER|(e->triggered?0:trx_rs_MD_TRX_FIRST);
        e->trigger=0;e->triggered=1;
    }
    ++trx_rs_c->block;return result;
}
static uint32_t trx_rs_local_sine(unsigned index)
{
    return mdkit_sine_trx[index & 0x7fffu];   /* local: table (LOCAL_CHANGES) */
}


static inline double trx_rs_trx_model_exp(double x);
static void trx_rs_trx_rs_packet(const float k[8],uint32_t p[4]){
 unsigned r[3];for(unsigned i=0;i<3;++i)r[i]=(unsigned)(128.0f*k[i]);
 p[0]=mdkit_law_decay[220u+((160u*r[1])>>14)];
 p[1]=4096u+(r[0]>>2);
 p[2]=(8388607u-32u*r[2])&0xffffffu;
 p[3]=16u*r[2];
}



#ifndef TRX_COMPACT_MODEL_MATH
#define TRX_COMPACT_MODEL_MATH
static inline double trx_rs_trx_model_exp(double x) {
    const double ln2=0.69314718055994530942;
    int n=(int)(x/ln2+(x<0?-0.5:0.5));
    double r=x-n*ln2,term=1,sum=1;
    for(unsigned k=1;k<=18;++k) { term*=r/k;sum+=term; }
    while(n>0) {sum*=2;--n;}
    while(n<0) {sum*=0.5;++n;}
    return sum;
}
static inline double trx_rs_trx_model_cos(double x) {
    double term=1,sum=1;
    for(unsigned k=1;k<=18;++k) {term*=-x*x/((2*k-1)*(2*k));sum+=term;}
    return sum;
}
static inline long long trx_model_round(double x) {return (long long)(x+(x<0?-0.5:0.5));}
static inline uint32_t trx_rs_trx_model_word(double v) {
    if (v > 8388607.0) v = 8388607.0;
    if (v < -8388608.0) v = -8388608.0;
    return (uint32_t)(int32_t)trx_model_round(v) & 0xffffffu;
}
static inline double trx_rs_trx_model_cheb(const double *trx_rs_c,unsigned n,double x) {
    double b1=0,b2=0;
    for(unsigned k=n;k>1;--k) { double b=2*x*b1-b2+trx_rs_c[k-1]; b2=b1;b1=b; }
    return x*b1-b2+trx_rs_c[0];
}
#endif
static inline int trx_model_offset(unsigned i) { return mdkit_law_trx_offset[i]; }
static uint32_t trx_rs_trx_model_memory_calc(unsigned i) {
    if(i<256) return (uint32_t)trx_model_offset(i)&0xffffffu;
    unsigned x=i<4352?i-256:i-4352;
    double t=trx_rs_trx_model_exp(0.003372927270490704*x+(-12.768360569597025));
    return trx_rs_trx_model_word(5931641.6632877039*(i<4352?trx_rs_trx_model_cos(t):trx_rs_trx_model_exp(-t)));
}
/* local: shared table, filled at init (LOCAL_CHANGES) */
static inline uint32_t trx_rs_trx_model_memory(unsigned i) {
    return i < MDKIT_MODEL_MEMORY_SIZE ? mdkit_model_memory[i] : trx_rs_trx_model_memory_calc(i);
}


static uint32_t trx_rs_trx_filter_memory(unsigned i){return trx_rs_trx_model_memory(i);}


#include "mdkit_trx_rs_click.h"
static uint32_t trx_rs_trx_rs_attack(unsigned i){return i<768?(uint32_t)trx_rs_click[i]&0xffffffu:0;}







static void trx_rs_rs_controls(mdkit_trx_rs*s)
{uint32_t p[4];trx_rs_trx_rs_packet(s->clock.current,p);s->decay=p[0];s->pitch=p[1];s->threshold=p[2];s->bias=p[3];}
static void trx_rs_rs_init(void*state)
{mdkit_model_memory_fill(trx_rs_trx_model_memory_calc);
 mdkit_trx_rs*s=state;trx_rs_md_trx_events_init(&s->clock,&s->events);s->pos=0;
 s->amplitude=s->clip_carry=s->attack_cursor=s->phase_lo=0;s->phase_hi=0x2000;
 s->first_hi=s->first_low=s->first_delay=s->second_hi=s->second_low=s->second_delay=0;
 s->input_a=s->input_b=0;
 for(unsigned i=0;i<128;++i)s->workspace[i]=s->fraction[i]=0;
 for(unsigned i=0;i<32;++i)s->block[i]=0;
 trx_rs_rs_controls(s);
}
static void trx_rs_rs_target(void*state,unsigned i,unsigned value){trx_rs_md_trx_events_target(&((mdkit_trx_rs*)state)->events,3,i,value);}
static void trx_rs_rs_trigger(void*state){((mdkit_trx_rs*)state)->events.trigger=1;}
static void trx_rs_rs_store_long(mdkit_trx_rs*s,unsigned index,uint64_t accumulator)
{uint64_t word=trx_rs_md_to48(accumulator);s->workspace[index]=trx_rs_md_mid(word);s->fraction[index]=trx_rs_md_low(word);}
static void trx_rs_rs_filter(mdkit_trx_rs*s)
{
 uint32_t*w=s->workspace;
 uint32_t norm_index=(0x200+trx_rs_trx_filter_memory(0))&trx_rs_MD_MASK24;
 uint32_t coef_index=(0x200+trx_rs_trx_filter_memory(0x80))&trx_rs_MD_MASK24;
 uint32_t resonance=trx_rs_trx_filter_memory(0x1900+coef_index);
 uint64_t coupling=trx_rs_md_asl(trx_rs_md_mpy(resonance,trx_rs_trx_filter_memory(0x900+norm_index)),1);
 uint32_t feedback=trx_rs_md_acc_to_word(trx_rs_md_add(coupling,trx_rs_md_from24(0xc00000)));
 uint32_t square=trx_rs_md_acc_to_word(trx_rs_md_asl(trx_rs_md_sub(0,trx_rs_md_mpy(resonance,resonance)),1));
 w[66]=s->first_delay;w[67]=s->first_hi;
 w[32]=s->second_delay;w[33]=s->second_hi;
 w[94]=s->input_b;w[95]=s->input_a;
 uint64_t first=trx_rs_md_from48(trx_rs_md_pack48(s->first_hi,s->first_low));
 uint64_t second=trx_rs_md_from48(trx_rs_md_pack48(s->second_hi,s->second_low));
 first=trx_rs_md_mac(first,square,w[66]);
 first=trx_rs_md_mac(first,w[67],feedback);
 first=trx_rs_md_mac(first,w[67],feedback);
 unsigned history=67,input=95,output=33;
 uint32_t source=w[94];
 for(unsigned i=0;i<32;++i){
  first=trx_rs_md_mac(first,source,0x400000);
  first=trx_rs_md_mac(first,w[input++],0x800000);
  first=trx_rs_md_mac(first,w[input--],0x400000);
  --output;uint32_t delayed=w[output++];
  second=trx_rs_md_mac(second,square,delayed);
  uint32_t adjacent=w[output++];
  second=trx_rs_md_mac(second,feedback,adjacent);
  uint32_t first_word=trx_rs_md_mid(first);
  second=trx_rs_md_mac(second,feedback,adjacent);
  second=trx_rs_md_mac(second,first_word,0x400000);
  second=trx_rs_md_mac(second,w[history],0x800000);history=history==66?67:66;
  second=trx_rs_md_mac(second,w[history],0x400000);
  trx_rs_rs_store_long(s,history,first);history=history==66?67:66;
  first=trx_rs_md_mac(first,square,w[history]);history=history==66?67:66;
  uint32_t new_history=w[history];
  first=trx_rs_md_mac(first,new_history,feedback);
  trx_rs_rs_store_long(s,output,second);
  first=trx_rs_md_mac(first,new_history,feedback);
  source=w[input++];
 }
 s->first_hi=w[history];s->first_low=s->fraction[history];history=history==66?67:66;
 s->first_delay=w[history];
 s->second_hi=w[output];s->second_low=s->fraction[output];--output;
 s->second_delay=w[output];s->input_a=w[input];s->input_b=w[input-1];
}
static void trx_rs_rs_block(mdkit_trx_rs*s)
{
 uint32_t*w=s->workspace;
 uint64_t phase=trx_rs_md_from48(trx_rs_md_pack48(s->phase_hi,s->phase_lo));
 uint64_t increment=trx_rs_md_asr(trx_rs_md_from24(s->pitch),5);
 for(unsigned i=0;i<32;++i){phase=trx_rs_md_and_mid(phase,0x7fff);unsigned index=trx_rs_md_mid(phase);phase=trx_rs_md_add(phase,increment);w[i]=trx_rs_local_sine(index);}
 s->phase_hi=trx_rs_md_mid(phase);s->phase_lo=trx_rs_md_low(phase);
 uint64_t carry=trx_rs_md_from24(s->clip_carry);
 for(unsigned i=0;i<32;++i){
  uint64_t value=trx_rs_md_from24(w[i]);
  if(trx_rs_md_s56(value)>=trx_rs_md_s56(trx_rs_md_from24(s->threshold))){value=trx_rs_md_sub(trx_rs_md_from24(0x7eb852),carry);carry=trx_rs_md_add(carry,trx_rs_md_from24(s->bias));}
  else{
   value=trx_rs_md_sub(0,value);
   if(trx_rs_md_s56(value)>=trx_rs_md_s56(trx_rs_md_from24(s->threshold))){value=trx_rs_md_add(trx_rs_md_from24(0x8147ae),carry);carry=trx_rs_md_add(carry,trx_rs_md_from24(s->bias));}
   else{value=trx_rs_md_sub(0,value);carry=0;}
  }
  w[i]=trx_rs_md_acc_to_word(value);
 }
 s->clip_carry=trx_rs_md_acc_to_word(carry);
 for(unsigned i=0;i<32;++i)w[i]=trx_rs_md_acc_to_word(trx_rs_md_mpy(w[i],0x400000));
 unsigned attack=s->attack_cursor;
 if(attack<0x300)s->attack_cursor+=32;
 for(unsigned i=0;i<32;++i){
  uint64_t mixed=trx_rs_md_from24(w[i]);if(attack<0x300)mixed=trx_rs_md_add(mixed,trx_rs_md_from24(trx_rs_trx_rs_attack(attack+i)));
  w[96+i]=trx_rs_md_acc_to_word(trx_rs_md_mpy(s->amplitude,trx_rs_md_acc_to_word(mixed)));
  s->amplitude=trx_rs_md_acc_to_word(trx_rs_md_mpy(s->amplitude,s->decay));
 }
 trx_rs_rs_filter(s);for(unsigned i=0;i<32;++i)s->block[i]=trx_rs_md_acc_to_word(trx_rs_md_asl(trx_rs_md_from24(w[32+i]),1));
}
static void trx_rs_rs_render(void*state,float*out,unsigned frames)
{
 mdkit_trx_rs*s=state;
 while(frames){
  if(!s->pos){unsigned event=trx_rs_md_trx_events_boundary(&s->clock,&s->events,0);
   if(event&trx_rs_MD_TRX_PUBLISH)trx_rs_rs_controls(s);
   if(event&trx_rs_MD_TRX_FIRST){s->amplitude=0;s->phase_hi=0x2000;s->phase_lo=0;}
   if(event&trx_rs_MD_TRX_TRIGGER){
    s->amplitude=trx_rs_md_acc_to_word(trx_rs_md_add(trx_rs_md_from24(0x50c335),trx_rs_md_from24(s->amplitude)));
    s->attack_cursor=s->clip_carry=0;
    s->first_hi=s->first_delay=s->second_hi=s->second_delay=s->input_a=s->input_b=0;
   }
   trx_rs_rs_block(s);
  }
  unsigned n=32-s->pos;if(n>frames)n=frames;
  for(unsigned i=0;i<n;++i)out[i]=(float)trx_rs_md_s24(s->block[s->pos+i])/8388608.0f;
  out+=n;frames-=n;s->pos=(s->pos+n)&31;
 }
}
static const char*const trx_rs_names[]={"PTCH","DEC","DIST"};
static void trx_latch(void *state)
{
  mdkit_trx_rs *s = state;
  mdkit_control_clock *c = &s->clock;
  for (unsigned i = 0; i < 8; ++i) {
    if (s->events.targets & (1u << i))
      c->target[i] = (float)s->events.queued[i];
    c->raw[i] = c->current[i] = c->pending[i] = c->target[i];
    s->events.last_raw[i] = (unsigned)c->target[i] * 128u;
  }
  s->events.targets = 0;
  c->pending_valid = 0;
  trx_rs_rs_controls(s);
}
static void trx_set(void *state, unsigned i, unsigned v)
{
  trx_rs_rs_target(state, i, v);
  if (!((mdkit_trx_rs *)state)->clock.block)
    trx_latch(state);
}
static void trx_idle(void *state, unsigned blocks)
{
  mdkit_trx_rs *s = state;
  unsigned published = 0;
  while (blocks--)
    published |= trx_rs_md_trx_events_boundary(&s->clock, &s->events, 0) & trx_rs_MD_TRX_PUBLISH;
  if (published)
    trx_rs_rs_controls(s);
}
const mdkit_voice mdkit_voice_trx_rs = {
    "TRX-RS", 20, 3, trx_rs_names, sizeof(mdkit_trx_rs), trx_rs_rs_init, trx_set, trx_rs_rs_trigger, trx_rs_rs_render, mdkit_trx_rs_defaults, trx_idle, trx_latch
};
