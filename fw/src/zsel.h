#ifndef ZSEL_H_INCLUDED
#define ZSEL_H_INCLUDED

#include <stdint.h>

/*
 * Zone selection math (pure; host-tested by tools/zonetest.sh). Voltages are
 * in 0.01 V; minv[z] is zone z's MinVoltage, zone 0 the highest. Every zone's
 * top and floor are clamped into the RANGE span [lo, hi); the last zone
 * reaches down to lo.
 */

/* The span of RANGE (ZR_*): +-5 V, 0..5 V, or SPLIT: the last zone's
 * MinVoltage up to +5 V. */
void zsel_span(const int16_t *minv, int n, int range, int *lo, int *hi);
/* The zone mv falls in (stock: the first from the top whose MinVoltage it reaches). */
int zsel_zone(const int16_t *minv, int n, int mv);
/* mV (1/1000 V) rounded to the 1/100 V MinVoltage unit, half away from zero. */
int zsel_mv100(int mmv);
/* Stock's switching: the zone cur (-1: none yet) holds until the CV (mmv, in
 * mV) is ZSEL_BAND past one of its boundaries, so a CV resting on a boundary
 * does not flip the pick; the span between the two switch points is stock's
 * dead band. Leaving cur, or with no cur, it is zsel_zone of the CV. */
#define ZSEL_BAND 21
int zsel_zone_from(const int16_t *minv, int n, int mmv, int cur);
/* Zone z's centre. */
int zsel_centre(const int16_t *minv, int n, int z, int lo, int hi);
/* ADVANCE (STEP ZS_*): the next virtual voltage from zv. *zone is the zone
 * to play (STEP ZONE) or -1 (the zone follows the voltage). !set: zone 1's
 * centre. */
int zsel_advance(const int16_t *minv, int n, int lo, int hi, int stepm, int step, int zv, int set, uint8_t *k,
                 int *zone);
/* LINEAR's AMOUNT in 0.01 V: -1000 .. 1000 without 0. A 0 (or a stepped-onto
 * 0 from prev) goes to the other side of 0; prev 0 (a loaded AUTO) reads +1. */
#define ZSEL_AMOUNT_MAX 1000
int zsel_amount(int prev, int v);
/* A Stereo/Right channel r (master[r] = its master, else -1) triggers its master
 * instead: bit r of *rising and of *ui moves to the master's bit (one trigger
 * when both rise; the earlier frame in rise_at) and r's held frames join the
 * master's. listens: channels whose own gate fires (Masters); another master
 * takes the right's gate as a manual trigger (*ui). */
void zsel_right_merge(const int8_t *master, unsigned n, uint8_t listens, uint8_t *rising, uint8_t *rise_at,
                      uint32_t *held, uint8_t *ui);
/* RANDOM (BY ZB_*): one draw from the shared generator. *zone as above. */
int zsel_random(uint32_t *shared, const int16_t *minv, int n, int lo, int hi, int by, int *zone);
/* XFADE: the pair of zones bracketing mv and the weight t of the lower one
 * (zb) with width (0..100) % of each half-gap blended. Returns 2, or 1 with
 * *zb = -1 and t = 0 when the voltage sits in one zone's pure part. */
int zsel_pair(const int16_t *minv, int n, int lo, int hi, int mv, int width, int *za, int *zb, float *t);

/* A sounding instance the guard may steal. */
struct steal_cand {
    int8_t ch, z;
    uint8_t releasing;          /* in its release (or a sample tail) */
    uint8_t newest;             /* its channel's newest note */
    uint32_t born;              /* block of its trigger (compared wrap-safe) */
    float peak;
};
/* One sounding instance: side 0 is the channel, 1 its Stereo/Right pair. */
struct steal_inst {
    int8_t ch, z;
    uint8_t side;
    uint8_t releasing;
    uint8_t fading;
    uint32_t born;
    float peak;
};
/* Groups instances into candidates, one per (ch, z): releasing if either side
 * releases, the louder peak, the later born, none while either side fades. A
 * candidate is newest when either side holds its channel's latest born.
 * Returns the count. */
int zsel_cands(const struct steal_inst *in, int n, struct steal_cand *out);

/* Which candidate to steal: a releasing one, oldest first; else the quietest.
 * A channel's newest note is never picked. Ties: lower channel, then zone.
 * -1: none. */
int zsel_steal(const struct steal_cand *c, int n);

#endif
