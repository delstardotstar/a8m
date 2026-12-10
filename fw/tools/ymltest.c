/*
 * Host test for src/yml.c; built and run by tools/ymltest.sh.
 * usage: ymltest PRSDIR YMLFILE...
 *   1. each YMLFILE (and a CRLF copy, and a generated full 8x8 stock preset):
 *      parse, write, parse again; semantic compare of the stock file with
 *      what we wrote
 *   2. each PRSDIR/P*.PRS and random presets: struct -> yml -> struct equal
 *   3. truncated, bit-flipped and random inputs, tiny output buffers
 *   4. zone sample names (yml_samples) and WAV headers (src/wav.c)
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "preset.h"
#include "eq.h"
#include "grains.h"
#include "r70.h"
#include "r80.h"
#include "timelock.h"
#include "voices.h"
#include "wavecvt.h"
#include "wav.h"
#include "ops.h"
#include "rec.h"
#include "yml.h"

static int failures;

#define CHECK(c, ...) \
    do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct { struct yml_keep k; uint8_t pool[YML_KEEP_FULL]; } kbuf;
#define KEEP (&kbuf.k)

static void kinit(void)
{
    yml_keep_init(KEEP, YML_KEEP_FULL);
}

/* ---- semantic normalisation (independent of yml.c) ---- */

#define MAXL 4096

static int cmpl(const void *a, const void *b) { return strcmp(a, b); }

/* A legacy `Machine :` file is rewritten as machine zones: compare everything but those keys. */
static int skip_machine;

static int norm(const char *buf, size_t len, char out[][160])
{
    int n = 0;
    char sec[16] = "P";
    size_t pos = 0;

    while (pos < len) {
        char ln[400];
        size_t e = pos, m;
        char *p, *q;

        while (e < len && buf[e] != '\n') e++;
        m = e - pos < sizeof(ln) - 1 ? e - pos : sizeof(ln) - 1;
        memcpy(ln, buf + pos, m);
        ln[m] = 0;
        pos = e + 1;
        p = ln;
        while (*p == ' ' || *p == '\t') p++;
        q = p + strlen(p);
        while (q > p && (q[-1] == ' ' || q[-1] == '\r' || q[-1] == '\t')) *--q = 0;
        if (!*p) continue;
        {
            int num;
            char w[16];
            if (sscanf(p, "%15[A-Za-z] %d :", w, &num) == 2 && p[strlen(p) - 1] == ':') {
                if (!strcasecmp(w, "preset")) strcpy(sec, "P");
                else if (!strcasecmp(w, "channel")) {
                    snprintf(sec, sizeof(sec), "C%d", num);
                } else {
                    char c[8];
                    strncpy(c, sec, sizeof(c)); c[7] = 0;
                    if (strchr(c, 'Z')) *strchr(c, 'Z') = 0;
                    snprintf(sec, sizeof(sec), "%sZ%d", c, num);
                }
                if (strcasecmp(w, "preset")) {
                    snprintf(out[n++], 160, "%s|@", sec);
                } else {
                    snprintf(out[n++], 160, "P|@");
                }
                continue;
            }
        }
        {
            char key[40], val[160], norm[160];
            char *c = strchr(p, ':');
            int i;
            char *tok, *save = 0;
            if (!c) { snprintf(out[n++], 160, "%s|?%s", sec, p); continue; }
            snprintf(key, sizeof(key), "%.*s", (int)(c - p), p);
            for (q = key + strlen(key); q > key && q[-1] == ' '; ) *--q = 0;
            for (i = 0; key[i]; i++) if (key[i] >= 'A' && key[i] <= 'Z') key[i] += 32;
            c++;
            while (*c == ' ') c++;
            snprintf(val, sizeof(val), "%s", c);
            norm[0] = 0;
            for (tok = strtok_r(val, " \t", &save); tok; tok = strtok_r(0, " \t", &save)) {
                char *end;
                double d = strtod(tok, &end);
                char t[64];
                if (*end == 0 && end != tok) snprintf(t, sizeof(t), "#%ld", lround(d * 10000));
                else snprintf(t, sizeof(t), "%s", tok);
                if (norm[0]) strcat(norm, " ");
                strncat(norm, t, sizeof(norm) - strlen(norm) - 1);
            }
            if (skip_machine && (!strncmp(key, "machine", 7) || !strncmp(key, "mzone", 5))) continue;
            if (!strcmp(key, "zonescv") && strchr(norm, ' ')) *strchr(norm, ' ') = 0;
            {
                static const struct { const char *k; const char *v; } def[] = {
                    { "pitch", "#0" }, { "level", "#0" }, { "pan", "#0" }, { "bits", "#320000" },
                    { "mixlevel", "#0" }, { "channelmode", "#0" }, { "data2ascv", "off" },
                    { "attack", "#0" }, { "release", "#1000" }, { "attackfromcurrent", "#0" },
                    { "aliasing", "#0" }, { "playmode", "#0" }, { "pmsource", "#0" }, { "pmindex", "#0" },
                    { "loopmode", "#0" }, { "looplengthisend", "#0" }, { "reverse", "#0" },
                    { "linamisextenv", "#0" }, { "splicesmoothing", "#0" }, { "zonesrt", "#0" },
                    { "mixmodisfader", "#0" }, { "samplestart", "#0" }, { "sampleend", "#21474836470000" },
                    { "loopstart", "#0" }, { "looplength", "#21474836470000" }, { "pitchoffset", "#0" },
                    { "leveloffset", "#0" }, { "minvoltage", "#0" }, { "side", "#0" },
                };
                int skip = 0;
                for (i = 0; i < (int)(sizeof(def) / sizeof(def[0])); i++) {
                    if (!strcmp(key, def[i].k) && !strcasecmp(norm, def[i].v)) skip = 1;
                }
                if (strstr(key, "machine") == key && !strcmp(key, "machine") && !strcasecmp(norm, "off")) skip = 1;
                if (!skip) snprintf(out[n++], 160, "%s|%s|%s", sec, key, norm);
            }
        }
    }
    qsort(out, (size_t)n, 160, cmpl);
    return n;
}

static int compare(const char *name, const char *a, size_t al, const char *b, size_t bl)
{
    static char la[MAXL][160], lb[MAXL][160];
    int na = norm(a, al, la), nb = norm(b, bl, lb), i = 0, j = 0, diffs = 0;

    while (i < na || j < nb) {
        int c = i == na ? 1 : j == nb ? -1 : strcmp(la[i], lb[j]);
        if (c == 0) { i++; j++; continue; }
        diffs++;
        if (diffs <= 10) printf("  %s: %s %s\n", name, c < 0 ? "only in input:" : "only in output:", c < 0 ? la[i] : lb[j]);
        if (c < 0) i++; else j++;
    }
    return diffs;
}

/* ---- inputs ---- */

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    char *b;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(*n + 1);
    if (fread(b, 1, *n, f) != *n) { fclose(f); free(b); return 0; }
    b[*n] = 0;
    fclose(f);
    return b;
}

static size_t crlf(const char *s, size_t n, char *o)
{
    size_t m = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n') o[m++] = '\r';
        o[m++] = s[i];
    }
    return m;
}

/* Every stock key (REPORT.md section 2), 8 channels x 8 zones. */
static size_t full_stock(char *o, int stress)
{
    static const char *const ckeys[] = {
        "Pitch : +0.00", "Level : -3.5", "Pan : +0.25", "Attack : 0.0100", "AttackFromCurrent : 1",
        "Release : 0.1000", "Bits : 08.0", "Aliasing : 2", "PlayMode : 1", "MixLevel : -6.0",
        "PMSource : 3", "PMIndex : 0.50", "Reverse : 1", "Side : 1",
        "FooKey : 5", "BarKey : 6", "ChannelMode : 0", "LoopMode : 1",
        "LoopLengthIsEnd : 0", "AutoTrigger : 1", "LinAMisExtEnv : 0", "SpliceSmoothing : 1",
        "XfadeGroup : A", "ZonesRT : 1", "MixModIsFader : 0",
        "LinFM : 1A 0.50", "ExpFM : 2B -0.25", "PitchCV : 3C 1.00", "PhaseCV : 4A 0.10",
        "PMIndexMod : 5B 0.20", "BitsMod : 6C 0.30", "AliasingMod : 7A 0.40", "LinAM : 8B 0.50",
        "ExpAM : 1C 0.60", "AttackMod : 2A 0.70", "ReleaseMod : 3B 0.80", "PanMod : 4C -0.90",
        "SampleStartMod : 5A 1.00", "SampleEndMod : 6B 1.10", "LoopStartMod : 7C 1.20",
        "LoopLengthMod : 8A 1.30", "ZonesCV : 1B 1.40", "MixMod : 2C 1.50",
        "decay : 0.2000", "Pitch : +30.00", "Level : +20.0", "Bits : 0.5", "ChannelMode : 9",
    };
    size_t n = 0;
    n += (size_t)sprintf(o + n, "Preset 7 :\n  Name : Full Test\n  Data2asCV : 3B\n  XfadeACV : 1A\n"
                         "  XfadeAWidth : 0.50\n  MidiSetup : 0\n  FooBar : hello world\n");
    for (int c = 1; c <= 8; c++) {
        size_t nk = stress ? sizeof(ckeys) / sizeof(ckeys[0]) : 43;
        n += (size_t)sprintf(o + n, "  Channel %d :\n", c);
        for (size_t i = 0; i < nk; i++) {
            if (c > 1 && (i == 0 || i >= 43)) continue;
            n += (size_t)sprintf(o + n, "    %s\n", ckeys[i]);
        }
        for (int z = 1; z <= 8; z++) {
            n += (size_t)sprintf(o + n, "    Zone %d :\n      Sample : a-rather-long-sample-name-%d-%d.wav\n"
                                 "      SampleStart : %d.0000\n      SampleEnd : 123456.0000\n"
                                 "      LoopStart : 10.0000\n      LoopLength : 2000.0000\n"
                                 "      PitchOffset : +0.00\n      LevelOffset : -1.5\n"
                                 "      MinVoltage : -5.00\n", z, c, z, z);
        }
    }
    return n;
}

static int one_file(const char *name, const char *buf, size_t len, size_t *maxkeep)
{
    static struct preset p, p2;
    static char out[1 << 17], out2[1 << 17];
    int r, w, w2, diffs, legacy;

    kinit();
    r = yml_parse(buf, len, &p, KEEP);
    CHECK(r == YML_OK, "%s: parse %d", name, r);
    if (r) return 0;
    if (KEEP->used > *maxkeep) *maxkeep = KEEP->used;
    CHECK(KEEP->lost == 0, "%s: lost %u", name, KEEP->lost);
    w = yml_write(&p, KEEP, 7, out, sizeof(out));
    CHECK(w > 0, "%s: write %d", name, w);
    if (w <= 0) return 0;
    out[w] = 0;
    {
        char *src = malloc(len + 1);

        memcpy(src, buf, len);
        src[len] = 0;
        CHECK(strstr(src, "MZone") || strstr(src, "Machine") || !strstr(out, "MZone"), "%s: A8M key written for a stock file", name);
        legacy = strstr(src, "\n    Machine : ") != NULL && strstr(out, "MZones : M") != NULL;
        free(src);
    }
    skip_machine = legacy;
    diffs = compare(name, buf, len, out, (size_t)w);
    skip_machine = 0;
    CHECK(diffs == 0, "%s: %d semantic diffs", name, diffs);
    kinit();
    CHECK(yml_parse(out, (size_t)w, &p2, KEEP) == YML_OK, "%s: reparse", name);
    CHECK(!memcmp(&p, &p2, sizeof(p)), "%s: struct differs on reparse", name);
    w2 = yml_write(&p2, KEEP, 7, out2, sizeof(out2));
    CHECK(w2 == w && !memcmp(out, out2, (size_t)w), "%s: write not idempotent", name);
    return 1;
}

/* ---- struct round trip ---- */

static unsigned rng_state = 12345;
static unsigned rnd(unsigned n)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return (rng_state >> 8) % n;
}

