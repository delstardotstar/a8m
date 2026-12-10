/*
 * Writes the "A8M ZONES" folder: presets for every zone-select, hold, mix, step,
 * width and range setting on mixed sample / machine channels, a kit, a morph, a
 * chord, a Stereo/Right pair, five stock-form presets, one in the legacy
 * `Machine :` form, an 8 x 8 kit and two 1-zone sample-and-hold presets. Round-trips
 * each file through yml_parse and checks the zone layouts.
 * usage: zones OUTDIR   (tools/zones.sh builds and runs it; ZONES_TRIG=1 makes every
 * live channel fire when its preset is selected, for emulator runs)
 */
#include "presetkit.h"
#include "ops.h"
#include "eq.h"
#include "grains.h"
#include "zones-stock.h"
#include <math.h>

enum { S_SINE = 1, S_CLICK, S_L, S_R, S_PAD };
static const char *const smp_names[] = { "", "Sine.wav", "Click.wav", "160-09L.wav", "160-09R.wav", "Pad.wav" };
static const char *name_of(unsigned smp) { return smp <= S_PAD ? smp_names[smp] : ""; }

#define A CV_REL_A
#define B CV_REL_B
#define C CV_REL_C
#define MAXP 80

static struct preset all[MAXP];
static int slot_of[MAXP], count;
static char names[MAXP][PRESET_NAME_LEN + 1];

static const int halved[] = { 0, -250, -375, -500 };

static void fresh(const char *name)
{
    kit(name);
    for (int c = 0; c < CHANNELS; c++) {
        sampler_defaults(&p.ch[c].s);
    }
    for (int g = 0; g < XFADE_GROUPS; g++) {
        p.xfade_width[g] = XFW_DEFAULT;
    }
}

/* Sine.wav is one cycle in 2048 frames (21.5 Hz); four octaves up it is a tone. */
#define SINE_PITCH 4800

static void sine(int c, int z, int extra)
{
    zs(c, z, S_SINE);
    zone_at(c, z)->pitch = (int16_t)(SINE_PITCH + extra);
}

/* Every list sustains under a held gate: looped Sine and Pad, SW and GND machines. */
static void list1(void)
{
    sine(1, 1, 0);
    zs(1, 2, S_PAD);
    sine(1, 3, 700);
    zs(1, 4, S_PAD);
    zone_at(1, 4)->level = -60;
}

static void list2(void)
{
    zm(2, 1, SW_SAW);
    zm(2, 2, SW_PULSE);
    zm(2, 3, SW_ENS);
    zm(2, 4, GND_SIN);
}

static void mixed(int c)
{
    sine(c, 1, 0);
    zm(c, 2, SW_SAW);
    zs(c, 3, S_PAD);
    zm(c, 4, SW_ENS);
}

struct setup {
    int range, rt, stepm, step, by, hold, mix, width, wcv;
    const int *minv;            /* SPLIT: the placed MinVoltages */
};

/* The channel plays its zone 1's default mode; the zone list spreads over RANGE. */
static void finish(int c, const struct setup *g)
{
    struct sampler_cfg *s = &p.ch[c - 1].s;

    zsetup(c, g->range, g->rt, A, g->stepm, g->step, g->by, g->hold, g->mix, g->width);
    s->play_mode = (uint8_t)PLAY_DEFAULT(s->zone[0].machine);
    for (int z = 0; z < zones_count(s); z++) {
        if (s->zone[z].smp == S_SINE || s->zone[z].smp == S_PAD) {
            s->loop_mode = LOOP_NORMAL;
        }
    }
    if (g->wcv) {
        s->mod[SM_WIDTH].src = C;
    }
    if (g->range == ZR_SPLIT && g->minv) {
        for (int z = 0; z < zones_count(s); z++) {
            s->zone[z].minv = (int16_t)g->minv[z];
        }
    } else {
        zones_spread(s);
    }
}

static void emit(int slot)
{
    if (getenv("ZONES_TRIG")) {
        for (int c = 0; c < CHANNELS; c++) {
            p.ch[c].auto_trig = p.ch[c].mode != MODE_STEREO && ZONE_LIVE(&p.ch[c].s.zone[0]);
        }
    }
    save(slot);
    strcpy(names[count], p.name);
    slot_of[count] = slot;
    all[count++] = p;
}

