#ifndef VOICES_H_INCLUDED
#define VOICES_H_INCLUDED

#include <stdint.h>
#include "mdkit.h"
#include "preset.h"

/* Machines a channel can run: index 0 is none (the sample channel), 1..30
 * the mdkit voices (TRX, EFM, PI), 31..33 MNMD's GND, 34..43 MNMD's
 * Monomachine synths (fw/mnmd), 44..46 the DPRO wave machines (fw/mnmd/src/dpro.cpp). Ids are stored in presets: append only.
 * The largest state (PI-CC/HH/RC) is 270952 bytes. */
#define VOICE_COUNT     47
#define VOICE_STATE_MAX 272384

enum voice_family { FAM_TRX, FAM_EFM, FAM_PI, FAM_GND, FAM_MNM, FAM_WAVE, FAMILY_COUNT };

/* The button page a parameter belongs on. */
enum param_tag { TAG_PITCH, TAG_ENV, TAG_TIMBRE, TAG_MOD, TAG_LEVEL };

enum param_fmt { PF_INT, PF_CHOICE };

/* A choice param is still 0..127: the label is what the MNMD engine makes of
 * that value. q15 selects its quantiser: (v in Q31 >> 16) * n >> 15, else
 * (v in Q31 >> 24) * n >> 7, with Q31 = v * 16909320 (127 = full scale);
 * step, if set, is the engine's own table instead (of v in Q31 >> 24). */
struct param_choice {
    uint8_t n, q15;
    const char *const *labels;
    int (*step)(unsigned v);
};

struct voice_param {
    const char *name;
    int16_t min, max, def;
    uint8_t fmt, tag;
    const struct param_choice *choice;
    uint8_t src_first;          /* nonzero: picks a source channel; the index of its CH1 label (CH1..CH8 consecutive) */
};

int param_choice_index(const struct param_choice *c, int v);
/* The value at the middle of label `i`'s range. */
int param_choice_value(const struct param_choice *c, int i);

#define VF_PM_IN    1u          /* takes the channel's phase-mod input */
#define VF_LOOP     2u          /* claims LOOP MODE */
#define VF_PITCH_IN 4u          /* plays the channel's pitch itself (set_pitch); only resampled */
#define VF_GATED    8u          /* sustains while held: GATED by default */
#define VF_SOURCE_IN 16u        /* reads another channel's pitch (set_source; src_ctl picks it) */
#define VF_BUSY     32u         /* reports a hit in progress (busy): never slept meanwhile */
#define VF_ENV_IN   64u         /* reads the channel's amp envelope level (set_env) */
#define VF_WAVES    128u        /* plays the channel's wave list (set_waves) */
#define VF_ALL (VF_PM_IN | VF_LOOP | VF_PITCH_IN | VF_GATED | VF_SOURCE_IN | VF_BUSY | VF_ENV_IN | VF_WAVES)

struct voice_desc {
    const char *name;           /* also the yml Machine value */
    uint8_t family, nparams, flags;
    uint16_t worst_us;          /* per 667 us block */
    const struct voice_param *params;
    const mdkit_voice *ops;     /* init / set_control / trigger / render */
    float gain;                 /* output trim (tools/levels.sh): default settings peak at 1.0 (a
                                 * normalized sample's full scale), loudest 100 ms RMS at most
                                 * VOICE_RMS_CAP; voice_clip after it */
};

/* The VF_SOURCE_IN voice's control that picks the source channel: its index, or -1. */
static inline int voice_source_ctl(const struct voice_desc *d)
{
    for (unsigned i = 0; i < d->nparams; i++) {
        if (d->params[i].src_first) {
            return (int)i;
        }
    }
    return -1;
}

/* A VF_SOURCE_IN voice's source pitch (set_source's octaves, Q16): the channel
 * its source control (value ctl) picks, or INT32_MIN when that is OFF, OWN, the
 * voice's own channel, or a channel without a pitch (cents[ch] == INT32_MIN;
 * else its pitch in cents). The voice then plays from its own frequency. */
int32_t voice_source(const struct voice_desc *d, unsigned ctl, int out_ch, const int32_t cents[8]);

