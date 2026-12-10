/* Host test of the zone list operations (ops.c) under each RANGE, and the
 * RANGE a file loads with. usage: zonetest [MZ_STOCK_DIR] */
#include "ops.h"
#include "preset.h"
#include "voices.h"
#include "yml.h"
#include "zsel.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

static int failures;
#define CHECK(c, ...) \
    do { if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct yml_keep *KEEP;

static void fill(struct sampler_cfg *s, int range, int n)
{
    struct zone_cfg z;

    sampler_defaults(s);
    s->range = (uint8_t)range;
    zone_defaults(&z);
    for (int k = 0; k < n; k++) {
        z.smp = (uint16_t)(k + 1);
        zones_append(s, &z);
    }
}

static int minv_is(const struct sampler_cfg *s, int n, const int *want)
{
    for (int k = 0; k < n; k++) {
        if (s->zone[k].minv != want[k]) return 0;
    }
    return 1;
}

static const char *dump(const struct sampler_cfg *s)
{
    static char b[128];
    int o = 0;

    for (int k = 0; k < zones_count(s); k++) o += snprintf(b + o, sizeof(b) - (size_t)o, "%d ", s->zone[k].minv);
    return b;
}

static void test_ops(void)
{
    static struct sampler_cfg s;
    static const int pm4[] = { 250, 0, -250, -500 }, f4[] = { 375, 250, 125, -500 };
    static const int pm5[] = { 300, 100, -100, -300, -500 }, pm2[] = { 0, -500 }, pm1[] = { -500 };
    struct zone_cfg z;

    zone_defaults(&z);
    z.smp = 9;
    fill(&s, ZR_PM5, 4);
    CHECK(minv_is(&s, 4, pm4), "PM5 x4: %s", dump(&s));
    zones_append(&s, &z);
    CHECK(zones_count(&s) == 5 && minv_is(&s, 5, pm5), "PM5 append: %s", dump(&s));
    zones_delete(&s, 1);
    CHECK(zones_count(&s) == 4 && minv_is(&s, 4, pm4), "PM5 delete: %s", dump(&s));
    zones_insert(&s, 2);
    CHECK(zones_count(&s) == 5 && minv_is(&s, 5, pm5) && s.zone[2].smp == s.zone[3].smp, "PM5 insert: %s", dump(&s));
    fill(&s, ZR_PM5, 2);
    CHECK(minv_is(&s, 2, pm2), "PM5 x2: %s", dump(&s));
    fill(&s, ZR_PM5, 1);
    CHECK(minv_is(&s, 1, pm1), "PM5 x1: %s", dump(&s));
    fill(&s, ZR_0_5, 4);
    CHECK(minv_is(&s, 4, f4), "0-5V x4: %s", dump(&s));
    zones_append(&s, &z);
    CHECK(zones_count(&s) == 5 && s.zone[0].minv == 400 && s.zone[3].minv == 100 && s.zone[4].minv == -500, "0-5V x5: %s", dump(&s));
    fill(&s, ZR_PM5, 8);
    CHECK(zones_count(&s) == 8 && s.zone[0].minv == 375 && s.zone[6].minv == -375 && s.zone[7].minv == -500, "PM5 x8: %s", dump(&s));
    CHECK(zones_append(&s, &z) < 0, "full");

    /* SPLIT: today's halving of the bottom, the gap's upper half on insert. */
    fill(&s, ZR_SPLIT, 4);
    CHECK(s.zone[0].minv == 0 && s.zone[1].minv == -250 && s.zone[2].minv == -375 && s.zone[3].minv == -500,
          "SPLIT x4: %s", dump(&s));
    zones_delete(&s, 1);
    CHECK(s.zone[0].minv == 0 && s.zone[1].minv == -375 && s.zone[2].minv == -500, "SPLIT delete: %s", dump(&s));
    zones_insert(&s, 1);
    CHECK(zones_count(&s) == 4 && s.zone[1].minv == -187 && s.zone[2].minv == -375, "SPLIT insert: %s", dump(&s));
}

static const char *plain(unsigned smp)
{
    return smp ? "a.wav" : 0;
}

/* A file's STEP AUTO loads as the LINEAR step it computed: RANGE span / zones. */
static int auto_wrap(int x, int lo, int hi)
{
    int span = hi - lo, m = (x - lo) % span;

    return lo + (m < 0 ? m + span : m);
}

static void test_step(void)
{
    static struct preset p, q;
    static char out[1 << 16], src[1 << 16];
    static const struct {
        int range, n, minv[8], step;
    } t[] = {
        { ZR_PM5, 4, { 0 }, 250 },
        { ZR_0_5, 4, { 0 }, 125 },
        { ZR_PM5, 3, { 0 }, 333 },
        { ZR_PM5, 8, { 0 }, 125 },
        { ZR_PM5, 1, { 0 }, 1000 },
        { ZR_SPLIT, 4, { 300, 250, -200, -500 }, 250 },
        { ZR_SPLIT, 4, { 200, 100, -100, -300 }, 200 },
    };
    const char *head = "  Channel 1 :\n";

    yml_sample_name = plain;
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        struct sampler_cfg *s;
        struct zone_cfg z;
        int16_t minv[ZONES];
        int w, lo, hi, n = t[i].n, zv, k = 0, zone, step;
        char *at, want[24];

        preset_init(&p);
        s = &p.ch[0].s;
        s->range = (uint8_t)t[i].range;
        s->zones_rt = ZSEL_ADVANCE;
        zone_defaults(&z);
        preset_zone_set_source(&z, 1);
        for (int j = 0; j < n; j++) zones_append(s, &z);
        if (t[i].range == ZR_SPLIT) {
            for (int j = 0; j < n; j++) s->zone[j].minv = (int16_t)t[i].minv[j];
        }
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        CHECK(w > 0 && !strstr(out, "MZoneStep"), "step case %u: INDEX writes no MZoneStep", i);
        out[w > 0 ? w : 0] = 0;
        at = strstr(out, head);
        CHECK(at != 0, "step case %u: channel 1 header", i);
        if (!at) continue;
        at += strlen(head);
        snprintf(src, sizeof(src), "%.*sMZoneStep : AUTO\n%s", (int)(at - out), out, at);
        yml_keep_init(KEEP, YML_KEEP_FULL);
        CHECK(yml_parse(src, strlen(src), &q, KEEP) == YML_OK, "step case %u: parse", i);
        s = &q.ch[0].s;
        CHECK(zones_count(s) == n, "step case %u: %d zones", i, zones_count(s));
        CHECK(s->stepm == ZS_VOLT && s->step == t[i].step, "step case %u: AUTO loads as LINEAR %d (got %d, mode %d)", i,
              t[i].step, s->step, s->stepm);
        w = yml_write(&q, KEEP, 1, out, sizeof(out));
        out[w > 0 ? w : 0] = 0;
        snprintf(want, sizeof(want), "MZoneStep : +%d.%02d", t[i].step / 100, t[i].step % 100);
        CHECK(w > 0 && strstr(out, want) && !strstr(out, "AUTO"), "step case %u: re-save writes %s", i, want);

        for (int j = 0; j < n; j++) minv[j] = s->zone[j].minv;
        zsel_span(minv, n, s->range, &lo, &hi);
        step = s->step;
        zv = zsel_advance(minv, n, lo, hi, s->stepm, step, 0, 0, (uint8_t *)&k, &zone);
        for (int j = 1; j <= 3 * n; j++) {
            int old = auto_wrap(zsel_centre(minv, n, 0, lo, hi) - (2 * (j % n) * (hi - lo) + n) / (2 * n), lo, hi), d;

            zv = zsel_advance(minv, n, lo, hi, s->stepm, step, zv, 1, (uint8_t *)&k, &zone);
            d = zv - old;
            d = d < 0 ? -d : d;
            if ((hi - lo) % n == 0) {
                CHECK(d == 0, "step case %u: LINEAR %d vs AUTO at %d: %d vs %d", i, step, j, zv, old);
            } else {
                CHECK(d <= j, "step case %u: LINEAR vs AUTO drift at %d: %d vs %d", i, j, zv, old);
            }
        }
    }
    yml_sample_name = 0;
}