/* Channels 1-3 with the standard lists and setup g; PitchCV on 0B. */
static void combo(int slot, const char *name, const struct setup *g)
{
    fresh(name);
    list1();
    list2();
    mixed(3);
    for (int c = 1; c <= 3; c++) {
        cv(c, D_PITCH, B, 50);
    }
    cv(1, D_PAN, B, 60);
    cv(3, D_PAN, B, 60);
    zroute(2, 1, "UNIW", B, 100);
    zroute(2, 2, "PW", B, 100);
    zroute(2, 3, "CHRL", B, 100);
    zroute(3, 2, "UNIW", B, 100);
    zroute(3, 4, "CHRL", B, 100);
    for (int c = 1; c <= 3; c++) {
        finish(c, g);
    }
    emit(slot);
}

static void lab(int slot, const char *name, const struct setup *g)
{
    fresh(name);
    mixed(1);
    finish(1, g);
    emit(slot);
}

static void lowpass_on_b(struct filter_value *f)
{
    f->type = FILTER_LP24;
    f->cutoff = EQ_STEP_1K + EQ_STEPS_PER_OCTAVE;
    f->resonance = 40;
    f->source[FILTER_MOD_CUTOFF] = -2;
    f->amount[FILTER_MOD_CUTOFF] = 50;
}

static void kit_channel(int c, const int *ids, int n)
{
    for (int z = 0; z < n; z++) {
        zm(c, z + 1, ids[z]);
    }
}

static void pair(int c)
{
    p.ch[c].mode = MODE_STEREO;
    preset_copy_setup(&p.ch[c].s, &p.ch[c - 1].s);
    p.ch[c - 1].pan = -100;
    p.ch[c].pan = 100;
}

static void legacy(int slot)
{
    static const struct { int c, machine; } lc[] = { { 1, TRX_BD }, { 2, PI_SD }, { 3, SW_SAW }, { 4, EFM_BD } };
    static char text[8192];
    char path[512];
    int n = snprintf(text, sizeof(text), "Preset %d :\n  Name : STK MACHINE\n", slot);
    FILE *f;

    fresh("STK MACHINE");
    for (unsigned i = 0; i < sizeof(lc) / sizeof(lc[0]); i++) {
        const struct voice_desc *v = voices[lc[i].machine];

        m(lc[i].c, lc[i].machine);
        p.ch[lc[i].c - 1].s.range = ZR_SPLIT;
        n += snprintf(text + n, sizeof(text) - (size_t)n, "  Channel %d :\n", lc[i].c);
        if (getenv("ZONES_TRIG")) {
            p.ch[lc[i].c - 1].auto_trig = 1;
            n += snprintf(text + n, sizeof(text) - (size_t)n, "    AutoTrigger : 1\n");
        }
        if (lc[i].c == 1) {
            cv(1, D_PITCH, B, 50);
            n += snprintf(text + n, sizeof(text) - (size_t)n, "    PitchCV : 0B 0.50\n");
        }
        n += snprintf(text + n, sizeof(text) - (size_t)n, "    Machine : %s\n", v->name);
        for (unsigned k = 0; k < v->nparams; k++) {
            n += snprintf(text + n, sizeof(text) - (size_t)n, "    Machine%s : %d\n", v->params[k].name,
                          p.ch[lc[i].c - 1].s.zone[0].ctrl[k]);
        }
    }
    n += snprintf(text + n, sizeof(text) - (size_t)n, "  Channel 5 :\n    ChannelMode : 2\n    MRightPitch : +3.00\n");
    p.ch[4].mode = MODE_STEREO;
    p.ch[4].ofs[PO_PITCH] = 300;
    preset_copy_setup(&p.ch[4].s, &p.ch[3].s);
    snprintf(path, sizeof(path), "%s/prst%03d.yml", outdir, slot);
    f = fopen(path, "wb");
    if (!f || fwrite(text, 1, (size_t)n, f) != (size_t)n) {
        perror(path);
        exit(1);
    }
    fclose(f);
    printf("%s  %s\n", path, p.name);
    strcpy(names[count], p.name);
    slot_of[count] = slot;
    all[count++] = p;
}

static int same_zone(const struct zone_cfg *a, const struct zone_cfg *b)
{
    return a->machine == b->machine && a->minv == b->minv && a->pitch == b->pitch && a->level == b->level &&
           !memcmp(a->ctrl, b->ctrl, sizeof(a->ctrl)) && !memcmp(a->mod, b->mod, sizeof(a->mod)) &&
           !memcmp(&a->eq, &b->eq, sizeof(a->eq)) && !memcmp(&a->filter, &b->filter, sizeof(a->filter));
}