static int rnd_range(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

static void random_sampler(struct sampler_cfg *s)
{
    sampler_defaults(s);
    if (rnd(3) == 0) return;
    s->attack = rnd(3) ? 0 : rnd(ENV_MAX + 1);
    s->release = rnd(3) ? 1000 : rnd(ENV_MAX + 1);
    s->play_mode = (uint8_t)rnd(2);
    s->loop_mode = (uint8_t)rnd(3);
    s->loop_is_end = (uint8_t)rnd(2);
    s->reverse = (uint8_t)rnd(2);
    s->attack_from_current = (uint8_t)rnd(2);
    s->splice = (uint8_t)rnd(2);
    s->zones_rt = (uint8_t)rnd(4);
    s->mixmod_fader = (uint8_t)rnd(2);
    s->linam_ext_env = (uint8_t)rnd(2);
    s->aliasing = (uint8_t)rnd(101);
    s->pm_source = (uint8_t)rnd(11);
    s->xfade = (uint8_t)rnd(5);
    s->zones_cv = (uint8_t)rnd(CV_SRC_COUNT);
    s->rev_cv = (uint8_t)rnd(CV_SRC_COUNT);
    s->pm_index = (int16_t)rnd(101);
    s->start_delay = (uint16_t)(rnd(2) ? 0 : rnd(SDELAY_MAX + 1));
    s->range = (uint8_t)rnd(3);
    s->hold = (uint8_t)rnd(3);
    s->zmix = (uint8_t)rnd(3);
    s->width = (uint8_t)(rnd(2) ? ZWIDTH_DEFAULT : rnd(ZWIDTH_DEFAULT + 1));
    s->stepm = (uint8_t)rnd(2);
    s->step = s->stepm == ZS_VOLT ? (int16_t)rnd_range(-1000, 1000) : 0;
    s->rby = (uint8_t)rnd(2);
    for (int i = 0; i < SM_COUNT; i++) {
        if (rnd(3) == 0) {
            s->mod[i].src = (uint8_t)(1 + rnd(CV_SRC_COUNT - 1));
            s->mod[i].amt = (int16_t)rnd_range(-AMT_MAX, AMT_MAX);
        }
    }
    for (int z = 0; z < ZONES; z++) {
        struct zone_cfg *q = &s->zone[z];
        if (rnd(2)) continue;
        q->start = rnd(2) ? 0 : (uint32_t)rnd(1u << 30) * 2u;
        q->end = rnd(2) ? POS_END : (uint32_t)rnd(1u << 30) * 2u + 1u;
        q->loop_start = rnd(2) ? 0 : (uint32_t)rnd(1u << 24);
        q->loop_len = rnd(2) ? POS_END : (uint32_t)rnd(1u << 30) + (uint32_t)rnd(1u << 30);
        q->pitch = (int16_t)rnd_range(-9600, 6000);
        q->level = (int16_t)rnd_range(-900, 60);
        q->minv = (int16_t)rnd_range(-500, 500);
        q->side = (uint8_t)rnd(2);
    }
}

static void random_eq(struct eq_value *e, int zone)
{
    eq_value_defaults(e);
    if (zone ? rnd(2) : rnd(3) == 0) {
        if (zone) memset(e, 0, sizeof(*e));
        return;
    }
    e->override = (uint8_t)zone;
    e->on = (uint8_t)rnd(2);
    e->hpf = (uint16_t)(rnd(2) ? 0 : rnd_range(EQ_HPF_MIN, EQ_HPF_MAX));
    for (int b = 0; b < 3; b++) {
        e->frequency[b] = (uint16_t)rnd(EQ_STEP_MAX + 1);
        e->q[b] = (uint8_t)(rnd(2) ? 0 : rnd(EQ_Q_STEPS + 1));
        e->gain[b] = (int16_t)rnd_range(-EQ_GAIN_MAX, EQ_GAIN_MAX);
    }
    eq_limit(e);
    for (int m = 0; m < TA_EQ_MODS; m++) {
        if (rnd(2)) {
            e->source[m] = (int8_t)rnd_range(TA_SRC_OFF, EQ_CV_SOURCE_MAX);
            e->amount[m] = (int8_t)rnd_range(-100, 100);
        }
    }
}

static void random_filter(struct filter_value *f, int zone)
{
    filter_value_defaults(f);
    if (zone ? rnd(2) : rnd(3) == 0) {
        if (zone) memset(f, 0, sizeof(*f));
        return;
    }
    f->override = (uint8_t)zone;
    f->type = (uint8_t)rnd(FILTER_TYPES);
    f->cutoff = (uint16_t)rnd(EQ_STEP_MAX + 1);
    f->resonance = (uint8_t)rnd(101);
    f->extra = (uint8_t)rnd(101);
    f->right = (int16_t)(rnd(2) ? 0 : rnd_range(-EQ_STEP_MAX, EQ_STEP_MAX));
    for (int m = 0; m < TA_FILTER_MODS; m++) {
        if (rnd(2)) {
            f->source[m] = (int8_t)rnd_range(TA_SRC_OFF, EQ_CV_SOURCE_MAX);
            f->amount[m] = (int8_t)rnd_range(-100, 100);
        }
    }
}

static void random_grain(struct grain_value *g)
{
    grain_value_defaults(g);
    if (rnd(2)) return;
    for (int f = 0; f < GRAIN_FIELDS; f++)
        if (rnd(2)) g->value[f] = (int16_t)rnd_range(grain_ranges[f].low, grain_ranges[f].high);
    for (int r = 0; r < GRAIN_ROUTES; r++) {
        if (rnd(3)) continue;
        g->source[r] = (int8_t)rnd_range(TA_SRC_OFF, EQ_CV_SOURCE_MAX);
        g->amount[r] = (int8_t)rnd_range(-100, 100);
    }
}

static void random_tl(struct channel_cfg *ch)
{
    struct timelock_value *t = &ch->tl;

    timelock_value_defaults(t);
    for (int z = 0; z < ZONES; z++) ch->s.zone[z].beats = (uint8_t)(rnd(3) ? 0 : rnd(TIME_LOCK_BEATS_MAX + 1));
    if (rnd(2)) return;
    t->on = (uint8_t)rnd(2);
    if (rnd(2)) return;
    t->tempo = (uint8_t)rnd(TIME_LOCK_TEMPOS);
    t->speed = (int16_t)(rnd(2) ? 0 : rnd_range(TIME_LOCK_SPEED_MIN, TIME_LOCK_SPEED_MAX));
    t->input = (int8_t)(rnd(2) ? TA_SRC_OFF : rnd_range(TA_SRC_OFF, EQ_CV_SOURCE_MAX));
    t->ppqn = (uint8_t)(rnd(2) ? 0 : rnd(TIME_LOCK_PPQN_MAX + 1));
}

static void random_preset(struct preset *p)
{
    memset(p, 0, sizeof(*p));
    p->magic = PRESET_MAGIC;
    p->version = PRESET_VERSION;
    p->d2cv = (uint8_t)rnd(25);
    for (int g = 0; g < XFADE_GROUPS; g++) {
        p->xfade_cv[g] = (uint8_t)rnd(25);
        p->xfade_width[g] = (int16_t)(rnd(2) ? XFW_DEFAULT : rnd_range(XFW_MIN, XFW_MAX));
    }
    for (unsigned i = 0, n = rnd(PRESET_NAME_LEN + 1); i < n; i++) p->name[i] = (char)rnd_range(33, 126);
    if (rnd(2)) {
        for (int i = 0; i < TA_MIXFX_BYTES; i++) p->mixfx[i] = (uint8_t)(rnd(4) ? 0 : rnd(256));
    }
    if (rnd(2)) {
        p->reverb_unit = rnd(2) ? REVERB_80 : REVERB_70;
        p->reverb_program = (uint8_t)rnd_range(1, p->reverb_unit == REVERB_80 ? 200 : 84);
    }
    for (int e = 0; e < REVERB_EDITS; e++) {
        int slot = e < (p->reverb_unit == REVERB_70 ? R70_EDITS : p->reverb_unit == REVERB_80 ? R80_EDITS : 0);

        p->reverb_edit[e] = (int16_t)(slot && rnd(3) ? rnd(128) : -1);
        p->reverb_route[e].source = (signed char)(slot && !rnd(4) ? rnd(24) : TA_SRC_OFF);
        p->reverb_route[e].amount = (signed char)(p->reverb_route[e].source >= 0 ? rnd_range(-100, 100) : 0);
    }
    for (int c = 0; c < CHANNELS; c++) {
        struct channel_cfg *ch = &p->ch[c];
        int n = rnd(3) ? rnd(ZONES + 1) : rnd(2);

        ch->mix_on = (uint8_t)rnd(2);
        ch->mode = (uint8_t)rnd(MODE_COUNT);
        ch->auto_trig = (uint8_t)rnd(2);
        ch->pitch = (int16_t)rnd_range(SPITCH_MIN, SPITCH_MAX);
        ch->level = (int16_t)rnd_range(SLEVEL_MIN, LEVEL_MAX);
        ch->mix = (int16_t)rnd_range(LEVEL_MIN, LEVEL_MAX);
        ch->pan = (int16_t)rnd_range(-100, 100);
        ch->bits = (int16_t)rnd_range(BITS_MIN, BITS_MAX);
        for (int d = 0; d < D_CTRL; d++) {
            ch->mod[d].amt = AMT_DEFAULT(d);
            if (rnd(2)) {
                ch->mod[d].src = (uint8_t)rnd(CV_SRC_COUNT);
                ch->mod[d].amt = (int16_t)rnd_range(-AMT_MAX, AMT_MAX);
                if (ch->mod[d].src == CV_OFF) ch->mod[d].amt = AMT_DEFAULT(d);
            }
        }
        random_sampler(&ch->s);
        for (int z = 0; z < ZONES; z++) {
            struct zone_cfg *zc = &ch->s.zone[z];
            int machine = rnd(3) ? 0 : rnd_range(1, VOICE_COUNT - 1);

            if (z >= n) {
                zone_defaults(zc);
                continue;
            }
            while (machine && !voices[machine]) machine = rnd_range(1, VOICE_COUNT - 1);
            if (!machine) {
                zc->smp = (uint16_t)(1 + rnd(5));
                continue;
            }
            zone_defaults(zc);
            zc->minv = (int16_t)rnd_range(-500, 500);
            if (rnd(2)) zc->pitch = (int16_t)rnd_range(-9600, 6000);
            if (rnd(2)) zc->level = (int16_t)rnd_range(-900, 60);
            preset_zone_set_source(zc, machine);
            for (unsigned i = 0; i < voices[machine]->nparams; i++) {
                zc->ctrl[i] = (uint8_t)rnd(128);
                if (rnd(2)) {
                    zc->mod[i].src = (uint8_t)rnd(CV_SRC_COUNT);
                    zc->mod[i].amt = (int16_t)rnd_range(-AMT_MAX, AMT_MAX);
                    if (zc->mod[i].src == CV_OFF) zc->mod[i].amt = 100;
                }
            }
        }
        random_eq(&ch->eq, 0);
        random_filter(&ch->filter, 0);
        random_grain(&ch->grain);
        random_tl(ch);
        for (int z = 0; z < ZONES; z++) {
            if (!ZONE_LIVE(&ch->s.zone[z]) || ch->s.zone[z].machine) ch->s.zone[z].beats = 0;
        }
        for (int i = 0; i < PO_COUNT; i++) {
            static const int16_t lim[PO_COUNT] = { 15600, 1020, 1020, 310, 459, 459, 100, 100, 5000,
                                                   360, 360, 360, 127, 127, 127, 127, 127, 127, 127, 127 };
            ch->ofs[i] = (int16_t)(rnd(3) ? 0 : rnd_range(-lim[i], lim[i]));
        }
        for (int z = 0; z < ZONES; z++) {
            if (!ZONE_LIVE(&ch->s.zone[z])) continue;
            random_eq(&ch->s.zone[z].eq, 1);
            random_filter(&ch->s.zone[z].filter, 1);
        }
    }
    for (int c = 1; c < CHANNELS; c++) {
        int pc = c;

        while (pc > 0 && p->ch[pc].mode == MODE_STEREO) pc--;
        if (pc != c) preset_copy_setup(&p->ch[c].s, &p->ch[pc].s);
    }
}

static const char *hook_s(unsigned smp)
{
    static char b[8][8];
    char *o = b[smp & 7];

    o[0] = 's';
    o[1] = (char)('0' + smp);
    memcpy(o + 2, ".wav", 5);
    return smp && smp < 8 ? o : 0;
}

static int kept_other(void)
{
    int n = 0;

    for (uint32_t i = 0; i + 2 <= KEEP->used; i += 2u + KEEP->pool[i + 1]) {
        n += strncmp((const char *)KEEP->pool + i + 2, "Sample", 6) != 0;
    }
    return n;
}

/* named: the writer names zones from smp (the firmware's way) and the
 * names are read back into smp. */
static int roundtrip(const char *name, const struct preset *p, int named)
{
    static struct preset q;
    static struct yml_samples sm;
    static char out[1 << 16];
    int w, r;

    kinit();
    yml_sample_name = named ? hook_s : 0;
    w = yml_write(p, KEEP, 5, out, sizeof(out));
    yml_sample_name = 0;
    CHECK(w > 0, "%s: write %d", name, w);
    if (w <= 0) return 0;
    r = yml_parse(out, (size_t)w, &q, KEEP);
    CHECK(r == YML_OK, "%s: parse %d", name, r);
    CHECK(kept_other() == 0 && KEEP->lost == 0, "%s: kept %u lost %u", name, KEEP->used, KEEP->lost);
    if (named) {
        yml_samples(KEEP, &sm);
        for (int c = 0; c < CHANNELS; c++)
            for (int z = 0; z < ZONES; z++) q.ch[c].s.zone[z].smp = (uint16_t)(sm.name[c][z][0] ? sm.name[c][z][1] - '0' : 0);
    }
    if (memcmp(p, &q, sizeof(q))) {
        failures++;
        printf("FAIL %s: struct differs\n", name);
        for (int c = 0; c < CHANNELS; c++) {
            if (memcmp(&p->ch[c], &q.ch[c], sizeof(q.ch[c]))) printf("  channel %d differs\n", c + 1);
        }
        if (strcmp(p->name, q.name)) printf("  name '%s' vs '%s'\n", p->name, q.name);
        return 0;
    }
    return 1;
}

/* ---- fuzz ---- */

static int in_range(const struct preset *p)
{
    if (p->d2cv > 24) return 0;
    for (int g = 0; g < XFADE_GROUPS; g++)
        if (p->xfade_cv[g] > 24 || p->xfade_width[g] < XFW_MIN || p->xfade_width[g] > XFW_MAX) return 0;
    for (int c = 0; c < CHANNELS; c++) {
        const struct channel_cfg *ch = &p->ch[c];
        if (ch->s.zone[0].machine >= VOICE_COUNT || ch->mode >= MODE_COUNT) return 0;
        if (ch->pitch < SPITCH_MIN || ch->pitch > SPITCH_MAX || ch->level < SLEVEL_MIN || ch->level > LEVEL_MAX) return 0;
        if (ch->mix < LEVEL_MIN || ch->mix > LEVEL_MAX || ch->pan < -100 || ch->pan > 100) return 0;
        if (ch->bits < BITS_MIN || ch->bits > BITS_MAX || ch->mix_on > 1) return 0;
        for (int i = 0; i < CONTROLS; i++) if (ch->s.zone[0].ctrl[i] > 127) return 0;
        {
            const struct sampler_cfg *sc = &ch->s;
            if (sc->attack > ENV_MAX || sc->release > ENV_MAX || sc->play_mode > 1 || sc->loop_mode > 2) return 0;
            if (sc->zones_rt > 3 || sc->aliasing > 100 || sc->pm_source > 10 || sc->xfade > 4) return 0;
            if (sc->zones_cv >= CV_SRC_COUNT || sc->rev_cv >= CV_SRC_COUNT || sc->pm_index < 0 || sc->pm_index > 100) return 0;
            if (sc->start_delay > SDELAY_MAX) return 0;
            for (int z = 0; z < ZONES; z++) {
                const struct zone_cfg *q = &sc->zone[z];
                if (q->start > POS_END || q->end > POS_END || q->loop_start > POS_END || q->side > 1) return 0;
                if (q->pitch < -9600 || q->pitch > 6000 || q->level < -900 || q->level > 60) return 0;
                if (q->minv < -500 || q->minv > 500) return 0;
            }
            for (int i = 0; i < SM_COUNT; i++)
                if (sc->mod[i].src >= CV_SRC_COUNT || sc->mod[i].amt < -AMT_MAX || sc->mod[i].amt > AMT_MAX) return 0;
        }
        for (int d = 0; d < D_COUNT; d++) {
            const struct mod *md = preset_mod((struct channel_cfg *)ch, d);
            if (md->src >= CV_SRC_COUNT || md->amt < -AMT_MAX || md->amt > AMT_MAX) return 0;
        }
        for (int z = -1; z < ZONES; z++) {
            const struct eq_value *e = z < 0 ? &ch->eq : &ch->s.zone[z].eq;
            const struct filter_value *f = z < 0 ? &ch->filter : &ch->s.zone[z].filter;
            if (e->on > 1 || (e->hpf && (e->hpf < EQ_HPF_MIN || e->hpf > EQ_HPF_MAX)) || e->reserved) return 0;
            for (int b = 0; b < 3; b++)
                if (e->frequency[b] > EQ_STEP_MAX || e->q[b] > EQ_Q_STEPS || e->gain[b] < -EQ_GAIN_MAX || e->gain[b] > EQ_GAIN_MAX) return 0;
            for (int m = 0; m < TA_EQ_MODS; m++)
                if (e->source[m] < TA_SRC_OFF || e->source[m] > EQ_CV_SOURCE_MAX || e->amount[m] < -100 || e->amount[m] > 100) return 0;
            if (f->type >= FILTER_TYPES || f->cutoff > EQ_STEP_MAX || f->resonance > 100 || f->extra > 100) return 0;
            if (f->right < -EQ_STEP_MAX || f->right > EQ_STEP_MAX) return 0;
        }
        for (int f = 0; f < GRAIN_FIELDS; f++)
            if (ch->grain.value[f] < grain_ranges[f].low || ch->grain.value[f] > grain_ranges[f].high) return 0;
        for (int r = 0; r < GRAIN_ROUTES; r++)
            if (ch->grain.source[r] < TA_SRC_OFF || ch->grain.source[r] > EQ_CV_SOURCE_MAX ||
                ch->grain.amount[r] < -100 || ch->grain.amount[r] > 100) return 0;
    }
    return p->name[PRESET_NAME_LEN] == 0;
}

static long fuzz_runs;

static void fuzz_one(const char *buf, size_t len, uint32_t cap)
{
    static struct preset p;
    static char out[1 << 17];
    char *copy = malloc(len ? len : 1);
    int r;

    memcpy(copy, buf, len);
    yml_keep_init(KEEP, cap);
    r = yml_parse(copy, len, &p, KEEP);
    free(copy);
    fuzz_runs++;
    {
        static struct yml_samples sm;
        int found = yml_samples(KEEP, &sm);
        CHECK(found >= 0 && found <= CHANNELS * YML_ZONES, "fuzz: samples %d", found);
        for (int c = 0; c < CHANNELS; c++)
            for (int z = 0; z < YML_ZONES; z++) CHECK(strlen(sm.name[c][z]) <= YML_SAMPLE_LEN, "fuzz: sample name");
    }
    if (r == YML_OK) {
        int w;
        char *tight;
        CHECK(in_range(&p), "fuzz: out of range");
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        CHECK(w > 0, "fuzz: write %d", w);
        if (w > 0) {
            tight = malloc((size_t)w);
            CHECK(yml_write(&p, KEEP, 1, tight, (size_t)w) == w, "fuzz: tight write");
            CHECK(yml_write(&p, KEEP, 1, tight, (size_t)w - 1) == YML_E_SPACE, "fuzz: short write");
            free(tight);
        }
    } else {
        CHECK(r == YML_E_FORMAT, "fuzz: parse %d", r);
    }
}

/* ---- 4. zone samples, WAV headers ---- */

static const char *hook_name(unsigned smp)
{
    return smp == 1 ? "one.wav" : smp == 2 ? "two.wav" : 0;
}

static void test_zone_sources(void)
{
    static const char legacy[] =
        "Preset 5 :\n  Name : LEG ZONES\n  Channel 1 :\n    Machine : TRX-BD\n    ZonesRT : 3\n"
        "    Zone 1 :\n      Sample : Sine.wav\n    Zone 2 :\n      Sample : Click.wav\n      MinVoltage : -5.00\n"
        "  Channel 2 :\n    ChannelMode : 2\n    Machine : TRX-BD\n    MachineDEC : 9\n    Zone 1 :\n      Sample : Click.wav\n"
        "  Channel 3 :\n    Zone 1 :\n      Sample : a.wav\n    Zone 2 :\n      Sample : b.wav\n"
        "  ExtrasFormat : 3\n  EQ1Z1 : 1 0 349 0 0 677 0 0 1076 0 0\n  EQ3Z1 : 1 0 349 0 0 677 0 0 1076 0 0\n";
    static struct preset p;
    static struct yml_samples sm;
    static char out[1 << 16];
    int w;

    printf("== 4d. zone sources\n");
    kinit();
    CHECK(yml_parse(legacy, sizeof(legacy) - 1, &p, KEEP) == YML_OK, "zsrc: parse");
    CHECK(p.ch[0].s.zone[0].machine && p.ch[0].s.zone[0].minv == -500 && !p.ch[0].s.zone[0].smp &&
          p.ch[0].s.zones_rt == ZSEL_ADVANCE, "zsrc: legacy machine is zone 1, ZonesRT kept");
    CHECK(!ZONE_LIVE(&p.ch[0].s.zone[1]) && !p.ch[1].s.zone[0].machine && !ZONE_LIVE(&p.ch[1].s.zone[0]),
          "zsrc: sections of machine and right channels dropped");
    CHECK(p.ch[0].s.zone[0].ctrl[1] == 64 && p.ch[1].s.zone[0].ctrl[1] == 0, "zsrc: right's keys dropped");
    CHECK(yml_samples(KEEP, &sm) == 2 && !sm.name[0][0][0] && !sm.name[1][0][0] &&
          !strcmp(sm.name[2][0], "a.wav") && !strcmp(sm.name[2][1], "b.wav"), "zsrc: names by absolute zone");
    CHECK(!p.ch[0].s.zone[0].eq.override && p.ch[2].s.zone[0].eq.override, "zsrc: zone-1 override dropped on machine only");
    w = yml_write(&p, KEEP, 5, out, sizeof(out));
    CHECK(w > 0, "zsrc: write");
    if (w > 0) {
        const char *c1, *c2;
        out[w] = 0;
        c1 = strstr(out, "Channel 1");
        c2 = strstr(out, "Channel 2");
        CHECK(c1 && c2 && !strstr(out, "Sine.wav") && !strstr(out, "Click.wav") && !strstr(out, "MachineDEC : 9"),
              "zsrc: re-save has no Zone sections\n%s", out);
        CHECK(strstr(c1, "MZones : M") && strstr(c1, "MZone1Source : TRX-BD") && strstr(c1, "MZone1MinVoltage : -5.00") &&
              !strstr(out, "Machine :") && strstr(c1, "ZonesRT : 3") && !strstr(out, "EQ1Z1"), "zsrc: machine kept");
    }
    {
        static const char adv[] =
            "Preset 1 :\n  Channel 1 :\n    ZonesRT : 3\n    Zone 1 :\n      Sample : a.wav\n    Zone 2 :\n      Sample : b.wav\n"
            "      MinVoltage : -2.50\n    Zone 3 :\n      Sample : c.wav\n    Zone 4 :\n      Sample : d.wav\n";

        kinit();
        CHECK(yml_parse(adv, sizeof(adv) - 1, &p, KEEP) == YML_OK && yml_samples(KEEP, &sm) == 4 &&
              !strcmp(sm.name[0][0], "a.wav") && !strcmp(sm.name[0][3], "d.wav"), "zsrc: names at zones 1-4");
    }
    preset_set_machine(&p.ch[2], 5);
    CHECK(p.ch[2].s.zone[0].machine == 5 && p.ch[2].s.zone[0].minv == -500 && !p.ch[2].s.zone[0].smp &&
          !ZONE_LIVE(&p.ch[2].s.zone[1]), "zsrc: set machine replaces the sample zones");
    printf("  ok\n");
}

/* ---- 01b: zone keys, ZONE SETUP ---- */

static int has(const char *out, const char *what) { return strstr(out, what) != 0; }

static const char *name_abc(unsigned smp)
{
    static const char *const n[] = { "a.wav", "b.wav", "c.wav", "d.wav" };
    return smp >= 1 && smp <= 4 ? n[smp - 1] : 0;
}

static int write_named(const struct preset *p, char *out, size_t cap)
{
    int w;

    kinit();
    yml_sample_name = name_abc;
    w = yml_write(p, KEEP, 1, out, cap);
    yml_sample_name = 0;
    if (w > 0) out[w] = 0;
    return w;
}

static void test_mzones(void)
{
    static const char sms[] =
        "Preset 1 :\n  Channel 1 :\n    MZones : SMS\n    MZoneRange : 1\n    MZone2Source : TRX-BD\n"
        "    MZone2MinVoltage : 1.00\n    MZone2PitchOffset : +1.00\n    MZone2DEC : 40\n"
        "    Zone 1 :\n      Sample : a.wav\n      MinVoltage : 3.00\n    Zone 2 :\n      Sample : b.wav\n"
        "      PitchOffset : +2.00\n"
        "  ExtrasFormat : 3\n  EQ1Z2 : 1 0 349 0 0 677 0 0 1076 0 0\n  MZoneEQ1Z2 : 1 0 349 3 0 677 0 0 1076 0 0\n"
        "  MZoneFILT1Z2 : 1 677 10 50\n  TimeLock1Z2 : 4\n";
    static struct preset p, q;
    static struct yml_samples sm;
    static char out[1 << 16];
    const struct sampler_cfg *s = &p.ch[0].s;
    int w;

    printf("== 4e. MZones, ZONE SETUP keys\n");
    kinit();
    CHECK(yml_parse(sms, sizeof(sms) - 1, &p, KEEP) == YML_OK && KEEP->lost == 0, "mz: parse");
    CHECK(!s->zone[0].machine && s->zone[1].machine && !s->zone[2].machine && !s->zone[1].smp, "mz: layout S M S");
    CHECK(s->zone[1].minv == 100 && s->zone[1].pitch == 100 && s->zone[0].minv == 300 && s->zone[2].pitch == 200,
          "mz: zone keys land by absolute zone / compact section");
    {
        const struct voice_desc *v = voices[s->zone[1].machine];
        int at = -1;

        for (unsigned i = 0; v && i < v->nparams; i++) if (!strcmp(v->params[i].name, "DEC")) at = (int)i;
        CHECK(v && !strcmp(v->name, "TRX-BD") && at >= 0 && s->zone[1].ctrl[at] == 40, "mz: param");
    }
    CHECK(yml_samples(KEEP, &sm) == 2 && !strcmp(sm.name[0][0], "a.wav") && !strcmp(sm.name[0][2], "b.wav") &&
          !sm.name[0][1][0], "mz: names at absolute zones 1 and 3");
    CHECK(s->range == ZR_0_5, "mz: MZoneRange");
    CHECK(s->zone[2].eq.override && s->zone[1].eq.override && s->zone[1].eq.gain[0] == 3 && s->zone[1].filter.override &&
          !s->zone[0].eq.override && s->zone[2].beats == 4 && s->zone[1].beats == 0,
          "mz: Tallent keys by compact sample number / MZone prefix");
    p.ch[0].s.zone[0].smp = 1;
    p.ch[0].s.zone[2].smp = 2;
    w = write_named(&p, out, sizeof(out));
    CHECK(w > 0, "mz: write");
    if (w > 0) {
        const char *c1 = strstr(out, "Channel 1");

        CHECK(c1 && has(out, "MZones : SMS") && has(out, "MZoneRange : 1") && has(out, "MZone2Source : TRX-BD") &&
              has(out, "    Zone 1 :\n      Sample : a.wav\n") && has(out, "    Zone 2 :\n      Sample : b.wav\n") &&
              !has(out, "Zone 3") && has(out, "  EQ1Z2 :") && has(out, "  MZoneEQ1Z2 :") && has(out, "  MZoneFILT1Z2 :") &&
              has(out, "  TimeLock1Z2 : 4") && !has(out, "MZone1") && !has(out, "MZone3"), "mz: written form\n%s", out);
    }
    CHECK(roundtrip("mz S M S", &p, 1), "mz: round trip");
    {
        static const char bad[] =
            "Preset 1 :\n  Channel 1 :\n    MZones : SMSM\n    MZone2Source : NOPE\n    MZone4Source : TRX-BD\n"
            "    MZone2MinVoltage : 1.00\n    MZone4MinVoltage : -5.00\n"
            "    Zone 1 :\n      Sample : a.wav\n    Zone 2 :\n      Sample : b.wav\n";

        kinit();
        CHECK(yml_parse(bad, sizeof(bad) - 1, &p, KEEP) == YML_OK, "mz: unknown source parse");
        s = &p.ch[0].s;
        CHECK(!s->zone[0].machine && !s->zone[1].machine && s->zone[2].machine && s->zone[2].minv == -500 &&
              !s->zone[3].machine && yml_samples(KEEP, &sm) == 2 && !strcmp(sm.name[0][1], "b.wav") &&
              !sm.name[0][2][0], "mz: unknown source dropped, later zones close up");
    }
    {
        static const char eq[] =
            "Preset 1 :\n  Channel 1 :\n    MZones : SMM\n    MZone2Source : NOPE\n    MZone3Source : TRX-BD\n"
            "    Zone 1 :\n      Sample : a.wav\n"
            "  ExtrasFormat : 3\n  MZoneEQ1Z2 : 1 0 349 3 0 677 0 0 1076 0 0\n  MZoneEQ1Z3 : 1 0 349 9 0 677 0 0 1076 0 0\n";

        kinit();
        CHECK(yml_parse(eq, sizeof(eq) - 1, &p, KEEP) == YML_OK, "mz: eq parse");
        s = &p.ch[0].s;
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        if (w > 0) out[w] = 0;
        CHECK(s->zone[1].machine && s->zone[1].eq.override && s->zone[1].eq.gain[0] == 9 && w > 0 && !has(out, "MZoneEQ1Z3"),
              "mz: MZoneEQ follows its zone past a dropped source");
    }
    {
        static const char rng[] = "Preset 1 :\n  Channel 1 :\n    MZoneRange : 7\n    Zone 1 :\n      Sample : a.wav\n";

        kinit();
        CHECK(yml_parse(rng, sizeof(rng) - 1, &p, KEEP) == YML_OK && p.ch[0].s.range == ZR_SPLIT,
              "mz: invalid MZoneRange reads as absent");
    }
    {
        static const char gap[] =
            "Preset 1 :\n  Channel 1 :\n    MZones : SSM\n    MZone3Source : TRX-BD\n    Zone 1 :\n      Sample : a.wav\n";

        kinit();
        CHECK(yml_parse(gap, sizeof(gap) - 1, &p, KEEP) == YML_OK && p.ch[0].s.zone[1].machine && !p.ch[0].s.zone[2].machine,
              "mz: a sample letter without a Zone section closes up");
    }
    {
        static const char stock[] =
            "Preset 1 :\n  Channel 1 :\n    Zone 1 :\n      Sample : gone.wav\n  Channel 2 :\n    Zone 1 :\n      Sample : a.wav\n";

        kinit();
        CHECK(yml_parse(stock, sizeof(stock) - 1, &p, KEEP) == YML_OK, "mz: stock parse");
        p.ch[0].s.zone[0].smp = 0;
        p.ch[1].s.zone[0].smp = 1;
        yml_sample_name = name_abc;
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        yml_sample_name = 0;
        if (w > 0) out[w] = 0;
        CHECK(w > 0 && !has(out, "MZone"), "mz: a stock file whose zone sample is gone writes no MZone keys\n%s", out);
    }
    {
        static const char legacy_and_mz[] =
            "Preset 1 :\n  Channel 1 :\n    Machine : TRX-BD\n    MZones : MM\n    MZone1Source : EFM-BD\n"
            "    MZone2Source : EFM-SD\n  Channel 2 :\n    ChannelMode : 2\n    Zone 1 :\n      Sample : a.wav\n";

        kinit();
        CHECK(yml_parse(legacy_and_mz, sizeof(legacy_and_mz) - 1, &p, KEEP) == YML_OK &&
              p.ch[0].s.zone[0].machine && p.ch[0].s.zone[1].machine && yml_samples(KEEP, &sm) == 1 &&
              !strcmp(sm.name[1][0], "a.wav"), "mz: MZones wins over Machine, the right keeps its own zone");
    }
    /* PlayMode on mixed channels. */
    {
        int trx = 0, sine = 0;

        for (int i = 1; i < VOICE_COUNT; i++) {
            if (!voices[i]) continue;
            if (!(voices[i]->flags & VF_GATED) && !trx) trx = i;
            if ((voices[i]->flags & VF_GATED) && !sine) sine = i;
        }
        preset_init(&p);
        p.ch[0].s.zone[0].minv = 100;
        preset_zone_set_source(&p.ch[0].s.zone[0], trx);
        p.ch[0].s.zone[1].smp = 1;
        p.ch[0].s.zone[1].minv = -500;
        p.ch[0].s.range = ZR_SPLIT;
        p.ch[0].s.play_mode = PLAY_ONESHOT;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "PlayMode : 1") && roundtrip("mz play 1shot", &p, 1), "mz: PlayMode written on [M, S] 1-SHOT");
        p.ch[0].s.play_mode = PLAY_GATED;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && !has(out, "PlayMode") && roundtrip("mz play gated", &p, 1), "mz: no PlayMode on [M, S] GATED");
        preset_init(&p);
        p.ch[0].s.zone[0].minv = -500;
        preset_zone_set_source(&p.ch[0].s.zone[0], trx);
        p.ch[0].s.play_mode = PLAY_GATED;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "PlayMode : 0") && roundtrip("mz trx gated", &p, 1), "mz: lone TRX GATED writes PlayMode 0");
        preset_init(&p);
        p.ch[0].s.zone[0].minv = -500;
        preset_zone_set_source(&p.ch[0].s.zone[0], sine);
        p.ch[0].s.zone[1].smp = 1;
        p.ch[0].s.zone[1].minv = -500;
        p.ch[0].s.zone[0].minv = 0;
        p.ch[0].s.play_mode = PLAY_GATED;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && !has(out, "PlayMode") && roundtrip("mz sine gated", &p, 1), "mz: [Sine, S] GATED writes none");
    }
    /* Defaults and keys: stock files write no A8M keys. */
    {
        preset_init(&p);
        for (int z = 0; z < 4; z++) {
            p.ch[0].s.zone[z].smp = (uint16_t)(z + 1);
            p.ch[0].s.zone[z].minv = z == 3 ? -500 : (int16_t)(200 - 200 * z);
        }
        p.ch[0].s.range = ZR_SPLIT;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && !has(out, "MZone"), "mz: SPLIT zones write no setup key");
        p.ch[0].s.range = ZR_PM5;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneRange : 0") && roundtrip("mz pm5", &p, 1), "mz: PM5 on a channel with zones writes MZoneRange 0");
        p.ch[1].s.range = ZR_SPLIT;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneRange : 2") && roundtrip("mz empty split", &p, 1), "mz: SPLIT on an empty channel writes 2");
        p.ch[0].s.range = ZR_SPLIT;
        p.ch[1].s.range = ZR_PM5;
        p.ch[0].s.hold = ZH_ALL;
        p.ch[0].s.zmix = ZX_XFADE;
        p.ch[0].s.width = 0;
        p.ch[0].s.stepm = ZS_VOLT;
        p.ch[0].s.step = 50;
        p.ch[0].s.rby = ZB_VOLT;
        p.ch[0].s.mod[SM_WIDTH].src = CV_ABS;
        p.ch[0].s.mod[SM_WIDTH].amt = 100;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneHold : 2") && has(out, "MZoneMix : 1") && has(out, "MZoneWidth : 0") &&
              has(out, "MZoneStep : +0.50") && has(out, "MZoneBy : VOLT") && has(out, "MZoneWidthMod : 1A 1.00") &&
              roundtrip("mz setup", &p, 1), "mz: setup keys");
        for (int v = -1000; v <= 1000; v += 7) {
            char want[32];

            p.ch[0].s.step = (int16_t)v;
            w = write_named(&p, out, sizeof(out));
            snprintf(want, sizeof(want), "MZoneStep : %c%d.%02d", v < 0 ? '-' : '+', abs(v) / 100, abs(v) % 100);
            CHECK(w > 0 && has(out, want) && roundtrip("mz linear", &p, 1), "mz: LINEAR %d written and read back", v);
        }
        p.ch[0].s.step = -1;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneStep : -0.01") && roundtrip("mz linear -0.01", &p, 1), "mz: LINEAR -0.01");
        p.ch[0].s.step = -1000;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneStep : -10.00") && roundtrip("mz linear -10", &p, 1), "mz: LINEAR -10.00");
        p.ch[0].s.stepm = ZS_ZONE;
        p.ch[0].s.step = 0;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && !has(out, "MZoneStep") && roundtrip("mz index", &p, 1), "mz: INDEX writes no MZoneStep");
        p.ch[0].s.stepm = ZS_VOLT;
        p.ch[0].s.step = 0;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && has(out, "MZoneStep : +0.00") && roundtrip("mz volt0", &p, 1), "mz: STEP +0.00 volts written");
    }
    /* Stereo/Right: the right loads with its master's setup and writes none. */
    {
        static const char pair[] =
            "Preset 1 :\n  Channel 1 :\n    MZoneRange : 0\n    MZoneHold : 1\n    MZoneWidth : 40\n    MZoneStep : AUTO\n"
            "    MZoneBy : VOLT\n    MZoneWidthMod : 2B 0.50\n    Zone 1 :\n      Sample : a.wav\n"
            "  Channel 2 :\n    ChannelMode : 2\n    MZoneRange : 2\n";

        kinit();
        CHECK(yml_parse(pair, sizeof(pair) - 1, &p, KEEP) == YML_OK, "mz: pair parse");
        CHECK(p.ch[1].s.range == ZR_PM5 && p.ch[1].s.hold == ZH_PITCH && p.ch[1].s.width == 40 &&
              p.ch[1].s.stepm == ZS_VOLT && p.ch[1].s.step == 1000 && p.ch[1].s.rby == ZB_VOLT && p.ch[1].s.mod[SM_WIDTH].src == p.ch[0].s.mod[SM_WIDTH].src &&
              !ZONE_LIVE(&p.ch[1].s.zone[0]), "mz: right loads with the master's setup");
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        CHECK(w > 0, "mz: pair write");
        out[w > 0 ? w : 0] = 0;
        CHECK(strstr(out, "Channel 2") && !strstr(strstr(out, "Channel 2"), "MZone"), "mz: right writes no MZone key");
        kinit();
        static const char stock[] =
            "Preset 1 :\n  Channel 1 :\n    Zone 1 :\n      Sample : a.wav\n  Channel 2 :\n    ChannelMode : 2\n";

        CHECK(yml_parse(stock, sizeof(stock) - 1, &p, KEEP) == YML_OK && p.ch[1].s.range == ZR_SPLIT,
              "mz: stock pair's right is SPLIT");
    }
    /* A machine master whose Stereo/Right holds its own sample survives save and reload (01a review R2). */
    {
        preset_init(&p);
        p.ch[1].mode = MODE_STEREO;
        p.ch[0].s.zone[0].minv = -500;
        preset_zone_set_source(&p.ch[0].s.zone[0], 1);
        p.ch[1].s.zone[0].smp = 2;
        p.ch[1].s.zone[0].minv = -500;
        p.ch[1].s.range = p.ch[0].s.range = ZR_SPLIT;
        w = write_named(&p, out, sizeof(out));
        CHECK(w > 0 && !has(out, "Machine :") && has(out, "MZones : M") && roundtrip("mz machine master + own right", &p, 1),
              "mz: machine master + right's own sample round trip");
    }
    /* RANGE on load. */
    {
        static const char src[] =
            "Preset 1 :\n  Channel 1 :\n    Zone 1 :\n      Sample : a.wav\n  Channel 2 :\n    Pitch : 1.00\n"
            "  Channel 3 :\n    Machine : TRX-BD\n";

        kinit();
        CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK && p.ch[0].s.range == ZR_SPLIT &&
              p.ch[1].s.range == ZR_PM5 && p.ch[2].s.range == ZR_SPLIT && p.ch[3].s.range == ZR_PM5 &&
              p.ch[0].s.width == 100 && p.ch[0].s.stepm == ZS_ZONE && p.ch[0].s.rby == ZB_ZONE,
              "mz: absent MZoneRange: zones SPLIT, empty PM5, defaults");
    }
    /* Legacy re-save: no A8M key on a file without any. */
    printf("  ok\n");
    (void)q;
}