/* LINEAR's AMOUNT: -10.00 .. +10.00, never 0. */
static void test_dial(void)
{
    int stops = 0;

    for (int v = -1000; v <= 1000; v++) {
        int r = zsel_amount(v > 0 ? 1 : -1, v);

        CHECK(r != 0, "amount %d is never 0", v);
        CHECK(v == 0 || r == v, "amount %d reads back %d", v, r);
        stops += v != 0;
    }
    CHECK(stops == 2000, "amount: 2000 stops, no 0");
    CHECK(zsel_amount(1, 0) == -1 && zsel_amount(-1, 0) == 1, "stepping onto 0 skips to the other side");
    CHECK(zsel_amount(0, 0) == 1, "a loaded AUTO (0) reads +0.01");
    CHECK(zsel_amount(5, 1500) == 1000 && zsel_amount(5, -1500) == -1000, "amount clamps at +-10.00");
}

/* A Stereo/Right channel's gate or button triggers its master once. */
static void test_right_merge(void)
{
    const int8_t master[4] = { -1, 0, -1, 2 };
    uint8_t rising, at[4], ui, listens = 0x05;
    uint32_t held[4];

    memset(at, 0, sizeof(at));
    memset(held, 0, sizeof(held));
    rising = 1u << 1; at[1] = 7; ui = 0;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(rising == 1 && at[0] == 7 && ui == 0, "right's gate rises the master (%x, frame %d)", rising, at[0]);

    rising = 3; at[0] = 9; at[1] = 4;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(rising == 1 && at[0] == 4, "both gates on one block are one trigger, the earlier frame (%x, %d)", rising, at[0]);

    rising = 3; at[0] = 2; at[1] = 6;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(rising == 1 && at[0] == 2, "the master's earlier frame stays (%d)", at[0]);

    rising = 0; ui = 1u << 1;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(ui == 1 && rising == 0, "right's button is the master's (%x)", ui);

    held[0] = 0; held[1] = 0xf0;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(held[0] == 0xf0, "right's held gate holds the master's");

    rising = 1u << 3; ui = 0;
    zsel_right_merge(master, 4, 0x01, &rising, at, held, &ui);
    CHECK(rising == 0 && ui == 1u << 2, "a right under a non-listening channel is a manual trigger (%x %x)", rising, ui);

    rising = 1u << 2; ui = 0;
    zsel_right_merge(master, 4, listens, &rising, at, held, &ui);
    CHECK(rising == 1u << 2 && ui == 0, "a master's own gate is untouched");
}

/* BAL_10V is PM5 over the zones, BAL_5V 0-5V, the keyboard modes SPLIT (ui.c
 * balance()); the file keeps RANGE as MZoneRange. */
static void test_balance(void)
{
    static struct preset p;
    static char out[1 << 16];
    struct zone_cfg z;
    int w;

    preset_init(&p);
    fill(&p.ch[0].s, ZR_PM5, 4);
    zone_defaults(&z);
    z.smp = 1;
    p.ch[0].s.range = ZR_PM5;
    zones_spread(&p.ch[0].s);
    zones_append(&p.ch[0].s, &z);
    CHECK(zones_count(&p.ch[0].s) == 5 && p.ch[0].s.zone[0].minv == 300 && p.ch[0].s.zone[4].minv == -500,
          "BAL_10V then ++: %s", dump(&p.ch[0].s));
    yml_sample_name = plain;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "MZoneRange : 0"), "MZoneRange 0 after BAL_10V");
    p.ch[0].s.range = ZR_SPLIT;
    p.ch[0].s.zone[0].minv = 300;
    p.ch[0].s.zone[1].minv = 100;
    p.ch[0].s.zone[2].minv = -100;
    p.ch[0].s.zone[3].minv = -300;
    zones_append(&p.ch[0].s, &z);
    CHECK(zones_count(&p.ch[0].s) == 6 && p.ch[0].s.zone[4].minv == -400 && p.ch[0].s.zone[5].minv == -500,
          "keyboard balance then ++ halves the bottom: %s", dump(&p.ch[0].s));
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && !strstr(out, "MZone"), "no MZone key after a keyboard balance");
    yml_sample_name = 0;
}