static int check(const char *dir)
{
    static char buf[65536];
    int bad = 0;

    for (int i = 0; i < count; i++) {
        static struct yml_keep_buf { struct yml_keep k; uint8_t pool[YML_KEEP_FULL]; } kb;
        static struct yml_samples sm;
        char path[512];
        struct preset q;
        FILE *f;
        size_t n;

        snprintf(path, sizeof(path), "%s/prst%03d.yml", dir, slot_of[i]);
        f = fopen(path, "rb");
        n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
        if (f) {
            fclose(f);
        }
        buf[n] = 0;
        yml_keep_init(&kb.k, YML_KEEP_FULL);
        if (yml_parse(buf, n, &q, &kb.k) != YML_OK || strcmp(q.name, all[i].name)) {
            fprintf(stderr, "%s: does not parse\n", path);
            bad = 1;
            continue;
        }
        yml_samples(&kb.k, &sm);
        for (int c = 0; c < CHANNELS; c++) {
            for (int z = 0; z < ZONES; z++) {
                for (unsigned k = 1; sm.name[c][z][0] && k <= S_PAD; k++) {
                    if (!strcmp(sm.name[c][z], smp_names[k])) {
                        q.ch[c].s.zone[z].smp = (uint16_t)k;
                    }
                }
            }
        }
        if ((slot_of[i] >= 52 && slot_of[i] <= 57) && strstr(buf, "MZone")) {
            fprintf(stderr, "%s: stock-form preset has an MZone line\n", path);
            bad = 1;
        }
        for (int c = 0; c < CHANNELS; c++) {
            const struct channel_cfg *a = &all[i].ch[c], *b = &q.ch[c];
            int zn = zones_count(&a->s), same = a->mode == b->mode && zones_count(&b->s) == zn;

            same = same && a->s.range == b->s.range && a->s.hold == b->s.hold && a->s.zmix == b->s.zmix &&
                   a->s.width == b->s.width && a->s.stepm == b->s.stepm && a->s.rby == b->s.rby &&
                   a->s.zones_rt == b->s.zones_rt && a->s.zones_cv == b->s.zones_cv &&
                   a->s.play_mode == b->s.play_mode && (a->s.stepm != ZS_VOLT || a->s.step == b->s.step) &&
                   a->s.mod[SM_WIDTH].src == b->s.mod[SM_WIDTH].src &&
                   !memcmp(a->ofs, b->ofs, sizeof(a->ofs));
            for (int d = 0; d < D_CTRL && same; d++) {
                same = a->mod[d].src == b->mod[d].src && (!a->mod[d].src || a->mod[d].amt == b->mod[d].amt);
            }
            for (int z = 0; z < zn && same; z++) {
                const char *want = a->s.zone[z].smp ? name_of(a->s.zone[z].smp) : "";

                same = same_zone(&a->s.zone[z], &b->s.zone[z]) && !strcmp(sm.name[c][z], want);
            }
            same = same && !memcmp(&a->eq, &b->eq, sizeof(a->eq)) && !memcmp(&a->filter, &b->filter, sizeof(a->filter));
            if (!same) {
                fprintf(stderr, "%s: channel %d differs after parse\n", path, c + 1);
                bad = 1;
            }
        }
    }
    for (int i = 0; i < count; i++) {
        if (strlen(names[i]) > PRESET_NAME_LEN) {
            fprintf(stderr, "%s: name too long\n", names[i]);
            bad = 1;
        }
        for (int j = 0; j < i; j++) {
            if (!strcmp(names[i], names[j])) {
                fprintf(stderr, "%s: name twice\n", names[i]);
                bad = 1;
            }
        }
    }
    return bad;
}

static void copy_zone(int from, int zf, int to, int zt)
{
    *zone_at(to, zt) = *zone_at(from, zf);
}

static void zfilter(int c, int z, int type, int cutoff_hz)
{
    struct filter_value *f = &zone_at(c, z)->filter;

    filter_value_defaults(f);
    f->override = 1;
    f->type = (uint8_t)type;
    f->cutoff = (uint16_t)eq_step_nearest((uint32_t)cutoff_hz * 100u);
    f->resonance = 30;
}

static void zeq(int c, int z, int hz, int gain)
{
    struct eq_value *e = &zone_at(c, z)->eq;

    eq_value_defaults(e);
    e->override = 1;
    e->on = 1;
    e->frequency[1] = (uint16_t)eq_step_nearest((uint32_t)hz * 100u);
    e->gain[1] = (int16_t)gain;
}