static void test_samples(void)
{
    static const char src[] =
        "Preset 1 :\n  Name : s\n  Channel 1 :\n    Level : -3.0\n    Zone 1 :\n      Sample : kick.wav\n"
        "    Zone 2 :\n      SAMPLE : Snare Hit.WAV  \n      MinVoltage : -1.00\n"
        "  Channel 3 :\n    Zone 8 :\n      Sample : late.wav\n      Sample : later.wav\n"
        "  Channel 4 :\n    Sample : notazone.wav\n    Zone 1 :\n      Sample : \n"
        "  Channel 5 :\n    Zone 1 :\n      Sample : 0123456789012345678901234567890123456789012345678.wav\n"
        "  Channel 6 :\n    Zone 1 :\n      Sample : 01234567890123456789012345678901234567890ab.wav\n"
        "  Channel 8 :\n    Machine : TRX-BD\n    Zone 1 :\n      Sample : tone.wav\n";
    static struct preset p;
    static struct yml_samples sm;
    static char out[1 << 16];
    int w, n;

    printf("== 4. zone samples\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "samples: parse");
    n = yml_samples(KEEP, &sm);
    CHECK(n == 4, "samples: found %d", n);
    CHECK(!strcmp(sm.name[0][0], "kick.wav"), "samples: [0][0] '%s'", sm.name[0][0]);
    CHECK(!strcmp(sm.name[0][1], "Snare Hit.WAV"), "samples: [0][1] '%s'", sm.name[0][1]);
    CHECK(!strcmp(sm.name[2][7], "later.wav"), "samples: [2][7] '%s'", sm.name[2][7]);
    CHECK(!sm.name[3][0][0], "samples: empty value / channel-level key");
    CHECK(!sm.name[4][0][0], "samples: 49-char name kept");
    CHECK(strlen(sm.name[5][0]) == 47, "samples: 47-char name dropped");
    CHECK(!sm.name[7][0][0] && preset_machine(&p.ch[7]), "samples: machine channel zone dropped");
    CHECK(!sm.name[1][0][0] && !sm.name[0][2][0], "samples: phantom");
    /* The zone lines still round-trip verbatim. */
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0 && strstr(out, "      SAMPLE : Snare Hit.WAV\n") && strstr(out, "      MinVoltage : -1.00\n"),
          "samples: written back");
    kinit();
    CHECK(w > 0 && yml_parse(out, (size_t)w, &p, KEEP) == YML_OK && yml_samples(KEEP, &sm) == 4 &&
          !strcmp(sm.name[2][7], "later.wav"), "samples: reparse");
    CHECK(yml_samples(NULL, &sm) == 0 && !sm.name[0][0][0], "samples: NULL keep");
    /* Firmware: names come from zone_cfg.smp; zones without one are left out. */
    yml_sample_name = hook_name;
    kinit();
    yml_parse(src, sizeof(src) - 1, &p, KEEP);
    p.ch[0].s.zone[0].smp = 2;
    p.ch[0].s.zone[1].smp = 0;
    p.ch[2].s.zone[7].smp = 1;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0 && strstr(out, "    Zone 1 :\n      Sample : two.wav\n") && !strstr(out, "Snare Hit") &&
          !strstr(out, "kick.wav") && strstr(out, "    Zone 8 :\n      Sample : one.wav\n") &&
          !strstr(out, "later.wav"), "samples: hook");
    yml_sample_name = 0;
    printf("  ok\n");
}