static void test_load(const char *dir)
{
    int files = 0;

    if (!dir) {
        printf("  (no MZ STOCK dir: load test skipped)\n");
        return;
    }
    for (int n = 1; n <= 8; n++) {
        char path[1024];
        FILE *f;
        static char buf[1 << 17];
        static struct preset p;
        size_t len;

        snprintf(path, sizeof(path), "%s/prst%03d.yml", dir, n);
        f = fopen(path, "rb");
        if (!f) continue;
        len = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        yml_keep_init(KEEP, YML_KEEP_FULL);
        CHECK(yml_parse(buf, len, &p, KEEP) == YML_OK, "%s: parse", path);
        for (int c = 0; c < CHANNELS; c++) {
            int zones = 0;

            if (c && p.ch[c].mode == MODE_STEREO) {
                CHECK(p.ch[c].s.range == p.ch[c - 1].s.range, "%s ch %d: right takes its master's range", path, c + 1);
                continue;
            }
            for (int z = 0; z < ZONES; z++) zones |= KEEP->zmap[c][z] != 0 || p.ch[c].s.zone[z].machine;
            CHECK(p.ch[c].s.range == (zones ? ZR_SPLIT : ZR_PM5), "%s ch %d: range %d (zones %d)", path, c + 1,
                  p.ch[c].s.range, zones);
        }
        files++;
    }
    printf("  %d MZ STOCK files\n", files);
}


static const int16_t EVEN4[4] = { 250, 0, -250, -500 }, Z05[4] = { 375, 250, 125, -500 }, BAL3[3] = { 167, -167, -500 },
                     HALF[4] = { 0, -250, -375, -500 }, TWO[2] = { 0, -200 };

static void span(const int16_t *m, int n, int range, int *lo, int *hi)
{
    zsel_span(m, n, range, lo, hi);
}

static void test_sel(void)
{
    int lo, hi, zone;
    uint8_t k;

    span(HALF, 4, ZR_SPLIT, &lo, &hi);
    CHECK(lo == -500 && hi == 500, "SPLIT halved %d..%d", lo, hi);
    span(TWO, 2, ZR_SPLIT, &lo, &hi);
    CHECK(lo == -200 && hi == 500, "SPLIT two %d..%d", lo, hi);
    span(Z05, 4, ZR_0_5, &lo, &hi);
    CHECK(lo == 0 && hi == 500, "0-5 %d..%d", lo, hi);
    span(EVEN4, 4, ZR_PM5, &lo, &hi);
    CHECK(lo == -500 && hi == 500, "PM5 %d..%d", lo, hi);
    {
        static const int want[4] = { 375, 125, -125, -375 }, w05[4] = { 437, 312, 187, 62 };
        for (int z = 0; z < 4; z++) {
            span(EVEN4, 4, ZR_PM5, &lo, &hi);
            CHECK(zsel_centre(EVEN4, 4, z, lo, hi) == want[z], "centre %d", z);
            span(Z05, 4, ZR_0_5, &lo, &hi);
            CHECK(zsel_centre(Z05, 4, z, lo, hi) == w05[z], "0-5 centre %d = %d", z, zsel_centre(Z05, 4, z, lo, hi));
        }
    }
    /* STEP ZONE: 0,1,2,3,0 from unset on both layouts */
    for (int l = 0; l < 2; l++) {
        const int16_t *m = l ? HALF : EVEN4;
        int zv = 0, set = 0;

        span(m, 4, ZR_SPLIT, &lo, &hi);
        k = 0;
        for (int i = 0; i < 5; i++) {
            zv = zsel_advance(m, 4, lo, hi, ZS_ZONE, 0, zv, set, &k, &zone);
            set = 1;
            CHECK(zone == i % 4, "ZONE step %d layout %d: %d", i, l, zone);
            CHECK(zv == zsel_centre(m, 4, i % 4, lo, hi), "ZONE zv");
        }
    }
    {
        static const int want[5] = { 0, 1, 2, 3, 0 }, wh[5] = { 0, 0, 1, 3, 0 };
        for (int l = 0; l < 2; l++) {
            const int16_t *m = l ? HALF : EVEN4;
            int zv = 0, set = 0;

            span(m, 4, ZR_SPLIT, &lo, &hi);
            k = 0;
            for (int i = 0; i < 5; i++) {
                zv = zsel_advance(m, 4, lo, hi, ZS_VOLT, (hi - lo) / 4, zv, set, &k, &zone);
                set = 1;
                int z = zsel_zone(m, 4, zv);
                CHECK(z == (l ? wh[i] : want[i]), "LINEAR span/n step %d layout %d: zone %d (zv %d)", i, l, z, zv);
            }
        }
    }
    {
        int zv = 0, steps[3] = { 50, -100, 750 };

        span(Z05, 4, ZR_0_5, &lo, &hi);
        for (int si = 0; si < 3; si++) {
            k = 0;
            zv = zsel_advance(Z05, 4, lo, hi, ZS_VOLT, steps[si], 0, 0, &k, &zone);
            CHECK(zone == -1 && zv == 437, "volts unset: zv %d", zv);
            int prev = zv;
            for (int i = 0; i < 20; i++) {
                zv = zsel_advance(Z05, 4, lo, hi, ZS_VOLT, steps[si], zv, 1, &k, &zone);
                CHECK(zv >= lo && zv < hi, "volts %d wrap %d", steps[si], zv);
                int d = ((prev - steps[si] - zv) % 500 + 500) % 500;
                CHECK(d == 0, "volts %d: %d -> %d", steps[si], prev, zv);
                prev = zv;
            }
        }
    }
    /* RANDOM BY ZONE = (rng >> 16) % n, the same generator order */
    for (int l = 0; l < 4; l++) {
        const int16_t *m = l == 0 ? EVEN4 : l == 1 ? Z05 : l == 2 ? BAL3 : HALF;
        int n = l == 2 ? 3 : 4, rg = l == 1 ? ZR_0_5 : ZR_SPLIT;
        uint32_t a = 22222, b = 22222;

        span(m, n, rg, &lo, &hi);
        for (int i = 0; i < 1000; i++) {
            a = a * 1664525u + 1013904223u;
            int zv = zsel_random(&b, m, n, lo, hi, ZB_ZONE, &zone);
            CHECK(a == b && zone == (int)((a >> 16) % (uint32_t)n) && zv == zsel_centre(m, n, zone, lo, hi),
                  "random layout %d draw %d", l, i);
        }
    }
    {
        uint32_t g = 12345;
        long cnt[4] = { 0 };
        long in05 = 0;

        span(HALF, 4, ZR_SPLIT, &lo, &hi);
        for (int i = 0; i < 1000000; i++) {
            int zv = zsel_random(&g, HALF, 4, lo, hi, ZB_VOLT, &zone);
            CHECK(zone == -1 && zv >= lo && zv < hi, "volt draw %d", zv);
            cnt[zsel_zone(HALF, 4, zv)]++;
        }
        static const double w[4] = { 50.0, 25.0, 12.5, 12.5 };
        for (int z = 0; z < 4; z++) {
            double pc = (double)cnt[z] / 10000.0;
            CHECK(pc > w[z] - 1.0 && pc < w[z] + 1.0, "BY VOLT zone %d: %.2f %%", z, pc);
        }
        span(Z05, 4, ZR_0_5, &lo, &hi);
        for (int i = 0; i < 1000000; i++) {
            int zv = zsel_random(&g, Z05, 4, lo, hi, ZB_VOLT, &zone);
            in05 += zv >= 0 && zv < 500;
        }
        CHECK(in05 == 1000000, "0-5 volt draws in range: %ld", in05);
    }
}

