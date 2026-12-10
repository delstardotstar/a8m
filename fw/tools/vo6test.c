/* VO-6 after a release, on the host: the voice reads the channel envelope's level (set_env), as the
 * engine hands it. A non-holding consonant re-attacks the vowel from silence, a holding one starts
 * at once (no fade, no wait), and a legato retrigger (envelope at 1) still fades and waits.
 * usage: vo6test   (exit 0: pass) */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "voices.h"

#define RATE  44100
#define CHUNK 117
#define MS    (RATE / 1000)

extern const struct pitched_voice mnmd_voice_vo_6;
static const struct pitched_voice *pv = &mnmd_voice_vo_6;
static float buf[RATE];
static unsigned char state[1 << 20] __attribute__((aligned(16)));
static int failed;
static float level;

static void setup(int cons, int vsw)
{
    int c[8] = {120, 58, vsw, 0, cons, 30, 80, 64};

    memset(state, 0, sizeof state);
    pv->v.init(state);
    for (unsigned i = 0; i < 8; i++) {
        pv->v.set_control(state, i, (unsigned)c[i]);
    }
    pv->set_pitch(state, 0);
    level = 0.0f;
}

/* The envelope as the engine runs it after a trigger: the level the voice sees is the last block's;
 * the attack (about 1 ms) takes it to `env`. */
static void play(float env, unsigned frames, float *out)
{
    for (unsigned done = 0; done < frames;) {
        unsigned n = frames - done < CHUNK ? frames - done : CHUNK;

        int32_t l = level >= 1.0f ? 0x7fffffff : (int32_t)(level * 2147483648.0f);

        pv->set_env(state, l, l);
        pv->v.render(state, out + done, n);
        level += (env - level) * 0.6f;
        done += n;
    }
}

/* A note held, then its release (the engine's exponential, to nothing). */
static void note_then_release(void)
{
    float e = 1.0f;

    pv->v.trigger(state);
    play(1.0f, 4000 * 3, buf);
    while (e > 1e-5f) {
        pv->set_env(state, (int)(e * 2147483648.0f), (int)(e * 2147483648.0f));
        pv->v.render(state, buf, CHUNK);
        e *= 0.985f;
    }
    level = 0.0f;
    play(0.0f, 4000, buf);
}

static float rms_db(const float *x, unsigned n)
{
    double s = 0;

    for (unsigned i = 0; i < n; i++) {
        s += (double)x[i] * x[i];
    }
    return 10.0f * log10f((float)(s / n) + 1e-20f);
}

/* The first 1 ms frame with the output above -50 dBFS, in ms; -1 if none. */
static int onset_ms(const float *x, unsigned ms)
{
    for (unsigned m = 0; m < ms; m++) {
        if (rms_db(x + m * MS, MS) > -50.0f) {
            return (int)m;
        }
    }
    return -1;
}

static void check(int ok, const char *what, float a, float b)
{
    printf("%-58s %8.1f %8.1f  %s\n", what, a, b, ok ? "ok" : "FAIL");
    failed |= !ok;
}

extern const struct pitched_voice mnmd_voice_sid_6581;
static unsigned char other[1 << 20] __attribute__((aligned(16)));
static float ref[4 * RATE / 10], got[4 * RATE / 10];

/* A trigger lands `at` frames into a block together with a change of control `ctl` to `to`: the
 * note must play as if the control had been set before the block. a is the change at the trigger,
 * b the same change one block earlier (VOIC 0). Returns the largest sample difference after the trigger. */
static float latched(const struct pitched_voice *d, unsigned ctl, unsigned from, unsigned to, unsigned at)
{
    static const unsigned char c[8] = {64, 120, 64, 0, 0, 30, 80, 64};
    unsigned char *st[2] = {state, other};
    float *o[2] = {ref, got};
    float worst = 0.0f;

    for (int k = 0; k < 2; k++) {
        memset(st[k], 0, 1 << 20);
        d->v.init(st[k]);
        for (unsigned i = 0; i < 8; i++) {
            d->v.set_control(st[k], i, ctl == i ? from : i == 3 && d == &mnmd_voice_sid_6581 ? 64 : c[i]);
        }
        d->set_pitch(st[k], 0);
        d->set_env(st[k], -1, -1);
        d->v.trigger(st[k]);
        d->v.render(st[k], buf, 64 * 40);
        if (k == 0) {
            d->v.set_control(st[k], ctl, to);
        }
        d->v.render(st[k], buf, at);
        if (k) {
            d->v.set_control(st[k], ctl, to);
        }
        d->v.trigger(st[k]);
        d->v.render(st[k], o[k], 4 * RATE / 10);
    }
    for (unsigned i = 0; i < 4 * RATE / 10; i++) {
        float e = fabsf(ref[i] - got[i]);
        worst = e > worst ? e : worst;
    }
    return worst;
}