static void test_sampler(void)
{
    static const char src[] =
        "Preset 1 :\n  Channel 1 :\n    Attack :  0.0123\n    Release : 99.0000\n    PlayMode : 1\n"
        "    LoopMode : 2\n    MLoopWrap : 1\n    ZonesCV : 1A\n    MReverseCV : 2A\n    SampleStart : 100\n    Reverse : 1\n    XfadeGroup : c\n"
        "    ExpFM : 0A 0.50\n    Zone 1 :\n      Sample : a.wav\n      LoopLength :    100.5000\n"
        "    Zone 2 :\n      Sample : b.wav\n      SampleStart : 12.0000\n      LoopLength : 100.0312\n"
        "      MinVoltage : -5.00\n      Side : 1\n      PitchOffset : -12.00\n      LevelOffset : -90.0\n"
        "  Channel 2 :\n    Attack : 100.0000\n    Zone 1 :\n      LoopLength : 100.0100\n      SampleEnd : 2147483647\n"
        "      SampleStart : 1.5\n";
    static struct preset p;
    static char out[1 << 16];
    const struct sampler_cfg *a, *b;
    int w;

    printf("== 4. sampler keys\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "sampler: parse");
    a = &p.ch[0].s;
    b = &p.ch[1].s;
    CHECK(a->attack == 123 && a->release == 990000 && a->play_mode == 1 && a->loop_mode == 2,
          "sampler: env/modes");
    CHECK(a->rev_cv == CV_ABS + 3 && a->zones_cv == CV_ABS && a->reverse == 1 && a->xfade == 3, "sampler: zones cv/reverse/xfade");
    CHECK(a->mod[SM_EXPFM].src == CV_REL_A && a->mod[SM_EXPFM].amt == 50, "sampler: ExpFM");
    CHECK(a->zone[0].start == 100 && a->zone[0].loop_len == 3216, "sampler: channel-level start -> zone 1");
    CHECK(a->zone[1].start == 12 && a->zone[1].loop_len == 3201 && a->zone[1].minv == -500 &&
          a->zone[1].side == 1 && a->zone[1].pitch == -1200 && a->zone[1].level == -900, "sampler: zone 2");
    CHECK(b->attack == 0 && b->zone[0].loop_len == POS_END && b->zone[0].end == POS_END && b->zone[0].start == 0,
          "sampler: kept / defaults");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "sampler: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "    Attack :  0.0123\n") && strstr(out, "    Release : 99.0000\n"), "sampler: env format");
        CHECK(strstr(out, "    Zone 1 :\n      Sample : a.wav\n      SampleStart : 100\n      LoopLength :    100.5000\n") != 0,
              "sampler: zone 1 format\n%s", out);
        CHECK(strstr(out, "      LoopLength :    100.0312\n") && strstr(out, "      LoopLength : 100.0100\n"), "sampler: loop lengths");
        CHECK(strstr(out, "      SampleStart : 1.5\n") && !strstr(out, "SampleEnd"), "sampler: verbatim / default end");
        CHECK(strstr(out, "    MLoopWrap : 1\n") && !strstr(strstr(out, "MLoopWrap") + 1, "MLoopWrap"),
              "sampler: old MLoopWrap kept verbatim");
        CHECK(strstr(out, "    ZonesCV : 1A\n    MReverseCV : 2A\n") && strstr(out, "    XfadeGroup : C\n"), "sampler: zones cv / reverse cv / xfade");
    }
    printf("  ok\n");
}

/* Machine channels: PlayMode defaults to 1-SHOT and is written only when
 * GATED; the envelope and Aliasing keys are the sampler's. */
/* Stereo/Right offsets and START DELAY: our keys, parsed, written, kept by
 * a reparse; out-of-range values are kept as lines. */
static void test_pair_keys(void)
{
    static const char src[] =
        "Preset 1 :\n  Channel 1 :\n    MStartDelay : 12.5\n    MStartDelayMod : 0B 0.50\n"
        "  Channel 2 :\n    ChannelMode : 2\n    MRightPitch : +7.00\n    MRightLevel : -1.5\n"
        "    MRightStartDelay : +0.5\n    MRightAttack : -3\n    MRightControl3 : +12\n    MRightEQGain2 : -4.5\n"
        "    MRightMixLevel : 999.0\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== pair offsets / start delay\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "pair: parse");
    CHECK(p.ch[0].s.start_delay == 125 && p.ch[0].s.mod[SM_DELAY].src == CV_REL_B && p.ch[0].s.mod[SM_DELAY].amt == 50,
          "pair: start delay %d", p.ch[0].s.start_delay);
    CHECK(p.ch[1].ofs[PO_PITCH] == 700 && p.ch[1].ofs[PO_LEVEL] == -15 && p.ch[1].ofs[PO_DELAY] == 5 &&
          p.ch[1].ofs[PO_ATTACK] == -3 && p.ch[1].ofs[PO_CTRL + 2] == 12 && p.ch[1].ofs[PO_EQGAIN + 1] == -45 &&
          p.ch[1].ofs[PO_MIX] == 0, "pair: offsets");
    CHECK(!preset_has_offsets(&p.ch[0]) && preset_has_offsets(&p.ch[1]), "pair: has offsets");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "pair: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "    MStartDelay : 12.5\n") && strstr(out, "    MStartDelayMod : 0B 0.50\n"), "pair: delay keys\n%s", out);
        CHECK(strstr(out, "    MRightPitch : +7.00\n") && strstr(out, "    MRightLevel : -1.5\n") &&
              strstr(out, "    MRightStartDelay : +0.5\n") && strstr(out, "    MRightControl3 : +12\n") &&
              strstr(out, "    MRightEQGain2 : -4.5\n") && strstr(out, "    MRightMixLevel : 999.0\n"),
              "pair: offset keys\n%s", out);
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "pair: reparse");
    }
}

/* MRightControl<n> is a control's slot. 2026.4.0 wrote it for its control order (PI-BD had HARD in
 * slot 3, now gone), so a file without MRightLayout is remapped by control name, the offset of a
 * removed control dropped, along with that control's Machine<ctl> keys; a file with the marker is
 * taken as is, and the save writes it where an offset is set. */
static void test_control_layout(void)
{
    static const char old[] =
        "Preset 1 :\n  Channel 1 :\n    Machine : PI-BD\n    MachinePTCH : 64\n    MachineDEC : 35\n"
        "    MachineHARD : 100\n    MachineHARDMod : 0B 0.50\n    MachineHAMR : 11\n    MachineTENS : 22\n"
        "    MachineDAMP : 33\n    MachineDAMPMod : 0C 0.25\n"
        "  Channel 2 :\n    ChannelMode : 2\n    MRightControl2 : -2\n    MRightControl3 : +5\n"
        "    MRightControl4 : +10\n    MRightControl5 : -20\n    MRightControl6 : -30\n"
        "  Channel 3 :\n    Machine : SID-6581\n  Channel 4 :\n    ChannelMode : 2\n    MRightControl4 : +9\n";
    static const char fresh[] =
        "Preset 1 :\n  Channel 1 :\n    Machine : PI-BD\n    MachinePTCH : 64\n"
        "  Channel 2 :\n    ChannelMode : 2\n    MRightControl3 : +5\n    MRightLayout : 1\n";
    static struct preset p, q;
    static char out[1 << 16];
    const int hamr = 2, tens = 3, damp = 4;
    const struct voice_desc *v;
    int w;

    printf("== control layout\n");
    kinit();
    CHECK(yml_parse(old, sizeof(old) - 1, &p, KEEP) == YML_OK && KEEP->used == 0, "layout: parse old, nothing kept (%u)", (unsigned)KEEP->used);
    v = voices[p.ch[0].s.zone[0].machine];
    CHECK(v && v->nparams == 5 && !strcmp(v->params[damp].name, "DAMP"), "layout: PI-BD controls");
    CHECK(p.ch[1].ofs[PO_CTRL + 1] == -2 && p.ch[1].ofs[PO_CTRL + hamr] == 10 && p.ch[1].ofs[PO_CTRL + tens] == -20 &&
          p.ch[1].ofs[PO_CTRL + damp] == -30 && p.ch[1].ofs[PO_CTRL + 5] == 0,
          "layout: old HAMR/TENS/DAMP offsets follow their controls, HARD's dropped (%d %d %d)",
          p.ch[1].ofs[PO_CTRL + hamr], p.ch[1].ofs[PO_CTRL + tens], p.ch[1].ofs[PO_CTRL + damp]);
    CHECK(p.ch[0].s.zone[0].ctrl[hamr] == 11 && p.ch[0].s.zone[0].ctrl[damp] == 33 && p.ch[0].s.zone[0].mod[damp].src != CV_OFF &&
          p.ch[0].s.zone[0].mod[hamr].src == CV_OFF, "layout: Machine<ctl> keys are by name");
    CHECK(p.ch[3].ofs[PO_CTRL + 3] == 9, "layout: a voice with no change keeps its slots");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "layout: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "    MRightLayout : 1\n") && strstr(out, "    MRightControl3 : +10\n") &&
              strstr(out, "    MRightControl4 : -20\n") && strstr(out, "    MRightControl5 : -30\n") && !strstr(out, "HARD"),
              "layout: saved in the new order with the marker\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "layout: reparse is the same");
    }
    kinit();
    CHECK(yml_parse(fresh, sizeof(fresh) - 1, &p, KEEP) == YML_OK && p.ch[1].ofs[PO_CTRL + 2] == 5 && p.ch[1].ofs[PO_CTRL + 3] == 0,
          "layout: marked file is taken as is");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "    MRightControl3 : +5\n") && strstr(out, "    MRightLayout : 1\n"), "layout: marked file saves the same");
    p.ch[1].ofs[PO_CTRL + 2] = 0;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && !strstr(out, "MRightLayout"), "layout: no control offset, no marker");
}

/* DP-WAVE SYNC and SID-6581 MSRC pick a channel. A file without MachineSources reads DP-WAVE's SYNC
 * as "previous channel" CH(n-1) (channel 1: CH8) and SID's MSRC as 2026.4.0 wrote it: MFRQ (below
 * 64) is OWN, PRCH (64 and up) the previous note on the voice, PREV; OFF and OWN stay; a file
 * with MachineSources is taken as is, and the save writes it. */
static void test_source_choice(void)
{
    static const char old[] =
        "Preset 1 :\n  Channel 1 :\n    Machine : DP-WAVE\n    MachineSYNC : 100\n    MachineSFRQ : 30\n"
        "  Channel 2 :\n    Machine : DP-WAVE\n    MachineSYNC : 60\n"
        "  Channel 3 :\n    Machine : SID-6581\n    MachineMSRC : 90\n    MachineMFRQ : 10\n"
        "  Channel 4 :\n    Machine : SID-6581\n    MachineMSRC : 20\n"
        "  Channel 5 :\n    Machine : DP-WAVE\n    MachineSYNC : 20\n"
        "  Channel 8 :\n    Machine : SID-6581\n    MachineMSRC : 64\n"
        "  Channel 6 :\n    Machine : SID-6581\n    MachineMSRC : 60\n";
    static const char fresh[] =
        "Preset 1 :\n  Channel 1 :\n    Machine : DP-WAVE\n    MachineSYNC : 100\n    MachineSources : 1\n"
        "  Channel 3 :\n    Machine : SID-6581\n    MachineMSRC : 90\n    MachineSources : 1\n";
    static struct preset p, q;
    static char out[1 << 16];
    const struct voice_desc *wv, *sid;
    int w;

    printf("== source choice\n");
    kinit();
    CHECK(yml_parse(old, sizeof(old) - 1, &p, KEEP) == YML_OK, "source: parse old");
    wv = voices[p.ch[0].s.zone[0].machine];
    sid = voices[p.ch[2].s.zone[0].machine];
    CHECK(wv && sid && voice_source_ctl(wv) == 4 && voice_source_ctl(sid) == 5, "source: voices");
    CHECK(p.ch[0].s.zone[0].ctrl[4] == param_choice_value(wv->params[4].choice, wv->params[4].src_first + 7), "source: ch1 SYNC -> CH8, got %d", p.ch[0].s.zone[0].ctrl[4]);
    CHECK(param_choice_index(wv->params[4].choice, p.ch[1].s.zone[0].ctrl[4]) == 1 && p.ch[1].s.zone[0].ctrl[4] == 60, "source: INT stays OWN");
    CHECK(p.ch[2].s.zone[0].ctrl[5] == param_choice_value(sid->params[5].choice, 1), "source: ch3 MSRC 90 (PRCH) -> PREV, got %d", p.ch[2].s.zone[0].ctrl[5]);
    CHECK(p.ch[3].s.zone[0].ctrl[5] == 20 && param_choice_index(sid->params[5].choice, 20) == 0, "source: MFRQ stays OWN");
    CHECK(p.ch[4].s.zone[0].ctrl[4] == 20 && param_choice_index(wv->params[4].choice, 20) == 0, "source: OFF stays");
    CHECK(p.ch[7].s.zone[0].ctrl[5] == param_choice_value(sid->params[5].choice, 1), "source: ch8 MSRC 64 -> PREV, got %d", p.ch[7].s.zone[0].ctrl[5]);
    CHECK(param_choice_index(sid->params[5].choice, p.ch[5].s.zone[0].ctrl[5]) == 0, "source: MSRC 60 (MFRQ) -> OWN, got %d", p.ch[5].s.zone[0].ctrl[5]);
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "source: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "    MachineSources : 1\n"), "source: marker written\n%s", out);
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "source: reparse is the same");
    }
    CHECK(yml_parse(fresh, sizeof(fresh) - 1, &p, KEEP) == YML_OK && p.ch[0].s.zone[0].ctrl[4] == 100 && p.ch[2].s.zone[0].ctrl[5] == 90,
          "source: marked file is taken as is");
    CHECK(param_choice_index(wv->params[4].choice, 100) == 2 + 2 && param_choice_index(sid->params[5].choice, 90) == 2 + 3,
          "source: 100 is CH3, 90 is CH4");
}

/* The same on machine zones: MZone<n>SYNC/MSRC migrate per zone, MachineSources marks the channel. */
static void test_source_zones(void)
{
    static const char old[] =
        "Preset 1 :\n  Channel 3 :\n    MZones : SMM\n    MZone2Source : SID-6581\n    MZone2MSRC : 90\n"
        "    MZone3Source : DP-WAVE\n    MZone3SYNC : 100\n    Zone 1 :\n      Sample : a.wav\n"
        "  Channel 1 :\n    MZones : MM\n    MZone1Source : SID-6581\n    MZone1MSRC : 20\n"
        "    MZone2Source : SID-6581\n    MZone2MSRC : 64\n";
    static const char fresh[] =
        "Preset 1 :\n  Channel 3 :\n    MZones : SMM\n    MZone2Source : SID-6581\n    MZone2MSRC : 90\n"
        "    MZone3Source : DP-WAVE\n    MZone3SYNC : 100\n    MachineSources : 1\n    Zone 1 :\n      Sample : a.wav\n";
    static struct preset p, q;
    static char out[1 << 16];
    const struct voice_desc *wv = 0, *sid = 0;
    const struct zone_cfg *z;
    int w;

    printf("== source choice in zones\n");
    for (int i = 1; i < VOICE_COUNT; i++) {
        if (voices[i] && !strcmp(voices[i]->name, "DP-WAVE")) wv = voices[i];
        if (voices[i] && !strcmp(voices[i]->name, "SID-6581")) sid = voices[i];
    }
    kinit();
    CHECK(yml_parse(old, sizeof(old) - 1, &p, KEEP) == YML_OK, "zsource: parse old");
    z = p.ch[2].s.zone;
    CHECK(!z[0].machine && voices[z[1].machine] == sid && voices[z[2].machine] == wv, "zsource: layout S M M");
    CHECK(z[1].ctrl[5] == param_choice_value(sid->params[5].choice, 1),
          "zsource: ch3 zone 2 MSRC 90 -> PREV, got %d", z[1].ctrl[5]);
    CHECK(z[2].ctrl[4] == param_choice_value(wv->params[4].choice, wv->params[4].src_first + 1),
          "zsource: ch3 zone 3 SYNC -> CH2, got %d", z[2].ctrl[4]);
    CHECK(p.ch[0].s.zone[0].ctrl[5] == 20, "zsource: MFRQ stays OWN");
    CHECK(p.ch[0].s.zone[1].ctrl[5] == param_choice_value(sid->params[5].choice, 1),
          "zsource: ch1 zone 2 MSRC 64 -> PREV, got %d", p.ch[0].s.zone[1].ctrl[5]);
    p.ch[2].s.zone[0].smp = 1;
    yml_sample_name = name_abc;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    yml_sample_name = 0;
    CHECK(w > 0, "zsource: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "MZone2MSRC : ") && strstr(out, "    MachineSources : 1\n"), "zsource: zone keys and marker\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p.ch[0], &q.ch[0], sizeof(p.ch[0])) &&
              q.ch[2].s.zone[1].machine == p.ch[2].s.zone[1].machine && q.ch[2].s.zone[2].machine == p.ch[2].s.zone[2].machine &&
              !memcmp(q.ch[2].s.zone[1].ctrl, p.ch[2].s.zone[1].ctrl, sizeof(p.ch[2].s.zone[1].ctrl)) &&
              !memcmp(q.ch[2].s.zone[2].ctrl, p.ch[2].s.zone[2].ctrl, sizeof(p.ch[2].s.zone[2].ctrl)), "zsource: reparse is the same");
    }
    kinit();
    CHECK(yml_parse(fresh, sizeof(fresh) - 1, &p, KEEP) == YML_OK && p.ch[2].s.zone[1].ctrl[5] == 90 &&
          p.ch[2].s.zone[2].ctrl[4] == 100, "zsource: marked file is taken as is");
}