/* Stock's dead band: a zone holds until the CV is ZSEL_BAND mV past its
 * boundary, either way; noise inside the band never flips the pick. */
static void test_hold(void)
{
    for (int b = 0; b < 3; b++) {
        int B = EVEN4[b] * 10, cur = b, flips = 0;

        for (int i = 0; i < 1000; i++) {
            int mmv = B + (i * 7 % 15) - 7 - (i & 1) * 3, z = zsel_zone_from(EVEN4, 4, mmv, cur);

            flips += z != cur;
            cur = z;
        }
        CHECK(flips == 0 && cur == b, "boundary %d: %d flips, zone %d", B, flips, cur);
        CHECK(zsel_zone_from(EVEN4, 4, B - ZSEL_BAND + 1, b) == b, "falling holds %d", B - ZSEL_BAND + 1);
        CHECK(zsel_zone_from(EVEN4, 4, B - ZSEL_BAND, b) == b + 1, "falling switches at %d", B - ZSEL_BAND);
        CHECK(zsel_zone_from(EVEN4, 4, B + ZSEL_BAND - 1, b + 1) == b + 1, "rising holds %d", B + ZSEL_BAND - 1);
        CHECK(zsel_zone_from(EVEN4, 4, B + ZSEL_BAND, b + 1) == b, "rising switches at %d", B + ZSEL_BAND);
        CHECK(zsel_zone_from(EVEN4, 4, B - 6, -1) == b + 1 && zsel_zone_from(EVEN4, 4, B - 4, -1) == b, "no zone: plain %d", B);
    }
    CHECK(zsel_mv100(-5) == -1 && zsel_mv100(-4) == 0 && zsel_mv100(4) == 0 && zsel_mv100(5) == 1 && zsel_mv100(-16) == -2,
          "mV rounds to 1/100 V away from zero");
    for (int mmv = -5000; mmv <= 5000; mmv++) {
        for (int c = -1; c < 4; c++) {
            int z = zsel_zone_from(EVEN4, 4, mmv, c);

            CHECK(c < 0 ? z == zsel_zone(EVEN4, 4, zsel_mv100(mmv)) : z == c || z == zsel_zone(EVEN4, 4, zsel_mv100(mmv)),
                  "mV %d cur %d -> %d", mmv, c, z);
        }
    }
    {
        static const int16_t EMPTY[3] = { 100, 100, -500 };

        CHECK(zsel_zone_from(EMPTY, 3, 990, 1) == 2 && zsel_zone_from(EMPTY, 3, 1000, 1) == 0, "empty zone is never held");
    }
}

static void test_pair(void)
{
    static const int16_t LIST2[3] = { 400, -100, -500 };
    struct { const int16_t *m; int n, range; } L[3] = { { EVEN4, 4, ZR_PM5 }, { HALF, 4, ZR_SPLIT }, { LIST2, 3, ZR_PM5 } };

    for (int l = 0; l < 3; l++) {
        for (int width = 0; width <= 100; width += 20) {
            int lo, hi, za, zb, pza = -1, pzb = -1;
            float t, pga = -1, pgb = -1;

            span(L[l].m, L[l].n, L[l].range, &lo, &hi);
            for (int mv = hi; mv >= lo; mv--) {
                int cnt = zsel_pair(L[l].m, L[l].n, lo, hi, mv, width, &za, &zb, &t);
                float tt = cnt == 1 ? 0.0f : t, ga, gb;

                if (cnt == 1) {
                    ga = 1.0f;
                    gb = 0.0f;
                    zb = -1;
                } else {
                    ga = sqrtf(1.0f - tt);
                    gb = sqrtf(tt);
                }
                CHECK(fabsf(ga * ga + gb * gb - 1.0f) < 1e-6f, "power %d", mv);
                if (pza >= 0 && width > 0) {
                    float pw[8] = { 0 }, cw[8] = { 0 };

                    pw[pza] += pga;
                    if (pzb >= 0) pw[pzb] += pgb;
                    cw[za] += ga;
                    if (zb >= 0) cw[zb] += gb;
                    for (int z = 0; z < 8; z++) {
                        /* sqrt's slope is unbounded at t = 0: the step that leaves 0 is the one exception */
                        float lim = (pw[z] < 1e-6f || cw[z] < 1e-6f) ? 0.5f : 0.05f;
                        CHECK(fabsf(pw[z] - cw[z]) < (width == 100 && l < 2 ? lim : 0.5f), "list %d width %d mv %d: zone %d gain jump %.3f", l,
                              width, mv, z, fabsf(pw[z] - cw[z]));
                    }
                }
                pza = za; pzb = zb; pga = ga; pgb = gb;
            }
        }
    }
    /* even list, width 100: 0 / 0.5 / 1 at centres and boundary */
    {
        int lo, hi, za, zb;
        float t;

        span(EVEN4, 4, ZR_PM5, &lo, &hi);
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 375, 100, &za, &zb, &t) == 1 && za == 0, "centre 1");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 250, 100, &za, &zb, &t) == 2 && za == 0 && zb == 1 && fabsf(t - 0.5f) < 1e-6f,
              "boundary t %f", t);
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 125, 100, &za, &zb, &t) == 1 && za == 1, "centre 2");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 300, 100, &za, &zb, &t) == 2 && fabsf(t - 0.3f) < 1e-6f, "t at 300 %f", t);
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 300, 0, &za, &zb, &t) == 1 && za == 0, "width 0 one zone");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 400, 100, &za, &zb, &t) == 1 && za == 0, "above top centre");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, -450, 100, &za, &zb, &t) == 1 && za == 3, "below lowest centre");
        /* width 60: pure outside 60 % of each half-gap (half-gap 125: 75) */
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 250 + 76, 60, &za, &zb, &t) == 1 && za == 0, "w60 pure above");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 250 + 74, 60, &za, &zb, &t) == 2, "w60 blend above");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 250 - 76, 60, &za, &zb, &t) == 1 && za == 1, "w60 pure below");
        CHECK(zsel_pair(EVEN4, 4, lo, hi, 250 - 74, 60, &za, &zb, &t) == 2, "w60 blend below");
    }
    /* a zone clamped to zero width is never blended */
    {
        static const int16_t LOW0[4] = { 250, -100, -300, -500 }, TOP5[3] = { 500, 0, -500 };
        int lo, hi, za, zb;
        float t;

        zsel_span(LOW0, 4, ZR_0_5, &lo, &hi);
        for (int mv = 0; mv <= 130; mv += 10) {
            CHECK(zsel_pair(LOW0, 4, lo, hi, mv, 100, &za, &zb, &t) == (mv >= 130 ? 2 : 1) && (mv >= 130 || za == 1),
                  "0-5V zero-width zones at %d: %d %d", mv, za, zb);
        }
        zsel_span(TOP5, 3, ZR_PM5, &lo, &hi);
        for (int mv = 400; mv < 500; mv += 25) {
            CHECK(zsel_pair(TOP5, 3, lo, hi, mv, 100, &za, &zb, &t) == 1 && za == 1, "+5V zero-width zone at %d", mv);
        }
    }
}

