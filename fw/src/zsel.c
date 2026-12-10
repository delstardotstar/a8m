#include "zsel.h"

#include "preset.h"

static int clampv(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int top_of(const int16_t *minv, int z, int lo, int hi)
{
    return z ? clampv(minv[z - 1], lo, hi) : hi;
}

static int floor_of(const int16_t *minv, int n, int z, int lo, int hi)
{
    return z < n - 1 ? clampv(minv[z], lo, hi) : lo;
}

void zsel_span(const int16_t *minv, int n, int range, int *lo, int *hi)
{
    *hi = 500;
    *lo = range == ZR_PM5 ? -500 : range == ZR_0_5 ? 0 : n > 0 ? clampv(minv[n - 1], -500, 499) : -500;
}

int zsel_zone(const int16_t *minv, int n, int mv)
{
    for (int z = 0; z < n - 1; z++) {
        if (mv >= minv[z]) {
            return z;
        }
    }
    return n > 0 ? n - 1 : 0;
}

int zsel_mv100(int mmv)
{
    return mmv < 0 ? -((5 - mmv) / 10) : (mmv + 5) / 10;
}

int zsel_zone_from(const int16_t *minv, int n, int mmv, int cur)
{
    if (cur >= 0 && cur < n && (!cur || minv[cur] < minv[cur - 1])) {
        int below = cur < n - 1 && mmv <= minv[cur] * 10 - ZSEL_BAND, above = cur && mmv >= minv[cur - 1] * 10 + ZSEL_BAND;

        if (!below && !above) {
            return cur;
        }
    }
    return zsel_zone(minv, n, zsel_mv100(mmv));
}

int zsel_centre(const int16_t *minv, int n, int z, int lo, int hi)
{
    return (top_of(minv, z, lo, hi) + floor_of(minv, n, z, lo, hi)) / 2;
}

static int wrap(int x, int lo, int hi)
{
    int span = hi - lo, m = (x - lo) % span;

    return lo + (m < 0 ? m + span : m);
}

int zsel_advance(const int16_t *minv, int n, int lo, int hi, int stepm, int step, int zv, int set, uint8_t *k,
                 int *zone)
{
    if (!set) {
        *k = 0;
        *zone = stepm == ZS_ZONE ? 0 : -1;
        return zsel_centre(minv, n, 0, lo, hi);
    }
    if (stepm == ZS_ZONE) {
        *k = (uint8_t)((*k + 1) % n);
        *zone = *k;
        return zsel_centre(minv, n, *k, lo, hi);
    }
    *zone = -1;
    return wrap(zv - step, lo, hi);
}

int zsel_amount(int prev, int v)
{
    if (v > ZSEL_AMOUNT_MAX) {
        v = ZSEL_AMOUNT_MAX;
    } else if (v < -ZSEL_AMOUNT_MAX) {
        v = -ZSEL_AMOUNT_MAX;
    }
    if (v == 0) {
        v = prev > 0 ? -1 : 1;
        if (prev == 0) {
            v = 1;
        }
    }
    return v;
}

int zsel_random(uint32_t *shared, const int16_t *minv, int n, int lo, int hi, int by, int *zone)
{
    *shared = *shared * 1664525u + 1013904223u;
    if (by == ZB_VOLT) {
        *zone = -1;
        return lo + (int)((*shared >> 8) % (uint32_t)(hi - lo));
    }
    *zone = (int)((*shared >> 16) % (uint32_t)n);
    return zsel_centre(minv, n, *zone, lo, hi);
}

int zsel_pair(const int16_t *minv, int n, int lo, int hi, int mv, int width, int *za, int *zb, float *t)
{
    int i = 0;

    *zb = -1;
    *t = 0.0f;
    mv = clampv(mv, lo, hi);
    if (n < 2 || width <= 0) {
        *za = zsel_zone(minv, n, mv);
        return 1;
    }
    if (mv >= zsel_centre(minv, n, 0, lo, hi)) {
        *za = 0;
        return 1;
    }
    while (i < n - 1 && mv < zsel_centre(minv, n, i + 1, lo, hi)) {
        i++;
    }
    if (i >= n - 1) {
        *za = n - 1;
        return 1;
    }
    if (top_of(minv, i, lo, hi) <= floor_of(minv, n, i, lo, hi)) {
        *za = i + 1;
        return 1;
    }
    if (top_of(minv, i + 1, lo, hi) <= floor_of(minv, n, i + 1, lo, hi)) {
        *za = i;
        return 1;
    }
    int cu = zsel_centre(minv, n, i, lo, hi), cl = zsel_centre(minv, n, i + 1, lo, hi);
    int b = clampv(floor_of(minv, n, i, lo, hi), cl, cu);
    float w1 = (float)(cu - b) * (float)width * 0.01f, w2 = (float)(b - cl) * (float)width * 0.01f, x = (float)mv;
    float tt;

    if (x >= (float)b + w1) {
        tt = 0.0f;
    } else if (x >= (float)b) {
        tt = 0.5f * ((float)b + w1 - x) / w1;
    } else if (x > (float)b - w2) {
        tt = 0.5f + 0.5f * ((float)b - x) / w2;
    } else {
        tt = 1.0f;
    }
    if (tt <= 0.0f) {
        *za = i;
        return 1;
    }
    if (tt >= 1.0f) {
        *za = i + 1;
        return 1;
    }
    *za = i;
    *zb = i + 1;
    *t = tt;
    return 2;
}

int zsel_cands(const struct steal_inst *in, int n, struct steal_cand *out)
{
    int k = 0;

    for (int i = 0; i < n; i++) {
        int seen = 0, fading = 0;
        struct steal_cand c = { in[i].ch, in[i].z, 0, 0, in[i].born, 0.0f };
        uint32_t nb = in[i].born;

        for (int j = 0; j < n; j++) {
            if (in[j].ch != in[i].ch) {
                continue;
            }
            if ((int32_t)(in[j].born - nb) > 0) {
                nb = in[j].born;
            }
            if (in[j].z != in[i].z) {
                continue;
            }
            if (j < i) {
                seen = 1;
            }
            fading |= in[j].fading;
            c.releasing |= in[j].releasing;
            c.peak = in[j].peak > c.peak ? in[j].peak : c.peak;
            if ((int32_t)(in[j].born - c.born) > 0) {
                c.born = in[j].born;
            }
        }
        if (seen || fading) {
            continue;
        }
        for (int j = 0; j < n; j++) {
            if (in[j].ch == c.ch && in[j].z == c.z && in[j].born == nb) {
                c.newest = 1;
            }
        }
        out[k++] = c;
    }
    return k;
}

int zsel_steal(const struct steal_cand *c, int n)
{
    int best = -1;

    for (int i = 0; i < n; i++) {
        int d;

        if (c[i].newest) {
            continue;
        }
        if (best < 0) {
            best = i;
            continue;
        }
        if (c[i].releasing != c[best].releasing) {
            d = c[i].releasing ? -1 : 1;
        } else if (c[i].releasing) {
            int32_t age = (int32_t)(c[i].born - c[best].born);

            d = age < 0 ? -1 : age > 0 ? 1 : 0;
        } else {
            d = c[i].peak < c[best].peak ? -1 : c[i].peak > c[best].peak ? 1 : 0;
        }
        if (!d) {
            d = c[i].ch != c[best].ch ? c[i].ch - c[best].ch : c[i].z - c[best].z;
        }
        if (d < 0) {
            best = i;
        }
    }
    return best;
}

void zsel_right_merge(const int8_t *master, unsigned n, uint8_t listens, uint8_t *rising, uint8_t *rise_at,
                      uint32_t *held, uint8_t *ui)
{
    for (unsigned r = 0; r < n; r++) {
        unsigned m;
        uint8_t rb = (uint8_t)(1u << r);

        if (master[r] < 0) {
            continue;
        }
        m = (unsigned)master[r];
        held[m] |= held[r];
        if (*ui & rb) {
            *ui = (uint8_t)((*ui & ~rb) | (1u << m));
        }
        if (!(*rising & rb)) {
            continue;
        }
        *rising &= (uint8_t)~rb;
        if (listens >> m & 1) {
            if (*rising >> m & 1) {
                rise_at[m] = rise_at[r] < rise_at[m] ? rise_at[r] : rise_at[m];
            } else {
                rise_at[m] = rise_at[r];
                *rising |= (uint8_t)(1u << m);
            }
        } else {
            *ui |= (uint8_t)(1u << m);
        }
    }
}