#define VOICE_RMS_CAP 0.5f

/* Soft clipper on a trimmed, level-driven machine output: x - 4/27 x^3 to
 * +-1 at 1.5, flat beyond (engine.c machine_trim). */
static inline float voice_clip(float x)
{
    float a = x < 0.0f ? -x : x;

    a = a < 1.5f ? a : 1.5f;
    a *= 1.0f - (4.0f / 27.0f) * a * a;
    return x < 0.0f ? -a : a;
}

/* VF_PITCH_IN voices' ops: the voice, then its pitch input in Q16 octaves
 * from middle C (0 = 261.63 Hz); set_source: another channel's pitch the
 * same way, INT32_MIN for none; set_env (VF_ENV_IN voices): the channel's
 * amp envelope level, Q31, as of the last block before the call (level), and
 * the level a trigger in this block leaves it at (after; = level without one). */
struct pitched_voice {
    mdkit_voice v;
    void (*set_pitch)(void *state, int32_t octaves);
    void (*set_source)(void *state, int32_t octaves);
    void (*set_env)(void *state, int32_t level, int32_t after);
};

static inline void voice_set_pitch(const struct voice_desc *d, void *state, int32_t octaves)
{
    ((const struct pitched_voice *)d->ops)->set_pitch(state, octaves);
}

static inline void voice_set_source(const struct voice_desc *d, void *state, int32_t octaves)
{
    ((const struct pitched_voice *)d->ops)->set_source(state, octaves);
}

static inline void voice_set_env(const struct voice_desc *d, void *state, int32_t level, int32_t after)
{
    ((const struct pitched_voice *)d->ops)->set_env(state, level, after);
}

/* VF_BUSY voices' ops: busy is nonzero while the voice has a hit to play
 * that may be silent so far, so the engine's silence detection leaves it awake. */
struct busy_voice {
    mdkit_voice v;
    int (*busy)(void *state);
};

static inline int voice_busy(const struct voice_desc *d, void *state)
{
    return ((const struct busy_voice *)d->ops)->busy(state);
}

/* A channel's converted waves (wavelist.c), in the format the machine reads:
 * WS_WAVE a table of WAVE_TABLES x WAVE_POINTS 12-bit values, WS_BANK `count`
 * bank slots (wavecvt.h). octave: each wave holds one cycle (user waves),
 * so the machine reads it at twice the rate; the MM's ROM waves hold two.
 * Immutable once published; the audio side keeps the pointer until the next
 * set_waves. */
enum { WS_NONE, WS_WAVE, WS_BANK };
struct bank_slot;
struct wave_set {
    uint8_t kind, count, octave;
    const int16_t *wave;
    const struct bank_slot *bank;
};

/* VF_WAVES voices' ops: a pitched voice, then its waves (0 = none: silence). */
struct wave_voice {
    struct pitched_voice p;
    void (*set_waves)(void *state, const struct wave_set *ws);
    uint8_t kind;               /* WS_WAVE or WS_BANK: the format of the waves it reads */
    void (*set_tempo)(void *state, uint32_t bpm10);   /* the Delay's tempo, tenths of BPM, every block */
};

static inline void voice_set_waves(const struct voice_desc *d, void *state, const struct wave_set *ws)
{
    ((const struct wave_voice *)d->ops)->set_waves(state, ws);
}

static inline void voice_set_tempo(const struct voice_desc *d, void *state, uint32_t bpm10)
{
    ((const struct wave_voice *)d->ops)->set_tempo(state, bpm10);
}

struct family_desc {
    const char *name;
    uint8_t count;
    const uint8_t *ids;
};

extern const struct voice_desc *const voices[VOICE_COUNT];
extern const struct family_desc families[FAMILY_COUNT];

/* Fills the machines' shared tables (SID MIX); once at boot, before any render. */
void mnmd_tables_init(void);

/* Absent PlayMode: stock's GATED on sample channels and sustaining
 * machines, 1-SHOT on the others. */
#define PLAY_DEFAULT(machine) \
    ((machine) && !(voices[machine]->flags & VF_GATED) ? PLAY_ONESHOT : PLAY_GATED)

#endif