static void test_steal(void)
{
    struct steal_cand c[8];
    int n;

#define C(i, ch_, z_, rel, nw, b, pk) c[i] = (struct steal_cand){ ch_, z_, rel, nw, b, pk }
    CHECK(zsel_steal(c, 0) == -1, "no candidates");
    C(0, 0, 0, 0, 1, 10, 0.9f);
    C(1, 1, 0, 0, 1, 11, 0.1f);
    CHECK(zsel_steal(c, 2) == -1, "only newest notes");
    C(2, 0, 1, 0, 0, 5, 0.5f);
    C(3, 1, 2, 0, 0, 6, 0.2f);
    CHECK(zsel_steal(c, 4) == 3, "quietest non-newest");
    C(4, 2, 0, 1, 0, 9, 0.9f);
    CHECK(zsel_steal(c, 5) == 4, "releasing before quiet");
    C(5, 3, 0, 1, 0, 4, 0.9f);
    CHECK(zsel_steal(c, 6) == 5, "oldest releasing first");
    C(6, 3, 1, 1, 1, 1, 0.0f);
    CHECK(zsel_steal(c, 7) == 5, "releasing newest never picked");
    C(7, 1, 3, 1, 0, 4, 0.3f);
    CHECK(zsel_steal(c, 8) == 7, "releasing tie: lower channel");
    c[7].ch = 3;
    c[7].z = 0;
    c[5].z = 2;
    CHECK(zsel_steal(c, 8) == 7, "releasing tie: lower zone");
    C(0, 5, 3, 0, 0, 1, 0.25f);
    C(1, 2, 4, 0, 0, 2, 0.25f);
    C(2, 2, 1, 0, 0, 3, 0.25f);
    C(3, 6, 0, 0, 1, 4, 0.0f);
    CHECK(zsel_steal(c, 4) == 2, "quiet tie: lower channel, then zone");
    C(0, 0, 0, 1, 0, 0xfffffff0u, 0.5f);
    C(1, 0, 1, 1, 0, 5, 0.5f);
    CHECK(zsel_steal(c, 2) == 0, "oldest across a block-count wrap");
    n = 0;
    CHECK(zsel_steal(c, n) == -1, "empty again");
#undef C
}

static void test_cands(void)
{
    struct steal_cand c[8];
    struct steal_inst in[8];
    int n;

#define I(i, ch_, z_, sd, rel, fd, b, pk) in[i] = (struct steal_inst){ ch_, z_, sd, rel, fd, b, pk }
    I(0, 0, 0, 0, 0, 0, 100, 0.5f);
    I(1, 0, 1, 0, 0, 0, 100, 0.5f);
    I(2, 0, 2, 0, 0, 0, 50, 0.5f);
    n = zsel_cands(in, 3, c);
    CHECK(n == 3 && c[0].newest && c[1].newest && !c[2].newest, "XFADE pair is one note");
    CHECK(zsel_steal(c, n) == 2, "older note stolen");
    CHECK(zsel_steal(c, 2) == -1, "XFADE pair alone: nothing to steal");

    I(0, 0, 3, 0, 0, 0, 200, 0.5f);
    I(1, 0, 3, 1, 0, 0, 100, 0.25f);
    I(2, 0, 1, 0, 0, 0, 100, 0.5f);
    I(3, 0, 1, 1, 0, 0, 200, 0.25f);
    I(4, 0, 2, 0, 0, 0, 50, 0.1f);
    n = zsel_cands(in, 5, c);
    CHECK(n == 3, "pair is one candidate (%d)", n);
    CHECK(c[0].newest && c[1].newest && !c[2].newest, "newest on either side");
    CHECK(c[0].peak == 0.5f && c[0].born == 200, "pair peak and born");
    CHECK(zsel_steal(c, n) == 2, "Stereo/Right: master's newest never stolen");

    I(0, 1, 0, 0, 0, 0, 10, 0.5f);
    I(1, 1, 0, 1, 1, 0, 10, 0.5f);
    I(2, 1, 1, 0, 0, 0, 5, 0.5f);
    I(3, 1, 1, 1, 0, 1, 5, 0.5f);
    n = zsel_cands(in, 4, c);
    CHECK(n == 1 && c[0].z == 0 && c[0].releasing && c[0].newest, "release on either side; fade on either side excludes");
#undef I
}