static void regress_latch(void)
{
    struct { const struct pitched_voice *d; unsigned ctl, from, to; const char *what; } t[] = {
        {&mnmd_voice_vo_6, 4, 0, 10, "VO-6 CONS - to B with the trigger, every offset"},
        {&mnmd_voice_sid_6581, 2, 0, 100, "SID PWRS across 64 with the trigger, every offset"},
        {&mnmd_voice_sid_6581, 2, 100, 0, "SID PWRS back below 64 with the trigger"},
    };

    for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
        float worst = 0.0f;
        for (unsigned at = 1; at < 64; at++) {
            float w = latched(t[k].d, t[k].ctl, t[k].from, t[k].to, at);
            worst = w > worst ? w : worst;
        }
        check(worst == 0.0f, t[k].what, worst, 0);
    }
}

int main(void)
{
    float rel[10], leg[10];

    regress_latch();

    setup(0, 95);
    note_then_release();
    pv->v.trigger(state);
    play(1.0f, 100 * MS, buf);
    for (int i = 0; i < 10; i++) {
        rel[i] = rms_db(buf + i * 10 * MS, 10 * MS);
    }
    setup(0, 95);
    pv->v.trigger(state);
    play(1.0f, 3000, buf);
    pv->v.trigger(state);
    play(1.0f, 100 * MS, buf);
    for (int i = 0; i < 10; i++) {
        leg[i] = rms_db(buf + i * 10 * MS, 10 * MS);
    }
    check(rel[0] < rel[4] - 10.0f, "'-' after a release: frame 0 below frame 4 (dB)", rel[0], rel[4]);
    check(fabsf(leg[0] - leg[4]) < 3.0f, "'-' legato: frame 0 within 3 dB of frame 4", leg[0], leg[4]);

    setup(7, 95);
    note_then_release();
    pv->v.trigger(state);
    play(1.0f, 200 * MS, buf);
    int on_rel = onset_ms(buf, 200);
    setup(7, 95);
    pv->v.trigger(state);
    play(1.0f, 2 * RATE / 4, buf);
    pv->v.trigger(state);
    play(1.0f, 200 * MS, buf);
    int gap = 0, run = 0;
    for (int m = 0; m < 200; m++) {
        run = rms_db(buf + m * MS, MS) < -60.0f ? run + 1 : 0;
        gap = run > gap ? run : gap;
    }
    check(on_rel >= 0 && on_rel < 10, "B after a release: sounds within 10 ms (ms)", (float)on_rel, 0);
    check(gap >= 40, "B legato: a silent gap of at least 40 ms (ms)", (float)gap, 0);
    setup(7, 95);
    note_then_release();
    pv->v.trigger(state);
    play(1.0f, 200 * MS, buf);
    gap = run = 0;
    for (int m = 0; m < 100; m++) {
        run = rms_db(buf + m * MS, MS) < -60.0f ? run + 1 : 0;
        gap = run > gap ? run : gap;
    }
    check(gap < 20, "B after a release: no silent gap in its first 100 ms (ms)", (float)gap, 0);

    setup(7, 95);
    pv->v.trigger(state);
    play(1.0f, 2 * RATE / 4, buf);
    pv->set_env(state, 0x26666666, 0x7fffffff);
    pv->v.trigger(state);
    level = 1.0f;
    play(1.0f, 200 * MS, buf);
    gap = run = 0;
    for (int m = 0; m < 200; m++) {
        run = rms_db(buf + m * MS, MS) < -60.0f ? run + 1 : 0;
        gap = run > gap ? run : gap;
    }
    check(gap >= 12 && gap <= 20, "B over A 0.3 at the trigger: a wait of 137 x 0.3 blocks (ms)", (float)gap, 0);

    {
        static float out[3][2000];
        static const unsigned salts[3] = {0, 1, 0};
        int seeded = 0;
        for (int k = 0; k < 3; k++) {
            mdkit_noise_salt = salts[k];
            memset(state, 0, sizeof state);
            pv->v.init(state);
            if (k == 0) {
                const uint32_t *w = (const uint32_t *)state;
                for (unsigned i = 0; i + 1 < sizeof state / 4; i++) {
                    seeded |= w[i] == 10 && w[i + 1] == 1;
                }
            }
            pv->v.set_control(state, 3, 127);
            pv->set_pitch(state, 0);
            pv->v.trigger(state);
            pv->v.render(state, out[k], 2000);
        }
        mdkit_noise_salt = 0;
        check(seeded, "salt 0 seeds the noise (10, 1)", 0, 0);
        check(memcmp(out[0], out[1], sizeof out[0]) != 0, "pair salt 1 decorrelates the noise from salt 0", 0, 0);
        check(memcmp(out[0], out[2], sizeof out[0]) == 0, "salt 0 reproduces across inits", 0, 0);
    }
    puts(failed ? "FAIL vo6test" : "PASS vo6test");
    return failed;
}