/* Channel 1: four SW-SAW zones at one pitch, so only the zone's own filter / EQ tells them apart:
 * zone 1 plain, 2 a 200 Hz low pass, 3 a 2 kHz high pass, 4 a +18 dB bell at 800 Hz. */
static void overrides(int slot, const char *name, int mix)
{
    struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, mix, 100, 0, 0 };

    fresh(name);
    for (int z = 1; z <= 4; z++) {
        zm(1, z, SW_SAW);
    }
    zfilter(1, 2, FILTER_LP24, 200);
    zfilter(1, 3, FILTER_HP24, 2000);
    zeq(1, 4, 800, 180);
    finish(1, &k);
    emit(slot);
}

static void pad_wav(const char *dir)
{
    enum { FRAMES = 44000, PERIOD = 400, BYTES = FRAMES * 3 };
    static const double amp[] = { 1.0, 0.5, 0.33, 0.25 };
    static uint8_t out[44 + BYTES];
    uint32_t hdr[11] = { 0x46464952u, 36u + BYTES, 0x45564157u, 0x20746d66u, 16u, 0x00010001u, 44100u,
                         44100u * 3u, 0x00180003u, 0x61746164u, BYTES };
    char path[512];
    FILE *f;

    memcpy(out, hdr, sizeof(hdr));
    for (int i = 0; i < FRAMES; i++) {
        double x = 0.0, tr = 1.0 + 0.3 * sin(6.283185307179586 * i / FRAMES);

        for (int h = 0; h < 4; h++) {
            x += amp[h] * sin(6.283185307179586 * (h + 1) * (i % PERIOD) / PERIOD);
        }
        int32_t v = (int32_t)(x * tr * 0.12 * 8388607.0);

        out[44 + i * 3] = (uint8_t)v;
        out[45 + i * 3] = (uint8_t)(v >> 8);
        out[46 + i * 3] = (uint8_t)(v >> 16);
    }
    snprintf(path, sizeof(path), "%s/Pad.wav", dir);
    f = fopen(path, "wb");
    if (!f || fwrite(out, 1, sizeof(out), f) != sizeof(out)) {
        perror(path);
        exit(1);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    static const char *const sel_n[] = { "GAT", "CON", "RND", "ADV" }, *const hold_n[] = { "NON", "PIT", "ALL" },
                             *const mix_n[] = { "ONE", "XFD", "ALL" };
    static const int uneven[] = { 300, 250, -200, -500 };
    static const int skewed[] = { -250, -375, -450, -500 };
    static const int kit8[] = { TRX_BD, TRX_SD, TRX_CP, TRX_RS, TRX_CB, TRX_CH, TRX_OH, TRX_CY };
    static const int kit_x8[] = { TRX_BD, TRX_SD, TRX_XT, TRX_CP, TRX_RS, TRX_CB, TRX_CH, TRX_OH };
    int slot = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: zones OUTDIR\n");
        return 2;
    }
    outdir = argv[1];
    yml_sample_name = name_of;
    pad_wav(outdir);

    for (int sel = 0; sel < 4; sel++) {
        for (int hold = 0; hold < 3; hold++) {
            for (int mx = 0; mx < 3; mx++) {
                char name[16];
                struct setup g = { ZR_PM5, sel, ZS_ZONE, 0, ZB_ZONE, hold, mx, 100, 0, 0 };

                snprintf(name, sizeof(name), "%s %s %s", sel_n[sel], hold_n[hold], mix_n[mx]);
                combo(++slot, name, &g);
            }
        }
    }

    {
        struct setup s37 = { ZR_PM5, ZSEL_ADVANCE, ZS_VOLT, 125, ZB_ZONE, ZH_NONE, ZX_XFADE, 100, 0, 0 };
        struct setup s38 = { ZR_PM5, ZSEL_ADVANCE, ZS_VOLT, -250, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };
        struct setup s39 = { ZR_PM5, ZSEL_ADVANCE, ZS_VOLT, 500, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };
        struct setup s40 = { ZR_SPLIT, ZSEL_ADVANCE, ZS_VOLT, 250, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, uneven };
        struct setup w0 = { ZR_PM5, ZSEL_CONT, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_XFADE, 0, 0, 0 };
        struct setup w60 = w0, w100 = w0, wcv = w0;
        struct setup r5 = { ZR_PM5, ZSEL_CONT, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };
        struct setup r05 = r5, rsp = r5;

        lab(++slot, "ADV STP+1.25", &s37);
        lab(++slot, "ADV STP-2.5", &s38);
        lab(++slot, "ADV STP+5.0", &s39);
        lab(++slot, "ADV UNEV+2.5", &s40);
        w60.width = 60;
        w100.width = 100;
        wcv.width = 50;
        wcv.wcv = 1;
        lab(++slot, "XFD WID 0", &w0);
        lab(++slot, "XFD WID 60", &w60);
        lab(++slot, "XFD WID 100", &w100);
        lab(++slot, "XFD WID CV", &wcv);
        r05.range = ZR_0_5;
        rsp.range = ZR_SPLIT;
        rsp.minv = halved;
        lab(++slot, "RNG +-5V", &r5);
        lab(++slot, "RNG 0-5V", &r05);
        lab(++slot, "RNG SPLIT", &rsp);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ALL, 100, 0, 0 };

        fresh("KIT ALL");
        kit_channel(1, kit8, 8);
        finish(1, &k);
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_CONT, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_XFADE, 100, 0, 0 };

        fresh("MORPH XFADE");
        sine(1, 1, 0);
        zm(1, 2, SW_SAW);
        sine(1, 3, 700);
        zm(1, 4, SW_ENS);
        finish(1, &k);
        p.ch[0].s.release = 15000;
        p.ch[0].mix = -120;
        emit(++slot);
    }

    {
        static const int semis[] = { 0, 400, 700, 1200 };
        struct setup k = { ZR_PM5, ZSEL_ADVANCE, ZS_VOLT, 250, ZB_ZONE, ZH_PITCH, ZX_ALL, 100, 0, 0 };

        fresh("CHORD ADV");
        for (int z = 0; z < 4; z++) {
            zm(1, z + 1, SW_SAW);
            zone_at(1, z + 1)->pitch = (int16_t)semis[z];
        }
        cv(1, D_PITCH, B, 50);
        finish(1, &k);
        p.ch[0].s.play_mode = PLAY_ONESHOT;
        p.ch[0].s.release = 30000;
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };

        fresh("STEREO ZONES");
        mixed(1);
        finish(1, &k);
        pair(1);
        p.ch[1].ofs[PO_PITCH] = 700;
        p.ch[1].ofs[PO_LEVEL] = -60;
        p.ch[1].ofs[PO_CTRL] = 10;
        zs(3, 1, S_L);
        zs(3, 2, S_L);
        zone_at(3, 2)->pitch = 1200;
        zs(4, 1, S_R);
        zs(4, 2, S_R);
        zone_at(4, 2)->pitch = 1200;
        finish(3, &k);
        pair(3);
        zones_spread(&p.ch[3].s);
        emit(++slot);
    }

    for (int s = 52; s <= 55; s++) {
        stock_build(&p, s);
        for (int c = 0; c < 3; c++) {
            for (int z = 0; z < 4; z++) {
                if (p.ch[c].s.zone[z].smp == S_SINE) {
                    p.ch[c].s.zone[z].smp = S_PAD;
                }
            }
        }
        emit(++slot);
    }
    legacy(++slot);
    stock_build(&p, 57);
    emit(++slot);

    {
        struct setup k = { ZR_PM5, ZSEL_ADVANCE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ALL, 100, 0, 0 };

        fresh("KIT 8X8 ALL");
        for (int c = 1; c <= CHANNELS; c += (c == 5 ? 2 : 1)) {
            kit_channel(c, kit_x8, 8);
            finish(c, &k);
        }
        pair(5);
        pair(7);
        emit(++slot);
    }

    {
        struct setup k = { ZR_SPLIT, ZSEL_RANDOM, ZS_ZONE, 0, ZB_VOLT, ZH_NONE, ZX_ONE, 100, 0, skewed };

        lab(++slot, "RND LINEAR", &k);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_PITCH, ZX_ONE, 100, 0, 0 };

        fresh("S&H PITCH");
        sine(1, 1, 0);
        cv(1, D_PITCH, A, 100);
        finish(1, &k);
        zm(2, 1, SW_SAW);
        cv(2, D_PITCH, A, 100);
        finish(2, &k);
        p.ch[0].mix = -120;
        p.ch[1].mix = -120;
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_ALL, ZX_ONE, 100, 0, 0 };

        fresh("S&H ALL");
        for (int c = 1; c <= 2; c++) {
            zm(c, 1, SW_SAW);
            finish(c, &k);
            p.ch[c - 1].mix = -120;
        }
        lowpass_on_b(&p.ch[0].filter);
        p.ch[1].eq.on = 1;
        p.ch[1].eq.gain[1] = 120;
        p.ch[1].eq.source[EQ_MOD_MID_FREQUENCY] = -2;
        p.ch[1].eq.amount[EQ_MOD_MID_FREQUENCY] = 100;
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_ADVANCE, ZS_ZONE, 0, ZB_ZONE, ZH_ALL, ZX_ALL, 100, 0, 0 };
        struct setup k2 = k, k3 = k;

        k2.hold = ZH_PITCH;
        k3.hold = ZH_NONE;
        fresh("ALL ROUTES");
        zm(1, 1, SW_SAW);
        zm(1, 2, SW_PULSE);
        zm(1, 3, SW_ENS);
        zm(1, 4, SW_SAW);
        zk(1, 4, "UNIX", 100);
        for (int c = 1; c <= 3; c++) {
            for (int z = 1; z <= 4; z++) {
                copy_zone(1, z, c, z);
            }
            cv(c, D_PITCH, B, 50);
            zroute(c, 1, "UNIW", B, 100);
            zroute(c, 2, "PW", B, 100);
            zroute(c, 3, "CHRL", B, 100);
            zroute(c, 4, "UNIX", B, -100);
            p.ch[c - 1].filter.type = FILTER_LP24;
            p.ch[c - 1].filter.cutoff = 677;
            p.ch[c - 1].filter.source[FILTER_MOD_CUTOFF] = -2;
            p.ch[c - 1].filter.amount[FILTER_MOD_CUTOFF] = 100;
        }
        p.ch[0].eq.on = 1;
        p.ch[0].eq.gain[1] = 60;
        p.ch[0].eq.source[EQ_MOD_MID_GAIN] = -2;
        p.ch[0].eq.amount[EQ_MOD_MID_GAIN] = 100;
        finish(1, &k);
        finish(2, &k2);
        finish(3, &k3);
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };

        fresh("STEREO MIXED");
        mixed(1);
        finish(1, &k);
        pair(1);
        copy_zone(1, 1, 2, 1);
        zm(2, 2, SW_PULSE);
        copy_zone(1, 3, 2, 3);
        copy_zone(1, 4, 2, 4);
        zm(2, 5, GND_SIN);
        zone_at(2, 4)->minv = -300;
        zone_at(2, 5)->minv = -500;
        emit(++slot);
    }

    overrides(++slot, "ZOVR ONE", ZX_ONE);
    overrides(++slot, "ZOVR XFD", ZX_XFADE);
    overrides(++slot, "ZOVR ALL", ZX_ALL);

    {
        struct setup g05 = { ZR_0_5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };
        struct setup gsp = g05, a05 = g05, asp = g05;

        gsp.range = ZR_SPLIT;
        gsp.minv = halved;
        a05.rt = ZSEL_ADVANCE;
        a05.stepm = ZS_VOLT;
        a05.step = 125;
        asp.range = ZR_SPLIT;
        asp.rt = ZSEL_RANDOM;
        asp.by = ZB_VOLT;
        asp.minv = halved;
        lab(++slot, "GAT RNG 0-5", &g05);
        lab(++slot, "GAT RNG SPL", &gsp);
        lab(++slot, "ADV RNG 0-5", &a05);
        lab(++slot, "RND RNG SPL", &asp);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ONE, 100, 0, 0 };

        fresh("HOLD LAB");
        zm(1, 1, SW_SAW);
        cv(1, D_PITCH, A, 100);
        lowpass_on_b(&p.ch[0].filter);
        finish(1, &k);
        emit(++slot);
    }

    {
        struct setup k = { ZR_PM5, ZSEL_GATE, ZS_ZONE, 0, ZB_ZONE, ZH_NONE, ZX_ALL, 100, 0, 0 };
        struct grain_value *g = &p.ch[0].grain;

        fresh("GRAIN MIX");
        zs(1, 1, S_PAD);
        zone_at(1, 1)->level = 60;
        zm(1, 2, SW_SAW);
        finish(1, &k);
        p.ch[0].s.release = 20000;
        g->value[GRAIN_ON] = 1;
        g->value[GRAIN_DETUNE] = 700;
        g->value[GRAIN_SPRAY] = 100;
        emit(++slot);
    }

    if (check(outdir)) {
        return 1;
    }
    printf("%d presets parse\n", count);
    return 0;
}