static void test_range(void)
{
    static struct sampler_cfg s;
    struct zones_stash k = { { 0 }, 0, 0, 0 };
    const int16_t hand[4] = { 120, -80, -330, -500 };

    memset(&s, 0, sizeof s);
    for (int z = 0; z < 4; z++) {
        zone_defaults(&s.zone[z]);
        s.zone[z].smp = (uint16_t)(z + 1);
        s.zone[z].minv = hand[z];
    }
    s.range = ZR_SPLIT;
    zones_set_range(&s, ZR_PM5, &k);
    CHECK(s.zone[0].minv == 250 && s.zone[1].minv == 0, "range: +-5V spread");
    zones_set_range(&s, ZR_0_5, &k);
    CHECK(s.zone[0].minv == 375 && s.zone[2].minv == 125, "range: 0-5V spread");
    zones_set_range(&s, ZR_PM5, &k);
    zones_set_range(&s, ZR_SPLIT, &k);
    CHECK(s.range == ZR_SPLIT && s.zone[0].minv == 120 && s.zone[1].minv == -80 && s.zone[2].minv == -330 &&
              s.zone[3].minv == -500,
          "range: back on SPLIT restores the hand layout");

    zones_set_range(&s, ZR_PM5, &k);
    s.zone[1].minv = 7;
    zones_set_range(&s, ZR_SPLIT, &k);
    CHECK(s.zone[0].minv == 0 && s.zone[1].minv == -250 && s.zone[2].minv == -375 && s.zone[3].minv == -500,
          "range: an edited list gets the halved layout (%d %d %d)", s.zone[0].minv, s.zone[1].minv, s.zone[2].minv);

    zones_set_range(&s, ZR_0_5, &k);
    s.zone[2].smp = 9;
    zones_set_range(&s, ZR_SPLIT, &k);
    CHECK(s.zone[0].minv == 0 && s.zone[2].minv == -375, "range: a source change drops the stash");

    zones_set_range(&s, ZR_PM5, &k);
    zones_delete(&s, 3);
    zones_set_range(&s, ZR_SPLIT, &k);
    CHECK(zones_count(&s) == 3 && s.zone[0].minv == 0 && s.zone[1].minv == -250 && s.zone[2].minv == -500,
          "range: a delete drops the stash");
}

static struct zone_cfg src_zone(int smp, int machine)
{
    struct zone_cfg z;

    zone_defaults(&z);
    z.smp = (uint16_t)smp;
    z.machine = (uint8_t)machine;
    if (machine) {
        z.ctrl[0] = 40;
        z.mod[0].src = 2;
        z.mod[0].amt = 50;
    }
    return z;
}

/* master: sources[k] (smp > 0 sample, < 0 machine id); right: copies of the first rn */
static void pair_lists(struct sampler_cfg *m, struct sampler_cfg *r, const int *src, int n, int rn, unsigned st)
{
    sampler_defaults(m);
    sampler_defaults(r);
    m->range = r->range = ZR_PM5;
    for (int k = 0; k < n; k++) {
        struct zone_cfg z = src_zone(src[k] > 0 ? src[k] : 0, src[k] < 0 ? -src[k] : 0);

        zones_append(m, &z);
    }
    for (int k = 0; k < rn; k++) {
        struct zone_cfg z;

        zone_follow(&z, &m->zone[k], (int)(st >> k & 1));
        zones_append(r, &z);
    }
    zones_minv_sync(m, r);
}

/* A Stereo/Right channel's own copy of the boundaries: it stores the master's
 * zones, an edit makes its boundary its own, and the master's value resets it. */
static void test_bounds(void)
{
    static struct sampler_cfg m, r;
    static struct preset p, q;
    static char out[1 << 16];
    static const int four[] = { -1, -2, -3, -4 };
    int16_t mv[ZONES], rv[ZONES];
    int w;

    pair_lists(&m, &r, four, 4, 2, 0);
    CHECK(zones_bounds(&m, &r) == m.zone && !zones_bound_own(&m, &r, 0), "bounds: a short right follows the master");
    r.zone[0].minv = 77;
    CHECK(zones_bounds(&m, &r) == m.zone && !zones_bound_own(&m, &r, 0), "bounds: stored fewer zones than the master: not its own");

    pair_lists(&m, &r, four, 4, 4, 0);
    CHECK(zones_bounds(&m, &r) == m.zone, "bounds: a mirrored right follows the master");
    for (int z = 0; z < 4; z++) CHECK(!zones_bound_own(&m, &r, z), "bounds: mirrored %d", z);

    {
        int16_t was[ZONES];
        int range = m.range;

        for (int z = 0; z < 4; z++) was[z] = m.zone[z].minv;
        r.zone[1].minv = 120;
        CHECK(zones_bound_own(&m, &r, 1) && !zones_bound_own(&m, &r, 0) && !zones_bound_own(&m, &r, 2),
              "bounds: editing boundary 1 makes only it the right's own");
        CHECK(zones_bounds(&m, &r) == r.zone, "bounds: the right plays its own list");
        for (int z = 0; z < 4; z++) CHECK(m.zone[z].minv == was[z], "bounds: master boundary %d untouched", z);
        CHECK(m.range == range, "bounds: master RANGE untouched");
        for (int z = 0; z < 4; z++) { mv[z] = m.zone[z].minv; rv[z] = r.zone[z].minv; }
        CHECK(zsel_zone(mv, 4, 100) == 1 && zsel_zone(rv, 4, 100) == 2, "bounds: 1.00 V picks zone 2 on the master, 3 on the right");
        CHECK(zsel_zone(mv, 4, 150) == 1 && zsel_zone(rv, 4, 150) == 1, "bounds: above both boundaries the picks agree");
        CHECK(zsel_zone(mv, 4, -100) == 2 && zsel_zone(rv, 4, -100) == 2, "bounds: elsewhere the picks agree");
        CHECK(zsel_zone(mv, 4, 60) == 1 && zsel_zone(rv, 4, 60) == 2, "bounds: the right's selection follows its own boundary");

        r.zone[1].minv = m.zone[1].minv;
        CHECK(!zones_bound_own(&m, &r, 1) && zones_bounds(&m, &r) == m.zone, "bounds: reset to the master's mirrors again");
    }

    pair_lists(&m, &r, four, 4, 4, 0);
    r.zone[2].minv = -300;
    zones_minv_fill(&m, &r, 3);
    CHECK(r.zone[2].minv == -300, "bounds: filling from 3 leaves boundary 2");
    zones_minv_fill(&m, &r, 0);
    CHECK(r.zone[2].minv == m.zone[2].minv, "bounds: filling from 0 takes the master's");

    pair_lists(&m, &r, four, 4, 4, 0);
    zones_append(&r, &r.zone[3]);
    CHECK(zones_bounds(&m, &r) == r.zone, "bounds: a right with more zones plays its own list");

    /* Saved and reloaded: the right's own boundary stays its own. */
    preset_init(&p);
    p.ch[1].mode = MODE_STEREO;
    for (int k = 0; k < 4; k++) {
        struct zone_cfg z;

        zone_defaults(&z);
        preset_zone_set_source(&z, 1);
        zones_append(&p.ch[0].s, &z);
    }
    p.ch[0].s.range = p.ch[1].s.range = ZR_SPLIT;
    for (int k = 0; k < 4; k++) zone_follow(&p.ch[1].s.zone[k], &p.ch[0].s.zone[k], 0);
    zones_minv_sync(&p.ch[0].s, &p.ch[1].s);
    p.ch[1].s.zone[1].minv = 120;
    CHECK(zones_bound_own(&p.ch[0].s, &p.ch[1].s, 1), "bounds file: own before saving");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "bounds file: write");
    yml_keep_init(KEEP, YML_KEEP_FULL);
    CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK, "bounds file: parse");
    CHECK(zones_count(&q.ch[1].s) == 4 && zones_bound_own(&q.ch[0].s, &q.ch[1].s, 1) && q.ch[1].s.zone[1].minv == 120 &&
          !zones_bound_own(&q.ch[0].s, &q.ch[1].s, 0) && zones_bounds(&q.ch[0].s, &q.ch[1].s) == q.ch[1].s.zone,
          "bounds file: the right's own boundary comes back (%d zones, minv %d)", zones_count(&q.ch[1].s), q.ch[1].s.zone[1].minv);
    CHECK(q.ch[0].s.zone[1].minv == p.ch[0].s.zone[1].minv, "bounds file: master boundary unchanged");
}