/* The source choices through the voice: the channel a control picks reaches DP-WAVE (its sync
 * period follows that channel's pitch), OWN/OFF ignore the others, and the own channel, a sampler
 * and a non-pitched machine (INT32_MIN) fall back to SFRQ. */
static int sync_period(const struct voice_desc *d, unsigned sync, int32_t source)
{
    static int16_t table[WAVE_TABLES * WAVE_POINTS];
    static float cycle[1024], pick[WAVE_POINTS], y[8192];
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    static const unsigned ctl[7] = { 20, 0, 0, 0, 0, 100, 64 };
    struct wave_set ws = { WS_WAVE, WAVE_SLOTS, 1, table, NULL };
    const struct wave_voice *w = (const struct wave_voice *)d->ops;

    for (unsigned n = 0; n < WAVE_TABLES; n++) {
        wave_builtin(n % WAVE_BUILTIN, cycle);
        for (unsigned i = 0; i < WAVE_POINTS; i++) {
            pick[i] = cycle[wave_pick(i, 1024)];
        }
        wave_to_table(pick, table + n * WAVE_POINTS);
    }
    w->p.v.init(state);
    w->set_waves(state, &ws);
    w->p.set_pitch(state, 0);
    w->p.set_source(state, source);
    for (unsigned i = 0; i < 7; i++) {
        w->p.v.set_control(state, i, i == 4 ? sync : ctl[i]);
    }
    w->p.v.render(state, y, 8192);
    for (int k = 1; k <= 120; k++) {
        float err = 0, peak = 0;

        for (int t = 4096; t < 8192 - 16 * k; t++) {
            err = fmaxf(err, fabsf(y[t] - y[t + 16 * k]));
            peak = fmaxf(peak, fabsf(y[t]));
        }
        if (err < 1e-3f * peak) {
            return 16 * k;
        }
    }
    return 0;
}

static void test_source_voice(void)
{
    const struct voice_desc *d = 0;
    const struct param_choice *cc;
    int32_t cents[8], none[8];
    const int own = 3;
    int first;

    printf("== source voice\n");
    for (int i = 0; i < VOICE_COUNT; i++) {
        d = voices[i] && !strcmp(voices[i]->name, "DP-WAVE") ? voices[i] : d;
    }
    CHECK(d != 0, "source voice: DP-WAVE");
    if (!d) {
        return;
    }
    first = d->params[voice_source_ctl(d)].src_first;
    cc = d->params[voice_source_ctl(d)].choice;
    for (int i = 0; i < 8; i++) {
        cents[i] = -1200 + 300 * i;
        none[i] = INT32_MIN;
    }
    int base = sync_period(d, param_choice_value(cc, 1), INT32_MIN);
    CHECK(base > 0, "source voice: OWN period %d", base);
    for (int ctl = 0; ctl < 128; ctl++) {
        int idx = param_choice_index(cc, ctl), ch = idx - first;
        int32_t oct = voice_source(d, (unsigned)ctl, own, cents);
        int want;

        CHECK((idx >= (int)first && ch != own) == (oct != INT32_MIN), "source voice: ctl %d idx %d reach %d", ctl, idx, oct != INT32_MIN);
        CHECK(voice_source(d, (unsigned)ctl, own, none) == INT32_MIN, "source voice: ctl %d with no pitched channel", ctl);
        if (oct != INT32_MIN) {
            CHECK(fabs(oct * 1200.0 / 65536 - cents[ch]) <= 0.1, "source voice: ch %d pitch %.3f cents", ch, oct * 1200.0 / 65536);
        }
        if (ctl % 4) {
            continue;
        }
        want = idx == 0 ? -1 : oct == INT32_MIN ? base : 16 * (int)(5512.5 / (261.6256 * pow(2.0, cents[ch] / 1200.0)));
        if (want >= 0) {
            int got = sync_period(d, (unsigned)ctl, oct);

            CHECK(got == want, "source voice: ctl %d (CH%d) period %d, want %d", ctl, ch + 1, got, want);
        }
    }
    CHECK(sync_period(d, 0, voice_source(d, 0, own, cents)) == sync_period(d, 0, INT32_MIN), "source voice: OFF ignores sources");
    CHECK(sync_period(d, 20, 65536) != base, "source voice: (control) a source does change the period");
}

/* SID-6581's MSRC = PREV is the pitch of the note before (a voice's first note: its own). Checked
 * against OWN with MFRQ set to that pitch before each note: the output must be identical, whether
 * the trigger lands inside a block (replayed) or on its edge (not noise: its seed is per voice).
 * 2026.4.0's PRCH did the same. */
static void test_sid_prev(void)
{
    static const int notes[] = { 48, 32, 40, 28, 44, 44, 24 };
    const struct voice_desc *d = 0;
    const struct pitched_voice *pv;
    const mdkit_voice *v;
    int bad = 0, runs = 0;

    printf("== SID PREV\n");
    for (int i = 0; i < VOICE_COUNT; i++) {
        d = voices[i] && !strcmp(voices[i]->name, "SID-6581") ? voices[i] : d;
    }
    CHECK(d != 0, "sid prev: SID-6581");
    if (!d) {
        return;
    }
    pv = (const struct pitched_voice *)d->ops;
    v = &pv->v;
    for (int aligned = 0; aligned < 2; aligned++) {
        for (int mod = 0; mod < 128; mod += 40) {
            for (int wave = 0; wave < 100; wave += 38) {
                void *a = calloc(1, v->state_bytes), *b = calloc(1, v->state_bytes);

                v->init(a);
                v->init(b);
                for (int k = 0; k < 2; k++) {
                    void *x = k ? b : a;

                    v->set_control(x, 0, 40);
                    v->set_control(x, 3, (unsigned)wave);
                    v->set_control(x, 4, (unsigned)mod);
                }
                v->set_control(a, 5, (unsigned)param_choice_value(d->params[5].choice, 1));
                v->set_control(b, 5, 0);
                for (unsigned k = 0; k < sizeof(notes) / sizeof(notes[0]); k++) {
                    int32_t oct = (int32_t)(((int64_t)(notes[k] * 16909320) * 260096) >> 31) - 65536;

                    v->set_control(b, 6, (unsigned)notes[k ? k - 1 : 0]);
                    pv->set_pitch(a, oct);
                    pv->set_pitch(b, oct);
                    v->trigger(a);
                    v->trigger(b);
                    for (unsigned r = 0; r < 12; r++) {
                        static float oa[512], ob[512];
                        unsigned n = aligned ? 64 * (1 + r % 3) : 37 + r * 17;

                        v->render(a, oa, n);
                        v->render(b, ob, n);
                        runs++;
                        bad += !!memcmp(oa, ob, n * sizeof(float));
                    }
                }
                free(a);
                free(b);
            }
        }
    }
    CHECK(runs > 0 && !bad, "sid prev: %d of %d blocks differ from OWN at the previous note's pitch", bad, runs);
}

static void test_machine_play(void)
{
    static const char src[] =
        "Preset 1 :\n  Channel 1 :\n    Machine : TRX-BD\n"
        "  Channel 2 :\n    PlayMode : 0\n    Attack :  0.2000\n    Release :  0.0500\n    Aliasing : 100\n"
        "    AttackMod : 0B 0.50\n    AliasingMod : 0C -1.00\n    Machine : EFM-SD\n"
        "  Channel 3 :\n    PlayMode : 1\n    Machine : PI-BD\n"
        "  Channel 4 :\n    Level : -1.0\n";
    static struct preset p, p2;
    static char out[1 << 16];
    int w;

    printf("== 4b. machine play mode / envelope\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK && KEEP->used == 0, "mplay: parse");
    CHECK(preset_machine(&p.ch[0]) && p.ch[0].s.play_mode == PLAY_ONESHOT && p.ch[0].s.attack == 0, "mplay: default 1-SHOT");
    CHECK(p.ch[1].s.play_mode == PLAY_GATED && p.ch[1].s.attack == 2000 && p.ch[1].s.release == 500 &&
          p.ch[1].s.aliasing == 100 && p.ch[1].s.mod[SM_ATTACK].src == CV_REL_B &&
          p.ch[1].s.mod[SM_ALIAS].amt == -100, "mplay: gated / env / aliasing");
    CHECK(p.ch[2].s.play_mode == PLAY_ONESHOT, "mplay: explicit 1-SHOT");
    CHECK(!preset_machine(&p.ch[3]) && p.ch[3].s.play_mode == PLAY_GATED, "mplay: sample channel default GATED");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "mplay: write");
    if (w > 0) {
        out[w] = 0;
        const char *c2 = strstr(out, "Channel 2"), *c3 = strstr(out, "Channel 3");
        CHECK(c2 && c3 && !strstr(out, "PlayMode : 1"), "mplay: 1-SHOT machine omits PlayMode\n%s", out);
        CHECK(c2 && strstr(c2, "    PlayMode : 0\n") && strstr(c2, "    PlayMode : 0\n") < c3, "mplay: GATED written\n%s", out);
        CHECK(yml_parse(out, (size_t)w, &p2, KEEP) == YML_OK && !memcmp(&p, &p2, sizeof(p)), "mplay: round trip");
    }
    /* A machine picked on a sample channel takes the machine default, and back. */
    preset_set_machine(&p.ch[3], 1);
    CHECK(p.ch[3].s.play_mode == PLAY_ONESHOT, "mplay: set machine -> 1-SHOT");
    p.ch[3].s.play_mode = PLAY_GATED;
    preset_set_machine(&p.ch[3], 2);
    CHECK(p.ch[3].s.play_mode == PLAY_GATED, "mplay: machine to machine keeps");
    preset_set_machine(&p.ch[3], 0);
    CHECK(p.ch[3].s.play_mode == PLAY_GATED, "mplay: back to samples -> GATED");
    /* Sustaining (MNM) machines default to GATED; drum <-> MNM takes the new default. */
    int mm = 0;
    for (int m = 1; m < VOICE_COUNT && !mm; m++) mm = voices[m]->flags & VF_GATED ? m : 0;
    CHECK(mm, "mplay: a GATED machine");
    preset_set_machine(&p.ch[3], 1);
    preset_set_machine(&p.ch[3], mm);
    CHECK(p.ch[3].s.play_mode == PLAY_GATED, "mplay: drum -> MNM GATED");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    if (w > 0) {
        out[w] = 0;
        const char *c4 = strstr(out, "Channel 4");
        CHECK(c4 && !strstr(c4, "PlayMode"), "mplay: GATED MNM omits PlayMode\n%s", out);
        CHECK(yml_parse(out, (size_t)w, &p2, KEEP) == YML_OK && !memcmp(&p, &p2, sizeof(p)), "mplay: MNM round trip");
    }
    p.ch[3].s.play_mode = PLAY_ONESHOT;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "PlayMode : 1"), "mplay: 1-SHOT MNM written\n%s", out);
        CHECK(yml_parse(out, (size_t)w, &p2, KEEP) == YML_OK && !memcmp(&p, &p2, sizeof(p)), "mplay: MNM 1-SHOT round trip");
    }
    preset_set_machine(&p.ch[3], 1);
    CHECK(p.ch[3].s.play_mode == PLAY_ONESHOT, "mplay: MNM -> drum 1-SHOT");
    printf("  ok\n");
}

static void test_xfade(void)
{
    static const char src[] = "Preset 1 :\n  XfadeACV : 1A\n  XfadeAWidth : 2.50\n  xfadebcv : 3c\n"
                              "  XfadeCCV : Off\n  XfadeDWidth : 10.00\n  XfadeCWidth : 0.01\n";
    static struct preset p;
    static char out[1 << 16];
    int w;

    printf("== 4. crossfade keys\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK && KEEP->used == 0, "xfade: parse");
    CHECK(p.xfade_cv[0] == 1 && p.xfade_cv[1] == 9 && p.xfade_cv[2] == 0 && p.xfade_cv[3] == 0, "xfade: cv");
    CHECK(p.xfade_width[0] == 250 && p.xfade_width[1] == XFW_DEFAULT && p.xfade_width[2] == 1 &&
          p.xfade_width[3] == 1000, "xfade: width");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "xfade: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, "  XfadeACV : 1A\n  XfadeAWidth : 2.50\n  XfadeBCV : 3C\n  XfadeCWidth : 0.01\n"
                          "  XfadeDWidth : 10.00\n") != 0, "xfade: format\n%s", out);
        CHECK(!strstr(out, "XfadeBWidth") && !strstr(out, "XfadeCCV"), "xfade: defaults omitted");
    }
    kinit();
    static const char bad[] = "Preset 1 :\n  XfadeEWidth : 1.00\n  XfadeAWidth : 0.00\n  XfadeACV : 0A\n";
    CHECK(yml_parse(bad, sizeof(bad) - 1, &p, KEEP) == YML_OK &&
          KEEP->used > 0 && p.xfade_width[0] == XFW_DEFAULT && p.xfade_cv[0] == 0, "xfade: bad values kept");
    printf("  ok\n");
}

/* Tallent Edition's lines (its PRESET_FORMAT.md example, plus zone and
 * right-offset forms): read into the preset, the others kept, all written
 * back after the channels behind ExtrasFormat. */
static void test_tallent(void)
{
    static const char src[] =
        "Preset 1 :\n  Name : TALLENT\n  Channel 1 :\n    Zone 1 :\n      Sample : a.wav\n"
        "  ExtrasFormat : 3\n"
        "  EQ1 : 1 80 150 30 0 1000 -45 12 10000 0 0\n"
        "  EQCV1 : -4 100 -4 100 0 50 -4 100 -4 100 -4 100 -4 100\n"
        "  FILT1 : 1 800 55 50\n"
        "  FILT1Z1 : 6 3000 55 50\n"
        "  Grain1 : 1 800 400 20 0 0 25 50 100 0 0 -60\n"
        "  TimeLock1 : 1 3 0 -4 0\n"
        "  TimeLock2Z1 : 8\n"
        "  EQ3Z2 : 0 0 150.35 0 0 1000 20 5 10022.71 -100 0\n"
        "  FILTR2 : -1200\n"
        "  FILT4 : 1 800 55\n";
    /* Frequencies come back as their step's, whole hertz where that reads
     * back the same (Tallent's writer does the same). */
    static const char expect[] =
        "  ExtrasFormat : 3\n"
        "  EQ1 : 1 80 150 30 0 1000 -45 12 10021 0 0\n"
        "  EQCV1 : -4 100 -4 100 0 50 -4 100 -4 100 -4 100 -4 100\n"
        "  FILT1 : 1 798 55 50\n"
        "  FILT1Z1 : 6 2997 55 50\n"
        "  FILTR2 : -1200\n"
        "  EQ3Z2 : 0 0 150 0 0 1000 20 5 10021 -100 0\n"
        "  Grain1 : 1 800 400 20 0 0 25 50 100 0 0 -60\n"
        "  TimeLock1 : 1 3 0 -4 0\n"
        "  TimeLock2Z1 : 8\n"
        "  FILT4 : 1 800 55\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4. Tallent lines\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "tallent: parse");
    const struct eq_value *e = &p.ch[0].eq;
    CHECK(e->on == 1 && e->hpf == 80 && e->frequency[0] == eq_step_nearest(15000) && e->gain[0] == 30 &&
          e->gain[1] == -45 && e->q[1] == 12 && e->frequency[2] == eq_step_nearest(1000000), "tallent: EQ1");
    CHECK(e->source[2] == 0 && e->amount[2] == 50 && e->source[0] == TA_SRC_OFF, "tallent: EQCV1");
    CHECK(p.ch[0].filter.type == 1 && p.ch[0].filter.cutoff == eq_step_nearest(80000) &&
          p.ch[0].filter.resonance == 55 && !p.ch[0].filter.override, "tallent: FILT1");
    CHECK(p.ch[0].s.zone[0].filter.override && p.ch[0].s.zone[0].filter.type == 6, "tallent: FILT1Z1");
    CHECK(!p.ch[0].s.zone[1].filter.override && !p.ch[0].s.zone[0].eq.override, "tallent: zones follow");
    CHECK(p.ch[2].s.zone[1].eq.override && p.ch[2].s.zone[1].eq.gain[2] == -100 &&
          p.ch[2].s.zone[1].eq.frequency[0] == EQ_STEP_150HZ, "tallent: EQ3Z2");
    CHECK(p.ch[1].filter.right == -120 && p.ch[1].filter.type == 0, "tallent: FILTR2");
    CHECK(p.ch[3].filter.type == 0, "tallent: short FILT4 not ours");
    const struct grain_value *g = &p.ch[0].grain;
    CHECK(g->value[GRAIN_ON] == 1 && g->value[GRAIN_SIZE] == 800 && g->value[GRAIN_OVERLAP] == 400 &&
          g->value[GRAIN_SPRAY] == 20 && g->value[GRAIN_REVERSE] == 25 && g->value[GRAIN_PAN] == 50 &&
          g->value[GRAIN_SHAPE] == 100 && g->value[GRAIN_SCAN] == 0 && g->value[GRAIN_SKEW] == -60, "tallent: Grain1");
    CHECK(p.ch[1].grain.value[GRAIN_SIZE] == 600 && p.ch[1].grain.source[0] == TA_SRC_OFF, "tallent: Grain2 default");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "tallent: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, expect) != 0 && strstr(out, expect) + strlen(expect) == out + w, "tallent: lines\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "tallent: again");
    }
    kinit();
    static const char only[] = "Preset 1 :\n  Channel 2 :\n    Level : +1.0\n  Grain2 : 1 800 400 20 0 0 25 50 100 0 0 -60\n";
    CHECK(yml_parse(only, sizeof(only) - 1, &p, KEEP) == YML_OK, "tallent: grain only");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "  ExtrasFormat : 3\n  Grain2 : 1 800"), "tallent: kept lines get the format line\n%s", out);
    printf("  ok\n");
}

/* MixFX lines (the mix effects' settings as bytes): Tallent's defaults
 * with channel 1 compressed (4:1, sidechain channel 1), sends 30/25 Pre with
 * a reverb send route (CV A, +0.60), delay tempo 60 BPM. Read into
 * preset.mixfx, written last as Tallent does, after kept lines; a
 * malformed line is kept. */
/* Grain lines: Grain<c>/GrainCV<c> (clamped to the ranges), format 1's
 * Grain/GrainCV for every channel (Grain's first number the playing
 * channel), malformed ones and Grain9 kept; written per channel after the
 * EQ and filter lines, at the defaults not at all. */