static void test_mirror(void)
{
    static struct sampler_cfg m, r;
    struct zone_cfg a = src_zone(0, 7), b;

    zone_follow(&b, &a, 0);
    CHECK(zone_mirrors(&b, &a, 0), "mirrors: a copy");
    b.minv = 123;
    b.pitch = 50;
    b.level = -20;
    b.start = 9;
    CHECK(zone_mirrors(&b, &a, 0), "mirrors: minv, pitch, level, points do not count");
    b.ctrl[3] = 1;
    CHECK(!zone_mirrors(&b, &a, 0), "mirrors: ctrl");
    zone_follow(&b, &a, 0);
    b.mod[2].amt = 4;
    CHECK(!zone_mirrors(&b, &a, 0), "mirrors: mod");
    zone_follow(&b, &a, 0);
    b.beats = 4;
    CHECK(!zone_mirrors(&b, &a, 0), "mirrors: beats");
    a = src_zone(3, 0);
    zone_follow(&b, &a, 1);
    CHECK(zone_mirrors(&b, &a, 1) && b.side == 1 && !zone_mirrors(&b, &a, 0), "mirrors: stereo side");
    b.machine = 2;
    CHECK(!zone_mirrors(&b, &a, 1), "mirrors: machine");

    {
        /* AC3: stereo master [S], right [S-R]; master "++" TRX-BD gives right [S-R, TRX-BD copy] */
        static const int one[] = { 1 };
        struct zone_cfg bd = src_zone(0, 9);
        int n = zones_count(&m);

        pair_lists(&m, &r, one, 1, 1, 1u);
        CHECK(zone_mirrors(&r.zone[0], &m.zone[0], 1), "ac3: [S] mirrored");
        n = zones_count(&m);
        zones_append(&m, &bd);
        CHECK(zones_sr_follow(&m, &r, 1, 0, n, 1u), "ac3: ++ followed");
        CHECK(zones_count(&r) == 2 && r.zone[0].side == 1 && r.zone[1].machine == 9 && r.zone[1].ctrl[0] == 40 &&
              r.zone[1].mod[0].src == 2, "ac3: right [S-R, TRX-BD]");
        CHECK(r.zone[0].minv == m.zone[0].minv && r.zone[1].minv == -500 && zone_mirrors(&r.zone[0], &m.zone[0], 1) &&
              zone_mirrors(&r.zone[1], &m.zone[1], 0), "ac3: minvs and mirrored state");
    }
    {
        /* "++" with the right holding fewer zones: past-end, nothing stored; mono does not fill, stereo does */
        static const int three[] = { 1, -4, 2 };
        struct zone_cfg x = src_zone(5, 0);
        int n;

        pair_lists(&m, &r, three, 3, 1, 0);
        n = zones_count(&m);
        zones_append(&m, &x);
        CHECK(!zones_sr_follow(&m, &r, 3, 0, n, 0) && zones_count(&r) == 1, "plus: past-end mono stores nothing");
        CHECK(zones_sr_follow(&m, &r, 3, 0, n, 1u << 3) && zones_count(&r) == 4 && r.zone[1].machine == 4 &&
              r.zone[2].smp == 2 && r.zone[3].smp == 5 && r.zone[3].side == 1, "plus: stereo fills then appends");
        CHECK(zone_mirrors(&r.zone[1], &m.zone[1], 0) && r.zone[2].minv == m.zone[2].minv, "plus: filled zones mirror");
    }
    {
        /* master [S, TRX-SD], right [copy, PI-HH own]: a mono pick leaves it, a stereo pick claims it */
        static const int two[] = { 1, -3 };
        struct zone_cfg was, sine = src_zone(0, 6), own = src_zone(0, 8);

        pair_lists(&m, &r, two, 2, 2, 0);
        r.zone[1] = own;
        r.zone[1].minv = -500;
        was = m.zone[1];
        m.zone[1] = sine;
        CHECK(!zone_mirrors(&r.zone[1], &was, 0), "ac10: own zone");
        CHECK(!zones_sr_follow(&m, &r, 1, 0, 2, 0) && r.zone[1].machine == 8, "ac10: mono pick leaves own zone");
        CHECK(zones_sr_follow(&m, &r, 1, 0, 2, 1u << 1) && r.zone[1].machine == 6, "ac10: stereo pick claims it");
        pair_lists(&m, &r, two, 2, 2, 0);
        was = m.zone[1];
        m.zone[1] = sine;
        CHECK(zone_mirrors(&r.zone[1], &was, 0) && zones_sr_follow(&m, &r, 1, 1, 2, 0) && r.zone[1].machine == 6,
              "ac10: mirrored zone follows");
        m.zone[0].minv = 100;
        zones_minv_sync(&m, &r);
        CHECK(r.zone[0].minv == 100 && zone_mirrors(&r.zone[1], &sine, 0), "ac10: minv keeps it mirrored");
    }
    {
        /* right longer than the master: the right's zone n stays own; the closing -5.00 is not copied up */
        static const int one[] = { 1 };
        struct zone_cfg x = src_zone(0, 5), own = src_zone(0, 8);
        int n;

        pair_lists(&m, &r, one, 1, 1, 0);
        zones_append(&r, &own);
        zones_minv_sync(&m, &r);
        CHECK(zones_count(&r) == 2 && r.zone[0].minv == 0, "longer: the master's closing -5.00 stays off zone 0");
        n = zones_count(&m);
        zones_append(&m, &x);
        CHECK(!zones_sr_follow(&m, &r, 1, 0, n, 0) && r.zone[1].machine == 8 && zones_count(&r) == 2,
              "longer: right zone n stays own on ++");
        CHECK(r.zone[0].minv == m.zone[0].minv, "longer: zone 0 minv follows once the master has a zone after it");
    }
    {
        /* fill and "- -" */
        static const int three[] = { 1, 2, 3 }, two[] = { 1, 2 };
        struct zone_cfg own = src_zone(0, 8);

        pair_lists(&m, &r, three, 3, 0, 0);
        zones_fill(&m, &r, 2, 0);
        CHECK(zones_count(&r) == 2 && zone_mirrors(&r.zone[0], &m.zone[0], 0) && zone_mirrors(&r.zone[1], &m.zone[1], 0),
              "fill: two copies");
        zones_fill(&m, &r, 9, 0);
        CHECK(zones_count(&r) == 3, "fill: capped at the master's count");
        pair_lists(&m, &r, two, 2, 2, 0);
        r.zone[0] = own;
        zones_append(&r, &own);
        r.zone[2].minv = -500;
        r.zone[1].minv = 100;
        CHECK(zones_count(&r) == 3, "unown: own list [A, A, A]");
        r.zone[1].smp = 2;
        r.zone[1].machine = 0;
        zones_unown(&m, &r, 0, 0);
        CHECK(zones_count(&r) == 3 && zone_mirrors(&r.zone[0], &m.zone[0], 0) && r.zone[1].smp == 2 &&
              r.zone[2].machine == 8, "unown: row 1 mirrors the master's zone 1 in place, the rest stays");
        zones_unown(&m, &r, 2, 0);
        CHECK(zones_count(&r) == 2 && zone_mirrors(&r.zone[1], &m.zone[1], 0), "unown: beyond the master it is deleted");
        zones_unown(&m, &r, 0, 0);
        CHECK(zones_count(&r) == 2, "unown: a mirrored zone stays");
    }
}

static const char *wname(unsigned smp)
{
    static const char *const n[] = { "s1.wav", "s2.wav", "w1.wav", "w2.wav" };

    return smp >= 1 && smp <= 4 ? n[smp - 1] : 0;
}

static int voice_id(const char *name)
{
    for (int i = 1; i < VOICE_COUNT; i++) {
        if (voices[i] && !strcmp(voices[i]->name, name)) return i;
    }
    return 0;
}

/* A channel's Waves list next to its zones: sample and WAVE machine zones, a Stereo/Right pair. */
static void test_waves(void)
{
    static struct preset p, q;
    static struct yml_waves wv;
    static char out[1 << 16], out2[1 << 16];
    int dw = voice_id("DP-WAVE"), dd = voice_id("DP-DDRW"), w, w2;
    struct zone_cfg z;

    CHECK(dw && dd, "waves: DP voices present");
    preset_init(&p);
    zone_defaults(&z);
    z.smp = 1;
    zones_append(&p.ch[0].s, &z);
    zone_defaults(&z);
    preset_zone_set_source(&z, dw);
    zones_append(&p.ch[0].s, &z);
    zone_defaults(&z);
    preset_zone_set_source(&z, dd);
    zones_append(&p.ch[0].s, &z);
    p.ch[0].nwave_files = 2;
    p.ch[0].wave_files[0] = 3;
    p.ch[0].wave_files[1] = 4;
    p.ch[1].mode = MODE_STEREO;
    p.ch[2].nwave_files = 1;
    p.ch[2].wave_files[0] = 4;
    preset_set_machine(&p.ch[2], dd);
    yml_sample_name = wname;
    yml_keep_init(KEEP, YML_KEEP_FULL);
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "    Waves : w1.wav, w2.wav\n") && strstr(out, "MZone2Source : DP-WAVE") &&
          strstr(out, "MZone3Source : DP-DDRW") && strstr(out, "    Waves : w2.wav\n"), "waves: zones and Waves written");
    CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK, "waves: parse");
    CHECK(yml_parse_waves(out, (size_t)w, &wv) == 3 && wv.count[0] == 2 && !strcmp(wv.name[0][1], "w2.wav") &&
          wv.count[2] == 1 && !wv.count[1], "waves: lists read back");
    CHECK(q.ch[0].s.zone[1].machine == dw && q.ch[0].s.zone[2].machine == dd && q.ch[2].s.zone[0].machine == dd,
          "waves: machine zones read back");
    for (int c = 0; c < CHANNELS; c++) {
        q.ch[c].nwave_files = p.ch[c].nwave_files;
        memcpy(q.ch[c].wave_files, p.ch[c].wave_files, sizeof(q.ch[c].wave_files));
        for (int k = 0; k < ZONES; k++) q.ch[c].s.zone[k].smp = p.ch[c].s.zone[k].smp;
    }
    w2 = yml_write(&q, KEEP, 1, out2, sizeof(out2));
    CHECK(w2 == w && !memcmp(out, out2, (size_t)w), "waves: round trip");
    yml_sample_name = 0;
}

int main(int argc, char **argv)
{
    KEEP = malloc(YML_KEEP_SIZE(YML_KEEP_FULL));
    yml_keep_init(KEEP, YML_KEEP_FULL);
    printf("== zone list operations\n");
    test_ops();
    printf("== STEP\n");
    test_step();
    test_dial();
    test_right_merge();
    printf("== balance\n");
    test_balance();
    printf("== zone selection math\n");
    test_sel();
    test_hold();
    test_pair();
    printf("== guard steal order\n");
    test_steal();
    test_cands();
    printf("== Stereo/Right mirroring\n");
    test_mirror();
    printf("== Stereo/Right boundaries\n");
    test_bounds();
    printf("== RANGE stash\n");
    test_range();
    printf("== Waves with zones\n");
    test_waves();
    printf("== RANGE on load\n");
    test_load(argc > 1 ? argv[1] : 0);
    printf(failures ? "FAILED (%d failures)\n" : "PASS (%d failures)\n", failures);
    return failures != 0;
}