static void test_grain(void)
{
    static const char src[] =
        "Preset 1 :\n  Channel 1 :\n    Level : +1.0\n"
        "  Grain : 3 300 800 0 50 25 0 100 60 50 -500 20\n"
        "  GrainCV : 0 100 -4 100 -3 -50 -4 100 2 40 -4 100 -4 100 -4 100\n"
        "  Grain2 : 1 9999 900 20 0 0 0 50 0 100 0 0\n"
        "  GrainCV4 : -4 100 -4 100 -4 100 -4 100 -4 100 -4 100 -4 100 -4 100\n"
        "  Grain5 : 1 800 400\n"
        "  Grain9 : 1 800 400 20 0 0 25 50 100 0 0 -60\n"
        "  EQ1 : 1 80 150 30 0 1000 -45 12 10000 0 0\n";
    static const char expect[] =
        "  ExtrasFormat : 3\n"
        "  EQ1 : 1 80 150 30 0 1000 -45 12 10021 0 0\n"
        "  Grain1 : 0 300 800 0 50 25 0 100 60 50 -500 20\n"
        "  GrainCV1 : 0 100 -4 100 -3 -50 -4 100 2 40 -4 100 -4 100 -4 100\n"
        "  Grain2 : 1 9999 800 20 0 0 0 50 1 100 0 0\n"
        "  GrainCV2 : 0 100 -4 100 -3 -50 -4 100 2 40 -4 100 -4 100 -4 100\n"
        "  Grain3 : 1 300 800 0 50 25 0 100 60 50 -500 20\n"
        "  GrainCV3 : 0 100 -4 100 -3 -50 -4 100 2 40 -4 100 -4 100 -4 100\n"
        "  Grain4 : 0 300 800 0 50 25 0 100 60 50 -500 20\n"
        "  Grain5 : 0 300 800 0 50 25 0 100 60 50 -500 20\n"
        "  GrainCV5 : 0 100 -4 100 -3 -50 -4 100 2 40 -4 100 -4 100 -4 100\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4a. Grain lines\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "grain: parse");
    CHECK(p.ch[2].grain.value[GRAIN_ON] == 1 && p.ch[0].grain.value[GRAIN_ON] == 0 && p.ch[7].grain.value[GRAIN_SIZE] == 300,
          "grain: format 1 into every channel");
    CHECK(p.ch[1].grain.value[GRAIN_SIZE] == 9999 && p.ch[1].grain.value[GRAIN_OVERLAP] == 800 &&
          p.ch[1].grain.value[GRAIN_SHAPE] == 1, "grain: Grain2 clamped");
    CHECK(p.ch[3].grain.source[0] == TA_SRC_OFF && p.ch[6].grain.source[0] == 0 && p.ch[6].grain.amount[2] == -50,
          "grain: routes");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "grain: write");
    if (w > 0) {
        out[w] = 0;
        const char *at = strstr(out, expect);
        CHECK(at && strstr(at, "  Grain5 : 1 800 400\n") && strstr(at, "  Grain9 : 1 800"), "grain: lines\n%s", out);
        CHECK(strstr(out, "Grain6 : 0 300") && strstr(out, "GrainCV8 :"), "grain: other channels\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "grain: again");
    }
    printf("  ok\n");
}

/* TimeLock lines: PRESET_FORMAT.md's (MIDI clock on channel 1, Beats 8 for
 * channel 2's zone 1), short lines (absent numbers 0, input Off), clamping,
 * malformed ones and TimeLock9 kept; written after the grain lines, the
 * channel's line with all five numbers once its tempo is set. */
static void test_timelock(void)
{
    static const char src[] =
        "Preset 1 :\n  Channel 1 :\n    Level : +1.0\n"
        "  ExtrasFormat : 3\n"
        "  TimeLock1 : 1 3 0 -4 0\n"
        "  TimeLock2Z1 : 8\n"
        "  TimeLock3 : 1\n"
        "  TimeLock4 : 0 4 -100 -2 24\n"
        "  TimeLock5 : 1 2\n"
        "  TimeLock6 : 1 9 5000 99 200\n"
        "  TimeLock7 : 1 2 3 4 5 6\n"
        "  TimeLock7Z9 : 4\n"
        "  TimeLock8Z2 : 300\n"
        "  TimeLock8Z3 : 2 2\n"
        "  TimeLock9 : 1\n";
    static const char expect[] =
        "  ExtrasFormat : 3\n"
        "  TimeLock1 : 1 3 0 -4 0\n"
        "  TimeLock2Z1 : 8\n"
        "  TimeLock3 : 1\n"
        "  TimeLock4 : 0 4 -100 -2 24\n"
        "  TimeLock5 : 1 2 0 -4 0\n"
        "  TimeLock6 : 1 4 3000 23 96\n"
        "  TimeLock8Z2 : 128\n"
        "  TimeLock7 : 1 2 3 4 5 6\n"
        "  TimeLock7Z9 : 4\n"
        "  TimeLock8Z3 : 2 2\n"
        "  TimeLock9 : 1\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4c. TimeLock lines\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "timelock: parse");
    const struct timelock_value *t = &p.ch[0].tl;
    CHECK(t->on == 1 && t->tempo == TIME_LOCK_TEMPO_MIDI && t->speed == 0 && t->input == TA_SRC_OFF && t->ppqn == 0,
          "timelock: TimeLock1");
    CHECK(p.ch[1].s.zone[0].beats == 8 && !p.ch[1].tl.on && !p.ch[1].s.zone[1].beats, "timelock: TimeLock2Z1");
    CHECK(p.ch[2].tl.on && !p.ch[2].tl.tempo && p.ch[2].tl.input == TA_SRC_OFF, "timelock: short line");
    t = &p.ch[3].tl;
    CHECK(!t->on && t->tempo == TIME_LOCK_TEMPO_CV && t->speed == -100 && t->input == -2 && t->ppqn == 24,
          "timelock: TimeLock4");
    t = &p.ch[5].tl;
    CHECK(t->tempo == 4 && t->speed == 3000 && t->input == 23 && t->ppqn == 96, "timelock: clamped");
    CHECK(!p.ch[6].tl.on && p.ch[7].s.zone[1].beats == 128 && !p.ch[7].s.zone[2].beats, "timelock: malformed kept");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "timelock: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, expect) != 0 && strstr(out, expect) + strlen(expect) == out + w, "timelock: lines\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "timelock: again");
    }
    printf("  ok\n");
}

static void test_mixfx(void)
{
    static const char lines[] =
        "  MixFX1 : 1 4 20 4 3 0 0 100 1 0 20 4 3 0 0 100\n"
        "  MixFX2 : 0 0 20 4 3 0 0 100 0 0 20 4 3 0 0 100\n"
        "  MixFX3 : 0 0 20 4 3 0 0 100 0 0 20 4 3 0 0 100\n"
        "  MixFX4 : 0 0 20 4 3 0 0 100 0 0 20 4 3 0 0 100\n"
        "  MixFX5 : 0 0 20 4 3 0 0 100 0 30 0 0 0 0 0 0\n"
        "  MixFX6 : 0 25 0 0 0 0 0 0 0 1 25 20 80 40 50 5\n"
        "  MixFX7 : 45 3 2 80 29 253 60 252 0 252 0 252 0 252 0 252\n"
        "  MixFX8 : 0 252 0 252 0 252 0 252 0 252 0 252 0 252 0 252\n"
        "  MixFX9 : 0 252 0 252 0 252 0 252 0 252 0 252 0 252 0 252\n"
        "  MixFX10 : 0 252 0 252 0 252 0 252 0 1 0 0 0 0 0 0\n";
    static const char src_head[] = "Preset 1 :\n  Name : MIXFX\n  Channel 1 :\n    Level : +1.0\n";
    static char src[4096], expect[4096];
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4b. MixFX lines\n");
    snprintf(src, sizeof(src), "%s  ExtrasFormat : 3\n  MixFX12 : 1 2 3\n  TimeLock1 : 1 3 0 -4 0\n%s", src_head, lines);
    snprintf(expect, sizeof(expect), "  ExtrasFormat : 3\n  TimeLock1 : 1 3 0 -4 0\n  MixFX12 : 1 2 3\n%s", lines);
    kinit();
    CHECK(yml_parse(src, strlen(src), &p, KEEP) == YML_OK, "mixfx: parse");
    CHECK(p.mixfx[0] == 1 && p.mixfx[1] == 4 && p.mixfx[8] == 1 && p.mixfx[73] == 30 && p.mixfx[81] == 25 &&
          p.mixfx[89] == 1 && p.mixfx[100] == 29 && p.mixfx[101] == 253 && p.mixfx[102] == 60 && p.mixfx[153] == 1 &&
          p.mixfx[160] == 0 && p.mixfx[176] == 0, "mixfx: bytes");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    CHECK(w > 0, "mixfx: write");
    if (w > 0) {
        out[w] = 0;
        CHECK(strstr(out, expect) != 0 && strstr(out, expect) + strlen(expect) == out + w, "mixfx: lines\n%s", out);
        kinit();
        CHECK(yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "mixfx: again");
    }
    kinit();
    static const char only[] = "Preset 1 :\n  Channel 1 :\n    Level : +1.0\n  MixFX16 : 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 7\n";
    CHECK(yml_parse(only, sizeof(only) - 1, &p, KEEP) == YML_OK && p.mixfx[255] == 7, "mixfx: last line");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "  ExtrasFormat : 3\n  MixFX16 : 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 7\n"), "mixfx: format line\n%s", out);
    kinit();
    static const char dclk[] = "Preset 1 :\n  Channel 1 :\n    Level : +1.0\n  MixFX11 : 0 210 24 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    CHECK(yml_parse(dclk, sizeof(dclk) - 1, &p, KEEP) == YML_OK && p.mixfx[161] == 210 && p.mixfx[162] == 24, "mixfx: CV CLOCK bytes");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "  MixFX11 : 0 210 24 0 0 0 0 0 0 0 0 0 0 0 0 0\n"), "mixfx: CV CLOCK line\n%s", out);
    kinit();
    static const char none[] = "Preset 1 :\n  Channel 1 :\n    Level : +1.0\n  MixFX3 : 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    CHECK(yml_parse(none, sizeof(none) - 1, &p, KEEP) == YML_OK, "mixfx: zeros");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && !strstr(out, "MixFX") && !strstr(out, "ExtrasFormat"), "mixfx: all zero is the defaults, unwritten\n%s", out);
    printf("  ok\n");
}

/* The mix reverb's unit and program (ours): written when not the DEP-5's. */
static void test_reverb_unit(void)
{
    static const char src[] = "Preset 1 :\n  ReverbUnit : 80\n  ReverbProgram : 170\n  Channel 1 :\n    Level : +1.0\n";
    static const char bad[] = "Preset 1 :\n  ReverbUnit : 71\n  ReverbProgram : 0\n  Channel 1 :\n    Level : +1.0\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4c. ReverbUnit, ReverbProgram\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK && p.reverb_unit == REVERB_80 && p.reverb_program == 170,
          "reverb: parse");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "  ReverbUnit : 80\n  ReverbProgram : 170\n"), "reverb: lines\n%s", out);
    kinit();
    CHECK(w > 0 && yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "reverb: again");
    kinit();
    CHECK(yml_parse(bad, sizeof(bad) - 1, &p, KEEP) == YML_OK && !p.reverb_unit && !p.reverb_program, "reverb: bad");
    p.reverb_unit = 0;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && !strstr(out, "  ReverbUnit : 80"), "reverb: DEP-5 unwritten\n%s", out);
    {
        static const char s70[] = "Preset 1 :\n  ReverbUnit : 70\n  ReverbProgram : 21\n  ReverbRtMid : 12\n"
                                  "  ReverbRtMidMod : 1A 0.50\n  Channel 1 :\n    Level : +1.0\n";
        kinit();
        CHECK(yml_parse(s70, sizeof(s70) - 1, &p, KEEP) == YML_OK && p.reverb_unit == REVERB_70 &&
                  p.reverb_program == 21 && p.reverb_edit[R70_E_RTMID] == 12 &&
                  p.reverb_route[R70_E_RTMID].source == 0 && p.reverb_route[R70_E_RTMID].amount == 50,
              "reverb 70: parse");
        w = yml_write(&p, KEEP, 1, out, sizeof(out));
        out[w > 0 ? w : 0] = 0;
        CHECK(w > 0 && strstr(out, "  ReverbUnit : 70\n  ReverbProgram : 21\n  ReverbRtMid : 12\n  ReverbRtMidMod : 1A"),
              "reverb 70: lines\n%s", out);
        kinit();
        CHECK(w > 0 && yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "reverb 70: again");
    }
    printf("  ok\n");
}

/* The 80's edits and their CV routes: Reverb<key>, Reverb<key>Mod. */
static void test_reverb_edits(void)
{
    static const char src[] = "Preset 1 :\n  ReverbUnit : 80\n  ReverbProgram : 170\n  ReverbMidRt : 40\n"
                              "  ReverbAdjust : 0\n  ReverbMidRtMod : 3B -0.50\n  ReverbFXMixMod : 8C 1.00\n"
                              "  ReverbSizeMod : A 0.50\n  ReverbBogus : 3\n  Channel 1 :\n    Level : +1.0\n";
    static struct preset p, q;
    static char out[1 << 16];
    int w;

    printf("== 4d. Reverb edits and routes\n");
    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "reverb edits: parse");
    CHECK(p.reverb_edit[R80_E_MIDRT] == 40 && p.reverb_edit[R80_E_ADJUST] == 0 && p.reverb_edit[R80_E_SIZE] == -1,
          "reverb edits: values");
    CHECK(p.reverb_route[R80_E_MIDRT].source == 7 && p.reverb_route[R80_E_MIDRT].amount == -50 &&
          p.reverb_route[R80_E_FXMIX].source == 23 && p.reverb_route[R80_E_FXMIX].amount == 100 &&
          p.reverb_route[R80_E_SIZE].source == TA_SRC_OFF && p.reverb_route[R80_E_ADJUST].source == TA_SRC_OFF,
          "reverb edits: routes");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "  ReverbAdjust : 0\n") && strstr(out, "  ReverbMidRt : 40\n  ReverbMidRtMod : 3B -0.50\n") &&
          strstr(out, "  ReverbFXMixMod : 8C 1.00\n") && !strstr(out, "ReverbSize :"),
          "reverb edits: lines\n%s", out);
    CHECK(strstr(out, "ReverbSizeMod : A 0.50") && strstr(out, "ReverbBogus : 3"), "reverb edits: kept\n%s", out);
    kinit();
    CHECK(w > 0 && yml_parse(out, (size_t)w, &q, KEEP) == YML_OK && !memcmp(&p, &q, sizeof(p)), "reverb edits: again");
    printf("  ok\n");
}

/* Stock's own save: every line we write is one stock wrote, and back. */
static void test_exact(const char *path)
{
    static struct preset p;
    static char out[1 << 16];
    static char la[MAXL][160], lb[MAXL][160];
    size_t n;
    char *b = slurp(path, &n);
    int w, na = 0, nb = 0;

    if (!b) return;
    printf("== 4. exact lines of %s\n", path);
    kinit();
    CHECK(yml_parse(b, n, &p, KEEP) == YML_OK, "exact: parse");
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    for (size_t i = 0, s0 = 0; i < n; i++)
        if (b[i] == '\n') { snprintf(la[na++], 160, "%.*s", (int)(i - s0), b + s0); s0 = i + 1; }
    for (int i = 0, s0 = 0; i < w; i++)
        if (out[i] == '\n') { snprintf(lb[nb++], 160, "%.*s", i - s0, out + s0); s0 = i + 1; }
    qsort(la, (size_t)na, 160, cmpl);
    qsort(lb, (size_t)nb, 160, cmpl);
    CHECK(na == nb, "exact: %d vs %d lines", na, nb);
    for (int i = 0; i < na && i < nb; i++) CHECK(!strcmp(la[i], lb[i]), "exact: '%s' vs '%s'", la[i], lb[i]);
    free(b);
    printf("  ok\n");
}

struct mem { const uint8_t *p; uint32_t n; };

static uint32_t mem_read(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    struct mem *m = ctx;
    if (off >= m->n) return 0;
    if (n > m->n - off) n = m->n - off;
    memcpy(buf, m->p + off, n);
    return n;
}

static size_t put32(uint8_t *o, uint32_t v) { o[0] = v; o[1] = v >> 8; o[2] = v >> 16; o[3] = v >> 24; return 4; }
static size_t put16(uint8_t *o, uint32_t v) { o[0] = v; o[1] = v >> 8; return 2; }

/* RIFF with an optional chunk before fmt; returns the length. */
static size_t mkwav(uint8_t *o, int tag, int ch, uint32_t rate, int bits, int ext, int ext_tag,
                    uint32_t data_len, uint32_t claim, const char *pre, uint32_t pre_len)
{
    size_t n = 12;
    int ba = ch * bits / 8;

    memcpy(o, "RIFF", 4);
    memcpy(o + 8, "WAVE", 4);
    if (pre) {
        memcpy(o + n, pre, 4);
        n += 4;
        n += put32(o + n, pre_len);
        if (pre_len < 4096) {   /* else the size is a lie */
            memset(o + n, 'x', pre_len);
            n += pre_len + (pre_len & 1);
        }
    }
    memcpy(o + n, "fmt ", 4);
    n += 4;
    n += put32(o + n, ext ? 40 : 16);
    n += put16(o + n, ext ? 0xfffe : tag);
    n += put16(o + n, ch);
    n += put32(o + n, rate);
    n += put32(o + n, rate * ba);
    n += put16(o + n, ba);
    n += put16(o + n, bits);
    if (ext) {
        static const uint8_t tail[14] = { 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71 };
        n += put16(o + n, 22);
        n += put16(o + n, bits);
        n += put32(o + n, 3);
        n += put16(o + n, ext_tag);
        memcpy(o + n, tail, 14);
        n += 14;
    }
    memcpy(o + n, "data", 4);
    n += 4;
    n += put32(o + n, claim);
    for (uint32_t i = 0; i < data_len; i++) o[n++] = (uint8_t)i;
    put32(o + 4, (uint32_t)n - 8);
    return n;
}

static const char *parse(const uint8_t *b, size_t n, struct wav_info *w)
{
    struct mem m = { b, (uint32_t)n };
    return wav_parse(mem_read, &m, (uint32_t)n, w);
}

static void test_wav(void)
{
    static uint8_t b[1 << 16];
    struct wav_info w;
    const char *e;
    size_t n;
    static const struct { int tag, ch, bits, ext, ext_tag; const char *want; } cases[] = {
        { 1, 1, 8, 0, 0, 0 }, { 1, 2, 16, 0, 0, 0 }, { 1, 1, 24, 0, 0, 0 }, { 1, 2, 32, 0, 0, 0 },
        { 3, 1, 32, 0, 0, 0 }, { 0, 2, 24, 1, 1, 0 }, { 0, 2, 32, 1, 3, 0 }, { 0, 1, 16, 1, 1, 0 },
        { 3, 2, 64, 0, 0, "UNSUPPORTED FORMAT" }, { 2, 1, 4, 0, 0, "UNSUPPORTED FORMAT" },
        { 1, 3, 16, 0, 0, "TOO MANY CHANNELS" }, { 1, 1, 12, 0, 0, "UNSUPPORTED BITS" },
        { 0, 1, 16, 1, 2, "UNSUPPORTED FORMAT" },
    };

    printf("== 4. wav headers\n");
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int ba = cases[i].ch * cases[i].bits / 8;
        n = mkwav(b, cases[i].tag, cases[i].ch, 44100, cases[i].bits, cases[i].ext, cases[i].ext_tag,
                  ba * 100u, ba * 100u, 0, 0);
        e = parse(b, n, &w);
        if (cases[i].want) {
            CHECK(e && !strcmp(e, cases[i].want), "wav case %u: got %s", i, e ? e : "ok");
        } else {
            CHECK(!e && w.frames == 100 && w.channels == cases[i].ch && w.bits == cases[i].bits &&
                  w.rate == 44100 && w.block == ba && w.data_len == ba * 100u &&
                  w.is_float == (cases[i].tag == 3 || cases[i].ext_tag == 3) && w.data_off == n - ba * 100u,
                  "wav case %u: %s", i, e ? e : "fields");
        }
    }
    /* Odd-sized chunk before fmt (padded), odd data length (partial frame dropped). */
    n = mkwav(b, 1, 2, 48000, 16, 0, 0, 403, 403, "LIST", 27);
    e = parse(b, n, &w);
    CHECK(!e && w.frames == 100 && w.data_off == 12 + 8 + 28 + 24 + 8, "wav: odd chunk %s off %u", e ? e : "", w.data_off);
    /* Data claims more than the file holds: clipped. */
    n = mkwav(b, 1, 1, 48000, 16, 0, 0, 1000, 5000, 0, 0);
    e = parse(b, n, &w);
    CHECK(!e && w.frames == 500, "wav: clip %s %u", e ? e : "", w.frames);
    /* Chunks after the data chunk, and a huge unknown chunk size. */
    n = mkwav(b, 1, 1, 48000, 16, 0, 0, 1000, 1000, 0, 0);
    memcpy(b + n, "cue ", 4); put32(b + n + 4, 0xffffffffu); n += 8;
    CHECK(!parse(b, n, &w) && w.frames == 500, "wav: trailing chunk");
    n = mkwav(b, 1, 1, 48000, 16, 0, 0, 1000, 1000, "junk", 0xfffffff0u);
    CHECK(parse(b, n, &w) != 0, "wav: huge pre-chunk accepted");
    /* No data / empty data / not RIFF / not WAVE / short files. */
    n = mkwav(b, 1, 1, 48000, 16, 0, 0, 0, 0, 0, 0);
    e = parse(b, n, &w);
    CHECK(e && !strcmp(e, "EMPTY WAV"), "wav: empty %s", e ? e : "ok");
    n = mkwav(b, 1, 1, 48000, 16, 0, 0, 100, 100, 0, 0);
    memcpy(b, "RIFX", 4);
    CHECK(parse(b, n, &w) != 0, "wav: RIFX");
    memcpy(b, "RIFF", 4);
    memcpy(b + 8, "AVI ", 4);
    CHECK(parse(b, n, &w) != 0, "wav: AVI");
    memcpy(b + 8, "WAVE", 4);
    for (size_t l = 0; l < n; l++) {
        e = parse(b, l, &w);
        CHECK(e || (w.data_off + w.data_len <= l && w.frames), "wav: truncated at %zu", l);
    }
    /* Block align that doesn't match. */
    n = mkwav(b, 1, 2, 48000, 16, 0, 0, 100, 100, 0, 0);
    put16(b + 12 + 8 + 12, 3);
    CHECK(parse(b, n, &w) != 0, "wav: block align");
    /* Random garbage and bit flips never crash and never yield out-of-file data. */
    {
        uint8_t m[600];
        size_t base = mkwav(b, 1, 2, 48000, 24, 1, 1, 300, 300, "LIST", 9);
        for (int i = 0; i < 200000; i++) {
            size_t l = i & 1 ? rnd(sizeof(m)) : base;
            if (i & 1) {
                for (size_t k = 0; k < l; k++) m[k] = (uint8_t)rnd(256);
                if (rnd(2)) memcpy(m, "RIFF\0\0\0\0WAVE", l < 12 ? l : 12);
            } else {
                memcpy(m, b, base);
                for (unsigned k = 0, nf = 1 + rnd(6); k < nf; k++) m[rnd((unsigned)base)] = (uint8_t)rnd(256);
            }
            e = parse(m, l, &w);
            CHECK(e || (w.frames && w.data_off + w.data_len <= l && w.channels >= 1 && w.channels <= 2),
                  "wav fuzz %d", i);
        }
    }
    printf("  ok\n");
}


/* Writer output parses back to the same format and carries the frames. */
static void test_wav_write(void)
{
    static uint8_t b[1 << 14];
    static const struct { int ch, bits, flt; } cases[] = {
        { 1, 8, 0 }, { 2, 8, 0 }, { 1, 16, 0 }, { 2, 16, 0 }, { 1, 24, 0 }, { 2, 24, 0 }, { 1, 32, 0 },
        { 2, 32, 0 }, { 1, 32, 1 }, { 2, 32, 1 },
    };

    printf("== 5. wav writer\n");
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (uint32_t frames = 1; frames <= 7; frames += 2) {
            struct wav_info w = { 0 }, r;
            uint32_t hl, n, pad;
            const char *e;

            w.rate = 44100 + i * 1000;
            w.channels = (uint8_t)cases[i].ch;
            w.bits = (uint8_t)cases[i].bits;
            w.block = (uint8_t)(cases[i].ch * cases[i].bits / 8);
            w.is_float = (uint8_t)cases[i].flt;
            w.frames = frames;
            hl = wav_header(b, &w);
            n = frames * w.block;
            pad = n & 1;
            for (uint32_t k = 0; k < n; k++) b[hl + k] = (uint8_t)(k * 7 + 1);
            if (pad) b[hl + n] = 0;
            e = parse(b, hl + n + pad, &r);
            CHECK(!e && r.rate == w.rate && r.channels == w.channels && r.bits == w.bits && r.block == w.block &&
                  r.is_float == w.is_float && r.frames == frames && r.data_off == hl && r.data_len == n,
                  "wav write %u/%u: %s", i, frames, e ? e : "fields");
            CHECK((uint32_t)(b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24) == hl + n + pad - 8,
                  "wav write %u/%u: RIFF size", i, frames);
            CHECK(hl <= WAV_HEADER_MAX && !(hl & 1), "wav write %u: header %u", i, hl);
        }
    }
    printf("  ok\n");
}

static uint32_t xr = 12345;
static uint32_t xrnd(void) { xr = xr * 1664525u + 1013904223u; return xr >> 8; }

/* Decaying noise bursts at known positions over a quiet tone and noise. */
static void burst_signal(int32_t *l, int32_t *r, uint32_t len, const uint32_t *at, int nb, int tone)
{
    for (uint32_t i = 0; i < len; i++) {
        double v = tone ? 0.02 * sin(i * 0.05) : 0.0;
        v += ((int32_t)(xrnd() & 0xff) - 128) / 128.0 * 0.001;
        for (int k = 0; k < nb; k++) {
            if (i >= at[k] && i < at[k] + 6000) {
                v += (((int32_t)(xrnd() & 0xffff) - 32768) / 32768.0) * 0.8 * exp(-(double)(i - at[k]) / 1500.0);
            }
        }
        l[i] = (int32_t)(v * 2147483647.0);
        r[i] = r == l ? l[i] : (int32_t)(v * 0.5 * 2147483647.0);
    }
}

static void test_ops(void)
{
    static int32_t l[96000], r[96000];
    static const uint32_t at[] = { 5000, 22000, 31000, 60000, 73000 };
    uint32_t b[9];

    printf("== 6. slices and trim\n");
    slices_equal(100, 1100, 4, b);
    CHECK(b[0] == 100 && b[1] == 350 && b[2] == 600 && b[3] == 850 && b[4] == 1100, "equal slices");
    slices_equal(0, 7, 3, b);
    CHECK(b[0] == 0 && b[3] == 7 && b[1] < b[2] && b[2] < b[3], "equal slices odd");
    for (int tone = 0; tone < 2; tone++) {
        for (int st = 0; st < 2; st++) {
            burst_signal(l, st ? r : l, 96000, at, 5, tone);
            slices_chop(l, st ? r : l, 0, 96000, 48000, 6, b);
            CHECK(b[0] == 0 && b[6] == 96000, "chop ends");
            for (int k = 0; k < 5; k++) {
                CHECK(b[k + 1] >= at[k] - 300 && b[k + 1] <= at[k] + 100, "chop tone %d st %d: onset %d at %u (want %u)",
                      tone, st, k, b[k + 1], at[k]);
            }
            slices_chop(l, st ? r : l, 0, 96000, 48000, 3, b);
            CHECK(b[1] > 0 && b[2] > b[1] && b[3] == 96000, "chop 3");
            {
                int ok = 0;
                for (int k = 0; k < 5; k++) ok += b[1] >= at[k] - 300 && b[1] <= at[k] + 100;
                CHECK(ok, "chop 3: first point on an onset (%u)", b[1]);
            }
            slices_chop(l, st ? r : l, 2000, 90000, 48000, 8, b);
            CHECK(b[0] == 2000 && b[8] == 90000, "chop 8 ends");
            for (int k = 0; k < 8; k++) CHECK(b[k + 1] >= b[k] + 4, "chop 8 order");
        }
    }
    memset(l, 0, sizeof(l));
    slices_chop(l, l, 0, 96000, 48000, 4, b);
    CHECK(b[1] == 24000 && b[2] == 48000 && b[3] == 72000, "chop silence = equal");
    slices_chop(l, l, 10, 60, 48000, 8, b);
    CHECK(b[0] == 10 && b[8] == 60, "chop tiny");
    {
        struct zone_cfg z;

        zone_defaults(&z);
        z.start = 300; z.end = 900; z.loop_start = 400; z.loop_len = 100 * 32;
        zone_trim(&z, 300, 900, 1000);
        CHECK(z.start == 0 && z.end == POS_END && z.loop_start == 100 && z.loop_len == 100 * 32, "trim both");
        zone_defaults(&z);
        z.start = 300; z.end = 800; z.loop_start = 100;
        zone_trim(&z, 300, 1000, 1000);
        CHECK(z.start == 0 && z.end == 500 && z.loop_start == 0 && z.loop_len == POS_END, "trim start: %u %u %u %u",
              z.start, z.end, z.loop_start, z.loop_len);
        zone_defaults(&z);
        z.start = 100; z.loop_start = 50; z.loop_len = 400 * 32;
        zone_trim(&z, 0, 300, 1000);
        CHECK(z.start == 100 && z.end == POS_END && z.loop_start == 50 && z.loop_len == POS_END, "trim end");
        zone_defaults(&z);
        z.start = 800; z.end = 900;
        zone_trim(&z, 0, 500, 1000);
        CHECK(z.start == 499 && z.end == POS_END, "trim outside");
    }
    printf("  ok\n");
}

/* A stereo pair as tmp/srmirror/mkfold2.py: master ch1 zones stA/stB/stC
 * (smp 1/2/3) at +2/-1/-5 V, starts 100/200/300; ch2 Stereo/Right with the
 * R sides at +3/+1/-5 V, starts 1100/1200/1300 (rn zones). */
static void pair_setup(struct preset *p, int rn)
{
    static const int16_t mv[2][3] = { { 200, -100, -500 }, { 300, 100, -500 } };

    preset_init(p);
    p->ch[1].mode = MODE_STEREO;
    for (int c = 0; c < 2; c++) {
        p->ch[c].s.range = ZR_SPLIT;
        for (int z = 0; z < (c ? rn : 3); z++) {
            struct zone_cfg *zc = &p->ch[c].s.zone[z];
            zc->smp = (uint16_t)(z + 1);
            zc->side = (uint8_t)c;
            zc->start = (uint32_t)(c * 1000 + (z + 1) * 100);
            zc->minv = z + 1 == (c ? rn : 3) ? -500 : mv[c][z];
        }
    }
}

static const char *pair_name(unsigned smp)
{
    static const char *const n[] = { "stA.wav", "stB.wav", "stC.wav", "mono1.wav", "mono2.wav" };
    return smp >= 1 && smp <= 5 ? n[smp - 1] : 0;
}

/* Save -> reload keeps both sides' zone lists (names mapped back to smp). */
static void pair_roundtrip(const char *what, const struct preset *p)
{
    static struct preset q;
    static struct yml_samples sm;
    static char out[1 << 16];
    int w, ok = 1;

    yml_sample_name = pair_name;
    kinit();
    w = yml_write(p, KEEP, 1, out, sizeof(out));
    yml_sample_name = 0;
    kinit();
    CHECK(w > 0 && yml_parse(out, (size_t)w, &q, KEEP) == YML_OK, "%s: reparse", what);
    yml_samples(KEEP, &sm);
    for (int c = 0; c < 2; c++) {
        for (int z = 0; z < ZONES; z++) {
            unsigned s = 0;
            for (unsigned k = 1; k <= 5; k++) {
                s = !strcmp(sm.name[c][z], pair_name(k)) ? k : s;
            }
            q.ch[c].s.zone[z].smp = (uint16_t)s;
            ok &= !memcmp(&q.ch[c].s.zone[z], &p->ch[c].s.zone[z], sizeof(struct zone_cfg));
        }
        ok &= q.ch[c].mode == p->ch[c].mode;
    }
    CHECK(ok, "%s: pair differs after save/reload", what);
}

static const char *wave_name(unsigned smp)
{
    static const char *const n[] = { "a.wav", "Two Cycles.wav", "c.wav", "d.wav", "e.wav", "pad, warm.wav", " lead.wav" };
    static char longname[YML_SAMPLE_LEN + 1];

    if (smp >= 100) {
        snprintf(longname, sizeof(longname), "wave-%03u-%.*s.wav", smp, 33, "0123456789012345678901234567890123456789");
        return longname;
    }
    return smp >= 1 && smp <= 7 ? n[smp - 1] : 0;
}

/* The Waves key: read from the text (yml_parse drops it), written from the list (wrapped, a name with a
 * comma quoted), and read back to the same names; the list is never cut short. */
static void test_waves(void)
{
    static const char src[] =
        "Preset 1 :\n  Name : W\n  Channel 1 :\n    Machine : DP-DDRW\n    Waves : a.wav, Two Cycles.wav\n"
        "    Waves : c.wav\n  Channel 2 :\n    Waves : d.wav,e.wav ,,  \n    Zone 1 :\n      Waves : zone.wav\n";
    static struct preset p, q;
    static struct yml_waves wv;
    static char out[1 << 16], out2[1 << 20];
    int w;

    kinit();
    CHECK(yml_parse(src, sizeof(src) - 1, &p, KEEP) == YML_OK, "waves: parse");
    yml_sample_name = 0;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && !strstr(out, "a.wav") && !strstr(out, "d.wav"), "waves: not kept as lines");
    CHECK(yml_parse_waves(src, sizeof(src) - 1, &wv) == 5 && !strcmp(wv.name[0][0], "a.wav") &&
          !strcmp(wv.name[0][1], "Two Cycles.wav") && !strcmp(wv.name[0][2], "c.wav") && !strcmp(wv.name[1][0], "d.wav") &&
          !strcmp(wv.name[1][1], "e.wav") && wv.count[0] == 3 && wv.count[1] == 2 && !wv.lost, "waves: names");
    CHECK(yml_parse_waves(NULL, 0, &wv) == 0 && !wv.count[0], "waves: no text");
    /* The firmware's hook: names from the list's indices; the key written once, wrapped. */
    yml_sample_name = wave_name;
    p.ch[0].nwave_files = 4;
    p.ch[0].wave_files[0] = 3;
    p.ch[0].wave_files[1] = 99;
    p.ch[0].wave_files[2] = 2;
    p.ch[0].wave_files[3] = 5;
    p.ch[1].nwave_files = 0;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "    Waves : c.wav, \"\", Two Cycles.wav, e.wav\n") && !strstr(out, "d.wav") && !strstr(out, "a.wav"),
          "waves: written from the list, a slot with no name kept as \"\"");
    CHECK(yml_parse_waves(out, (size_t)w, &wv) == 4 && wv.count[0] == 4 && !wv.name[0][1][0] && !strcmp(wv.name[0][3], "e.wav"),
          "waves: reparse keeps every slot");
    /* A comma, or a space at an edge, in a name. */
    p.ch[0].nwave_files = 4;
    p.ch[0].wave_files[0] = 6;
    p.ch[0].wave_files[1] = 1;
    p.ch[0].wave_files[2] = 7;
    p.ch[0].wave_files[3] = 2;
    w = yml_write(&p, KEEP, 1, out, sizeof(out));
    out[w > 0 ? w : 0] = 0;
    CHECK(w > 0 && strstr(out, "    Waves : \"pad, warm.wav\", a.wav, \" lead.wav\", Two Cycles.wav\n"), "waves: a comma and an edge space are quoted");
    CHECK(yml_parse_waves(out, (size_t)w, &wv) == 4 && !strcmp(wv.name[0][0], "pad, warm.wav") && !strcmp(wv.name[0][1], "a.wav") &&
          !strcmp(wv.name[0][2], " lead.wav") && !strcmp(wv.name[0][3], "Two Cycles.wav"),
          "waves: comma and edge-space names round trip");
    /* Every channel at the limit, every name at the longest: nothing is lost, in the kept pool or the list. */
    memset(&p.ch[0].wave_files, 0, sizeof(p.ch[0].wave_files));
    for (int c = 0; c < CHANNELS; c++) {
        p.ch[c].nwave_files = WAVE_FILES_MAX;
        for (unsigned i = 0; i < WAVE_FILES_MAX; i++) {
            p.ch[c].wave_files[i] = (uint16_t)(100 + c * WAVE_FILES_MAX + i);
        }
    }
    kinit();
    w = yml_write(&p, KEEP, 1, out2, sizeof(out2));
    out2[w > 0 ? w : 0] = 0;
    {
        size_t longest = 0, at = 0;
        for (const char *l = out2; *l; l++) {
            at = *l == '\n' ? 0 : at + 1;
            longest = at > longest ? at : longest;
        }
        CHECK(w > 0 && longest < 255, "waves: lines stay short (%zu)", longest);
    }
    kinit();
    CHECK(yml_parse(out2, (size_t)w, &q, KEEP) == YML_OK && KEEP->lost == 0 && KEEP->used < 2000, "waves: the kept pool is not used (%u)", KEEP->used);
    CHECK(yml_parse_waves(out2, (size_t)w, &wv) == CHANNELS * WAVE_FILES_MAX && !wv.lost, "waves: 8 x 64 names read, %d", yml_parse_waves(out2, (size_t)w, &wv));
    {
        int same = 1;

        for (int c = 0; c < CHANNELS; c++) {
            for (unsigned i = 0; i < WAVE_FILES_MAX; i++) {
                same &= !strcmp(wv.name[c][i], wave_name(100 + c * WAVE_FILES_MAX + i));
            }
        }
        CHECK(same, "waves: 8 x 64 long names read back in order");
    }
    /* One more than the limit is refused visibly: counted, not silently cut. */
    {
        static char big[1 << 14];
        size_t n = (size_t)snprintf(big, sizeof(big), "Preset 1 :\n  Channel 1 :\n    Waves :");

        for (int i = 0; i < WAVE_FILES_MAX + 1; i++) {
            n += (size_t)snprintf(big + n, sizeof(big) - n, "%s f%d.wav", i ? "," : "", i);
        }
        n += (size_t)snprintf(big + n, sizeof(big) - n, "\n");
        CHECK(yml_parse_waves(big, n, &wv) == WAVE_FILES_MAX && wv.lost == 1 && wv.count[0] == WAVE_FILES_MAX, "waves: 65 names: %u lost", wv.lost);
    }
    /* A name over 47 characters keeps its slot, cut and counted apart from the 64-name limit; tabs around names are trimmed. */
    {
        static char txt[512];
        char longname[64];
        size_t n;

        memset(longname, 'x', 60);
        strcpy(longname + 60, ".w");
        n = (size_t)snprintf(txt, sizeof(txt), "Preset 1 :\n  Channel 1 :\n    Waves : a.wav, %s,\tb.wav\t, c.wav\n", longname);
        CHECK(yml_parse_waves(txt, n, &wv) == 4 && wv.count[0] == 4 && wv.cut == 1 && !wv.lost && strlen(wv.name[0][1]) == YML_SAMPLE_LEN &&
              !strncmp(wv.name[0][1], longname, YML_SAMPLE_LEN) && !strcmp(wv.name[0][2], "b.wav") && !strcmp(wv.name[0][3], "c.wav"),
              "waves: a long name is cut, not emptied (%u cut), tabs trimmed", wv.cut);
    }
    /* Erasing a file empties its entry; the files after it keep their slots. */
    {
        struct preset e;

        memset(&e, 0, sizeof(e));
        e.ch[0].nwave_files = 3;
        e.ch[0].wave_files[0] = 1;
        e.ch[0].wave_files[1] = 2;
        e.ch[0].wave_files[2] = 3;
        CHECK(preset_drop_sample(&e, 2) == 1 && e.ch[0].nwave_files == 3 && e.ch[0].wave_files[0] == 1 &&
              !e.ch[0].wave_files[1] && e.ch[0].wave_files[2] == 3, "waves: an erased file keeps its slot");
    }
    yml_sample_name = 0;
    printf("  ok\n");
}

static void test_zone_pair(void)
{
    static struct preset p;
    struct sampler_cfg *m = &p.ch[0].s, *r = &p.ch[1].s;
    struct zone_cfg z;

    printf("== 6b. Stereo/Right zone lists (stock observations, tmp/srmirror)\n");
    /* E1: "++" with stereo stB: the new zone follows; each side halves its own range. */
    pair_setup(&p, 3);
    zone_defaults(&z);
    z.smp = 2;
    z.start = 300;
    CHECK(zones_append(m, &z) == 3, "append index");
    CHECK(zones_sr_follow(m, r, 3, 0, 3, 1u << 3), "append followed");
    CHECK(zones_count(r) == 4 && r->zone[3].smp == 2 && r->zone[3].side == 1 && r->zone[3].start == 300 &&
          r->zone[3].minv == -500, "append: S/R zone 4 copy");
    CHECK(m->zone[2].minv == -300 && r->zone[2].minv == -300, "append takes the master's: %d %d", m->zone[2].minv,
          r->zone[2].minv);
    pair_roundtrip("append", &p);
    /* E4: the S/R has fewer zones: unchanged. */
    pair_setup(&p, 2);
    z.smp = 4;
    zones_append(m, &z);
    CHECK(!zones_sr_follow(m, r, 3, 0, 3, 0) && zones_count(r) == 2 && r->zone[1].minv == -500, "append short S/R");
    /* Mono append with equal counts: same file, Side 0. */
    pair_setup(&p, 3);
    zones_append(m, &z);
    CHECK(zones_sr_follow(m, r, 3, 0, 3, 0) && r->zone[3].smp == 4 && !r->zone[3].side, "append mono");
    /* E5: delete a middle zone: both shift, own values kept. */
    pair_setup(&p, 3);
    zones_delete(m, 1);
    zones_delete(r, 1);
    CHECK(zones_count(m) == 2 && zones_count(r) == 2 && r->zone[0].minv == 300 && r->zone[1].smp == 3 &&
          r->zone[1].start == 1300 && r->zone[1].minv == -500, "delete middle");
    pair_roundtrip("delete", &p);
    /* Delete the last: the new last zone is -5 V. */
    pair_setup(&p, 3);
    zones_delete(m, 2);
    CHECK(zones_count(m) == 2 && m->zone[1].minv == -500 && m->zone[0].minv == 200, "delete last");
    /* E6: insert at zone 2: the copy takes the upper half of the zone's range, per side. */
    pair_setup(&p, 3);
    zones_insert(m, 1);
    zones_insert(r, 1);
    CHECK(zones_count(m) == 4 && m->zone[1].minv == 50 && m->zone[2].minv == -100 && m->zone[1].smp == 2 &&
          m->zone[2].smp == 2 && m->zone[3].smp == 3, "insert master");
    CHECK(r->zone[1].minv == 200 && r->zone[2].minv == 100 && r->zone[2].start == 1200, "insert S/R");
    pair_roundtrip("insert", &p);
    /* Insert with all 8 used: the last is lost, the new last is -5 V. */
    preset_init(&p);
    m->range = ZR_SPLIT;
    for (int k = 0; k < ZONES; k++) {
        m->zone[k].smp = (uint16_t)(k % 5 + 1);
        m->zone[k].minv = (int16_t)(400 - k * 100);
    }
    zones_insert(m, 2);
    CHECK(zones_count(m) == 8 && m->zone[2].minv == 250 && m->zone[3].minv == 200 && m->zone[7].minv == -500 &&
          m->zone[7].smp == 2, "insert full");
    CHECK(zones_append(m, &z) < 0, "append full");
    /* E8: a new sample on an existing master zone: S/R copies it (positions, MinVoltage). */
    pair_setup(&p, 3);
    m->zone[0].smp = 2;
    CHECK(zones_sr_follow(m, r, 0, 1, 3, 1u) && r->zone[0].smp == 2 && r->zone[0].side == 1 &&
          r->zone[0].start == 100 && r->zone[0].minv == 200, "change stereo");
    m->zone[2].smp = 5;
    CHECK(zones_sr_follow(m, r, 2, 1, 3, 0) && r->zone[2].smp == 5 && !r->zone[2].side, "change to mono");
    r->zone[1].smp = 4;
    m->zone[1].smp = 5;
    CHECK(!zones_sr_follow(m, r, 1, 0, 3, 0) && r->zone[1].smp == 4, "mono: independent S/R zone kept");
    pair_roundtrip("change", &p);
    /* Flip keeps the voltage ranges on each side. */
    pair_setup(&p, 3);
    zones_flip(m, 0, 3);
    zones_flip(r, 0, 3);
    CHECK(m->zone[0].smp == 3 && m->zone[2].smp == 1 && m->zone[0].minv == 200 && r->zone[0].start == 1300 &&
          r->zone[0].minv == 300 && r->zone[2].minv == -500, "flip");
    printf("  ok\n");
}

/* Descriptors restate the mdkit voices' names and defaults; they must agree. */
static void check_descriptors(void)
{
    int seen[VOICE_COUNT] = { 0 };

    for (int m = 1; m < VOICE_COUNT; m++) {
        const struct voice_desc *v = voices[m];
        const mdkit_voice *o = v->ops;
        CHECK(!strcmp(v->name, o->name) && v->nparams == o->control_count && v->nparams <= CONTROLS,
              "voice %d: descriptor vs mdkit", m);
        for (unsigned i = 0; i < v->nparams && i < o->control_count; i++) {
            const struct voice_param *q = &v->params[i];
            CHECK(!strcmp(q->name, o->control_names[i]) &&
                  q->def == (o->control_defaults ? o->control_defaults[i] : 64) &&
                  q->min <= q->def && q->def <= q->max && q->tag <= TAG_LEVEL,
                  "voice %s param %u", v->name, i);
        }
        CHECK(!(v->flags & VF_PITCH_IN) || ((const struct pitched_voice *)o)->set_pitch, "voice %s: pitch input", v->name);
        CHECK(!(v->flags & VF_ENV_IN) || (((const struct pitched_voice *)o)->set_env && (v->flags & VF_PITCH_IN)), "voice %s: envelope input", v->name);
    }
    for (int f = 0; f < FAMILY_COUNT; f++) {
        for (unsigned i = 0; i < families[f].count; i++) {
            int m = families[f].ids[i];
            CHECK(m > 0 && m < VOICE_COUNT && voices[m]->family == f && !seen[m]++, "family %s", families[f].name);
        }
    }
    for (int m = 1; m < VOICE_COUNT; m++) CHECK(seen[m] == 1, "voice %d in no family", m);
}

/* 1:A8M-SSETUP.YML (src/ssetup.c): every field round-trips; a stock-era
 * file leaves the monitor fields at their defaults; bad values are ignored. */
static void test_ssetup(void)
{
    static const struct rec_setup zero;
    char t[512];
    int ok = 0;

    printf("== ssetup\n");
    for (int i = 0; i < 5000; i++) {
        struct rec_setup a = zero, b = zero;
        a.dest = (uint8_t)(rand() % (RDEST_EMPTY + 1));
        a.zone_empty = (uint8_t)(rand() % 2);
        a.mode = (uint8_t)(rand() % RMODE_COUNT);
        a.time = (int16_t)(rand() % (RTIME_MAX + 1));
        a.rate = (uint8_t)(rand() % 3);
        a.naming = (uint8_t)(rand() % 3);
        a.hpf = (uint8_t)(rand() % 2);
        a.hot = (uint8_t)(rand() % 2);
        a.thresh = (int16_t)(RTHRESH_MIN + rand() % (25 - RTHRESH_MIN));
        a.side = (uint8_t)(rand() % 4);
        a.level = (int8_t)(RLEVEL_MIN + rand() % (RLEVEL_MAX - RLEVEL_MIN + 1));
        a.mon_l = (uint8_t)(rand() % 2);
        a.mon_r = (uint8_t)(rand() % 2);
        a.mon_level = (int8_t)(RMON_OFF + rand() % (RMON_MAX - RMON_OFF + 1));
        a.mon_rev = (uint8_t)(rand() % (RMON_SEND_MAX + 1));
        a.mon_dly = (uint8_t)(rand() % (RMON_SEND_MAX + 1));
        size_t n = ssetup_text(&a, t, sizeof(t));
        CHECK(n && ssetup_text(&a, t, n) == 0, "ssetup_text cap");
        ssetup_parse(t, n, &b);
        if (n && !memcmp(&a, &b, sizeof(a))) ok++;
        else if (ok == i) printf("  first mismatch:\n%s", t);
    }
    CHECK(ok == 5000, "ssetup round trip %d/5000", ok);
    {
        static const char stock[] = "Destination : 3\r\nThreshold : 2B\nSide : 3\nLevel : -6\nMonitorL : 1\n"
                                    "MonitorLevel : -61\nMonitorReverb : 101\nMonitorDelay : x\nTime : 5\n";
        struct rec_setup r = zero;
        ssetup_parse(stock, sizeof(stock) - 1, &r);
        CHECK(r.dest == 3 && r.thresh == 5 && r.side == RSIDE_DUAL && r.level == -6 && r.mon_l == 1 &&
              r.mon_level == 0 && r.mon_rev == 0 && r.mon_dly == 0 && r.time == 5, "ssetup stock-era file");
        size_t n = ssetup_text(&r, t, sizeof(t));
        CHECK(n && strstr(t, "Threshold : 2B\n") && strstr(t, "MonitorLevel : 0\n") && strstr(t, "MonitorReverb : 0\n"),
              "ssetup text");
        r.thresh = 0;
        ssetup_text(&r, t, sizeof(t));
        CHECK(strstr(t, "Threshold : Off\n") != 0, "ssetup Off");
    }
    printf("  %d/5000 round trips ok\n", ok);
}

int main(int argc, char **argv)
{
    static char big[1 << 17], big2[1 << 17];
    static struct preset p;
    size_t maxkeep = 0, n;
    int files = 0, prs = 0;
    char *seeds[64];
    size_t seedlen[64];
    int nseeds = 0;

    if (argc < 2) return 2;
    check_descriptors();

    printf("== 1. stock yml files\n");
    for (int i = 2; i < argc; i++) {
        char *b = slurp(argv[i], &n);
        if (!b) { printf("cannot read %s\n", argv[i]); failures++; continue; }
        files += one_file(argv[i], b, n, &maxkeep);
        {
            char *c = malloc(n * 2 + 1);
            size_t m = crlf(b, n, c);
            files += one_file(argv[i], c, m, &maxkeep);
            free(c);
        }
        if (nseeds < 60) { seeds[nseeds] = b; seedlen[nseeds++] = n; } else free(b);
    }
    for (int s = 0; s < 2; s++) {
        n = full_stock(big, s);
        files += one_file(s ? "full stock + out-of-range" : "full stock 8x8", big, n, &maxkeep);
        kinit();
        CHECK(yml_parse(big, n, &p, KEEP) == YML_OK && p.ch[0].auto_trig && p.ch[7].auto_trig,
              "AutoTrigger not parsed");
        printf("  %s: %zu bytes, kept %u\n", s ? "stress" : "full", n, KEEP->used);
        n = crlf(big, n, big2);
        files += one_file("full stock CRLF", big2, n, &maxkeep);
        seeds[nseeds] = malloc(n); memcpy(seeds[nseeds], big, n); seedlen[nseeds++] = n;
    }
    printf("  %d inputs ok (of %d runs counted), max kept pool use %zu bytes\n", files, 2 * (argc - 2) + 4, maxkeep);

    printf("== 2. struct round trips\n");
    {
        DIR *d = opendir(argv[1]);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            char path[1024];
            FILE *f;
            if (e->d_name[0] != 'P' || !strstr(e->d_name, ".PRS")) continue;
            snprintf(path, sizeof(path), "%s/%s", argv[1], e->d_name);
            f = fopen(path, "rb");
            if (f && fread(&p, sizeof(p), 1, f) == 1) {
                prs += roundtrip(e->d_name, &p, 0);
                {
                    static char out[1 << 16];
                    int w;
                    kinit();
                    w = yml_write(&p, KEEP, 1, out, sizeof(out));
                    if (prs == 1 && w > 0) printf("  sample (%s, %d bytes):\n%.*s\n", e->d_name, w, w > 700 ? 700 : w, out);
                }
            }
            if (f) fclose(f);
        }
        if (d) closedir(d);
        printf("  %d example PRS ok\n", prs);
    }
    {
        int ok = 0;
        for (int i = 0; i < 20000; i++) {
            char nm[32];
            snprintf(nm, sizeof(nm), "random %d", i);
            random_preset(&p);
            ok += roundtrip(nm, &p, 1);
        }
        printf("  %d/20000 random presets ok\n", ok);
    }

    printf("== 3. fuzz\n");
    for (int s = 0; s < nseeds; s++) {
        size_t step = seedlen[s] > 2000 ? 13 : 1;
        for (size_t l = 0; l <= seedlen[s]; l += step) fuzz_one(seeds[s], l, YML_KEEP_FULL);
        for (int i = 0; i < 400; i++) {
            char *m = malloc(seedlen[s] ? seedlen[s] : 1);
            memcpy(m, seeds[s], seedlen[s]);
            for (unsigned k = 0, nf = 1 + rnd(8); seedlen[s] && k < nf; k++) m[rnd((unsigned)seedlen[s])] = (char)rnd(256);
            fuzz_one(m, seedlen[s], rnd(3) ? YML_KEEP_FULL : rnd(64));
            free(m);
        }
    }
    for (int i = 0; i < 3000; i++) {
        char g[600];
        size_t l = rnd(sizeof(g));
        for (size_t k = 0; k < l; k++) g[k] = (char)(rnd(4) ? rnd_range(32, 126) : rnd(256));
        fuzz_one(g, l, YML_KEEP_FULL);
    }
    {
        static const char *const nasty[] = {
            "", "\n", ":", " : ", "Preset", "Preset 1", "Preset 1 :", "Channel 99999999999 :\nLevel : 1",
            "Preset 1 :\n Channel 1 :\n  Level : 99999999999999999999\n  Pitch : 1e5\n  Pan : -\n  PitchCV : \n  PitchCV : 1A\n  PitchCV : 9Z 1\n  Machine : TRX-BD\n  MachinePTCH : 300\n  MachinePTCHMod : cv a 0.5\n",
            "Channel 1 :\nZone 9 :\nZone 1 :\nChannel 0 :\nx\n",
        };
        for (unsigned i = 0; i < sizeof(nasty) / sizeof(nasty[0]); i++) fuzz_one(nasty[i], strlen(nasty[i]), YML_KEEP_FULL);
    }
    {
        char longline[2000];
        memset(longline, 'a', sizeof(longline));
        memcpy(longline, "Preset 1 :\n  ", 13);
        longline[600] = ':';
        fuzz_one(longline, sizeof(longline), YML_KEEP_FULL);
    }
    printf("  %ld fuzz runs\n", fuzz_runs);

    test_samples();
    test_zone_sources();
    test_mzones();
    test_sampler();
    test_pair_keys();
    test_control_layout();
    test_machine_play();
    test_source_choice();
    test_source_zones();
    test_source_voice();
    test_sid_prev();
    test_xfade();
    test_tallent();
    test_timelock();
    test_grain();
    test_mixfx();
    test_reverb_unit();
    test_reverb_edits();
    if (getenv("YML_EXACT")) test_exact(getenv("YML_EXACT"));
    test_wav();
    test_wav_write();
    test_ops();
    test_zone_pair();
    test_waves();
    test_ssetup();

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
    return failures != 0;
}
