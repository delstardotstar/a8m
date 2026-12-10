/*
 * Writes the "A8M MACHINES" folder for emu/ab.sh (what plays: emu/abkits.py, slot = preset number):
 *   1-4   drum kits, one machine family each (TRX, EFM, PI, GND)
 *   5-13  one synth voice each (SW-SAW, SW-PULSE, SW-ENS, VO-6, SID-6581, FM-STAT, FM-PAR, FM-DYN, GND-SIN)
 *   14    control: sample playback only (the .wav files are emu/abwav.py's)
 *   15    probe: sines at known pitches, hard left, centre and hard right (checks the render itself)
 *   19-24 SW-ENS and DP-DENS chords at CHRL 0, 64, 127 (new build only; DP-DENS on OSC waves alone)
 *   16-18 DP-WAVE, DP-DDRW, DP-DENS for the new build only; the files their `Waves` key names are looked up by
 *         name at render time (emu/ab.sh, A8_WAVES) and never come from this tree
 * Slots 1-15 are in the channel form `Machine : NAME` / `Machine<CTRL>` that releases without machine zones
 * (2026.4.0) read; the current firmware reads it as a one-zone channel. Each file is yml_write's output with
 * its `MZone1...` keys renamed, parsed back and compared. Parameter moves come from CV B routed to controls.
 * usage: SRC=tools/mach.c tools/presets.sh OUTDIR
 */
#include "presetkit.h"
#include "mix_fx.h"

#define A CV_REL_A
#define B CV_REL_B
#define MAXP 24
#define FIRST_NEW 16

static struct preset all[MAXP];
static int slot_of[MAXP], count;
static const char *const *listed;
static unsigned nlisted;

static const char *name_of(unsigned i)
{
    return i && i <= nlisted ? listed[i - 1] : "";
}

static void pitched(int c)
{
    cv(c, D_PITCH, A, 50);
}

static void route(int c, const char *name, int amt)
{
    zroute(c, 1, name, B, amt);
}

static void set(int c, int machine)
{
    zm(c, 1, machine);
    p.ch[c - 1].s.play_mode = (uint8_t)PLAY_DEFAULT(machine);
}

static void put(int c, const char *name, int v)
{
    zk(c, 1, name, v);
}

static void pan(int c, int v)
{
    p.ch[c - 1].pan = (int16_t)v;
}

static void level(int c, int tenth_db)
{
    p.ch[c - 1].level = (int16_t)tenth_db;
}

static int starts(const char *s, const char *prefix)
{
    return !strncmp(s, prefix, strlen(prefix));
}

static int legacy_form(const char *in, int n, char *out)
{
    int len = 0;

    for (int i = 0; i < n;) {
        const char *line = in + i;
        int e = i;

        while (e < n && in[e] != '\n') {
            e++;
        }
        e += e < n;
        if (starts(line, "    MZone")) {
            const char *key = line + 4;
            int skip = starts(key, "MZones") || starts(key, "MZoneRange") || starts(key, "MZoneHold") ||
                       starts(key, "MZoneMix") || starts(key, "MZoneWidth") || starts(key, "MZoneStep") ||
                       starts(key, "MZoneBy") || starts(key, "MZone1MinVoltage") ||
                       starts(key, "MZone1PitchOffset") || starts(key, "MZone1LevelOffset");

            if (!skip && starts(key, "MZone1")) {
                const char *rest = key + 6 + (starts(key + 6, "Source") ? 6 : 0);

                memcpy(out + len, "    Machine", 11);
                len += 11;
                memcpy(out + len, rest, (size_t)(in + e - rest));
                len += (int)(in + e - rest);
            } else if (!skip) {
                fprintf(stderr, "%s: unexpected key %.20s\n", p.name, key);
                exit(1);
            }
        } else {
            memcpy(out + len, line, (size_t)(e - i));
            len += e - i;
        }
        i = e;
    }
    return len;
}

/* A preset saved when PI-BD still had HARD keeps its key; it must load and do nothing. */
static int old_hard(char *out, int n)
{
    static char tail[65536];
    const char *at = strstr(out, "    Machine : PI-BD\n");
    static const char key[] = "    MachineHARD : 100\n";
    int pos;

    if (!at) {
        return n;
    }
    pos = (int)(at - out) + (int)strlen("    Machine : PI-BD\n");
    memcpy(tail, out + pos, (size_t)(n - pos));
    memcpy(out + pos, key, sizeof(key) - 1);
    memcpy(out + pos + sizeof(key) - 1, tail, (size_t)(n - pos));
    return n + (int)sizeof(key) - 1;
}

static void emit(int slot)
{
    static char text[65536], out[65536];
    char path[512];
    FILE *f;
    int n = yml_write(&p, NULL, slot, text, sizeof(text));

    if (n < 0) {
        fprintf(stderr, "%s: yml_write failed\n", p.name);
        exit(1);
    }
    if (slot < FIRST_NEW) {
        n = legacy_form(text, n, out);
        n = old_hard(out, n);
    } else {
        memcpy(out, text, (size_t)n);
    }
    snprintf(path, sizeof(path), "%s/prst%03d.yml", outdir, slot);
    f = fopen(path, "wb");
    if (!f || fwrite(out, 1, (size_t)n, f) != (size_t)n) {
        perror(path);
        exit(1);
    }
    fclose(f);
    printf("%s  %s\n", path, p.name);
    slot_of[count] = slot;
    all[count++] = p;
}

static int check(void)
{
    static char buf[65536];
    int bad = 0;

    for (int i = 0; i < count; i++) {
        static struct yml_keep_buf { struct yml_keep k; uint8_t pool[YML_KEEP_FULL]; } kb;
        char path[512];
        struct preset q;
        FILE *f;
        size_t n;

        snprintf(path, sizeof(path), "%s/prst%03d.yml", outdir, slot_of[i]);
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
        for (int c = 0; c < CHANNELS; c++) {
            const struct zone_cfg *a = &all[i].ch[c].s.zone[0], *b = &q.ch[c].s.zone[0];

            if (a->machine != b->machine || memcmp(a->ctrl, b->ctrl, sizeof(a->ctrl)) ||
                memcmp(a->mod, b->mod, sizeof(a->mod)) ||
                memcmp(&all[i].ch[c].mod[D_PITCH], &q.ch[c].mod[D_PITCH], sizeof(struct mod))) {
                fprintf(stderr, "%s: channel %d differs after the round trip\n", path, c + 1);
                bad = 1;
            }
        }
    }
    return bad;
}

static void fresh(const char *name)
{
    kit(name);
    for (int c = 0; c < CHANNELS; c++) {
        sampler_defaults(&p.ch[c].s);
        p.ch[c].mix = -90;
    }
    for (int g = 0; g < XFADE_GROUPS; g++) {
        p.xfade_width[g] = XFW_DEFAULT;
    }
}

static void stereo_pair(int master)
{
    p.ch[master].mode = MODE_STEREO;
    preset_copy_setup(&p.ch[master].s, &p.ch[master - 1].s);
    p.ch[master - 1].pan = -100;
    p.ch[master].pan = 100;
}


static void delay_tempo(int bpm)
{
    static const struct mix_comp_set comp = { 0, 20, 4, 3, 0, 0, MIX_PERCENT_MAX, MIX_KEY_SELF };
    struct mix_settings m;

    memset(&m, 0, sizeof(m));
    m.format = MIX_FORMAT;
    for (unsigned c = 0; c < MIX_CHANNELS; c++) {
        m.comp[c] = comp;
        for (unsigned n = 0; n < MIX_SEND_ROUTES; n++) {
            m.send_route[c][n].source = EQ_CV_SOURCE_OFF;
        }
    }
    m.master = comp;
    m.reverb_decay = 25;
    m.reverb_damp = 20;
    m.reverb_level = 80;
    m.delay_division = 5;
    m.delay_feedback = 45;
    m.delay_low = 3;
    m.delay_high = 2;
    m.delay_level = 80;
    m.reverb_algo = 1;
    m.chorus_rate = 40;
    m.chorus_depth = 50;
    for (unsigned n = 0; n < MIX_BUS_ROUTES; n++) {
        m.bus_route[n].source = EQ_CV_SOURCE_OFF;
    }
    m.delay_tempo = (uint8_t)(MIX_TEMPO_BPM + bpm - MIX_BPM_MIN);
    memcpy(p.mixfx, &m, sizeof(m));
}

static void waves(int c, const char *const *list, unsigned n)
{
    listed = list;
    nlisted = n;
    p.ch[c - 1].nwave_files = (uint8_t)n;
    for (unsigned i = 0; i < n; i++) {
        p.ch[c - 1].wave_files[i] = (uint16_t)(i + 1);
    }
}

/* One machine on channel 1, pitched, at -6 dB into the mix. */
static void solo(const char *name, int machine)
{
    fresh(name);
    set(1, machine);
    pitched(1);
    p.ch[0].mix = -30;
}

/* CV B at +2.5 V (a section's) moves a control by 2.5 V x 25.4 x amount / 100: 2.00 takes it across its range. */
#define ON_AT_SECTION 200

static const char *const samples[] = { "Kick.wav", "Snare.wav", "Hat.wav", "Click.wav", "Bass.wav", "Pluck.wav" };

static void sample(int c, int smp, int pitched_sample)
{
    zs(c, 1, smp);
    p.ch[c - 1].s.play_mode = PLAY_ONESHOT;
    if (pitched_sample) {
        pitched(c);
    }
}

int main(int argc, char **argv)
{
    static const char *const dp_wave[] = { "OSC-1.wav", "OSC-9.wav", "OSC-17.wav", "OSC-25.wav",
                                           "OSC-33.wav", "OSC-41.wav", "OSC-49.wav", "OSC-57.wav" };
    static const char *const dp_ddrw[] = { "MG1.wav", "MG6.wav", "MG11.wav", "MG16.wav", "MG21.wav", "MG26.wav",
                                           "MG31.wav", "MG36.wav", "MG41.wav", "MG46.wav", "MG51.wav", "MG56.wav" };
    static const char *const dp_dens[] = { "OSC-5.wav", "OSC-21.wav", "OSC-37.wav", "MG5.wav", "MG21.wav", "MG37.wav" };

    static const char *const dp_dens_osc[] = { "OSC-5.wav", "OSC-21.wav", "OSC-37.wav" };

    if (argc != 2) {
        fprintf(stderr, "usage: mach OUTDIR\n");
        return 2;
    }
    outdir = argv[1];
    yml_sample_name = name_of;
    listed = samples;
    nlisted = sizeof(samples) / sizeof(*samples);

    fresh("KIT TRX");
    set(1, TRX_BD); put(1, "DEC", 80); put(1, "RAMP", 60); put(1, "RDEC", 60); route(1, "RAMP", 100);
    set(2, TRX_SD); put(2, "SNAP", 96); route(2, "SNAP", 50);
    set(3, TRX_CH); put(3, "DEC", 12);
    set(4, TRX_CY); put(4, "DEC", 40); put(4, "PEAK", 60); put(4, "SIZE", 60); route(4, "PEAK", 100);
    set(5, TRX_RS); put(5, "DEC", 0); put(5, "PTCH", 50); route(5, "PTCH", 100);
    set(6, TRX_CP); route(6, "RICH", 50);
    set(7, TRX_CB); route(7, "TONE", 50);
    set(8, TRX_B2); put(8, "DEC", 80); route(8, "RAMP", 60);
    pan(3, 40);
    pan(4, -35);
    pan(5, -45);
    pan(6, 20);
    pan(7, 45);
    level(8, -40);
    emit(1);

    fresh("KIT EFM");
    set(1, EFM_BD); put(1, "DEC", 60); put(1, "RAMP", 80); put(1, "RDEC", 70); route(1, "RAMP", 100);
    set(2, EFM_SD); route(2, "DEC", 50);
    set(3, EFM_HH); put(3, "TREM", 100); put(3, "TFRQ", 90); route(3, "TFRQ", 100);
    set(4, EFM_CY); put(4, "FB", 127); put(4, "DEC", 90); route(4, "FB", 100);
    set(5, EFM_XT); put(5, "DEC", 50); put(5, "RAMP", 100); put(5, "RDEC", 80); route(5, "RAMP", 100);
    set(6, EFM_CB); route(6, "SNAP", 50);
    set(7, EFM_CP);
    pan(3, 40);
    pan(4, -35);
    pan(5, -45);
    pan(6, 30);
    pan(7, -20);
    emit(2);

    fresh("KIT PI");
    set(1, PI_BD); put(1, "DEC", 35); route(1, "DEC", 50);
    set(2, PI_SD); route(2, "RING", 50);
    set(3, PI_HH); put(3, "PTCH", 64); put(3, "CLOS", 60); route(3, "CLOS", 100);
    level(3, -30);
    set(4, PI_RC); put(4, "PTCH", 64); route(4, "PTCH", 100);
    level(4, -60);
    set(5, PI_CC); put(5, "PTCH", 64); put(5, "DEC", 90); route(5, "PTCH", 100);
    level(5, -80);
    set(6, PI_MA); put(6, "SIZE", 20); put(6, "HARD", 64); route(6, "SIZE", 100);
    pan(3, 40);
    pan(4, -35);
    pan(5, 20);
    pan(6, -45);
    emit(3);

    fresh("KIT GND");
    set(1, GND_SN); put(1, "PTCH", 20); put(1, "DEC", 60); put(1, "RAMP", 80); put(1, "RDEC", 60); route(1, "RDEC", 100);
    set(2, GND_NS); put(2, "DEC", 40); route(2, "DEC", 100);
    stereo_pair(2);
    set(4, GND_IM); put(4, "UP", 127); put(4, "UVAL", 0); put(4, "DOWN", 80); put(4, "DVAL", 100); route(4, "UVAL", 100);
    set(5, GND_NS); put(5, "DEC", 0); route(5, "DEC", 50);
    set(6, GND_NOIS); put(6, "RED", 100); put(6, "ST", 127); put(6, "STON", 127); route(6, "RED", 50);
    level(6, -60);
    pan(4, 30);
    pan(5, -30);
    pan(6, 40);
    emit(4);

    solo("SW-SAW", SW_SAW);
    put(1, "UNIL", 0); put(1, "UNIW", 70); put(1, "UNIX", 0); put(1, "SUB1", 40);
    route(1, "UNIL", ON_AT_SECTION); route(1, "UNIX", ON_AT_SECTION);
    emit(5);

    solo("SW-PULSE", SW_PULSE);
    put(1, "UNIW", 60); put(1, "SUB1", 40); put(1, "PW", 64);
    route(1, "UNIL", ON_AT_SECTION); route(1, "PW", 40);
    emit(6);

    solo("SW-ENS", SW_ENS);
    put(1, "PCH2", 62); put(1, "PCH3", 62); put(1, "PCH4", 62); put(1, "CHRL", 100); put(1, "CHRW", 64);
    route(1, "PCH2", 19); route(1, "PCH3", 61); route(1, "PCH4", 86);
    emit(7);

    solo("VO-6", VO_6);
    put(1, "CONS", 60); put(1, "CLEN", 80); put(1, "CVOL", 100);
    route(1, "CONS", 100); route(1, "VOC1", 60);
    emit(8);

    solo("SID-6581", GND_SIN);
    p.ch[0].mix = -300;
    set(2, SID_6581);
    pitched(2);
    p.ch[1].mix = -30;
    put(2, "PW", 8); put(2, "PWAD", 0); put(2, "PWRS", 100); put(2, "WAVE", 64); put(2, "MSRC", 127); put(2, "MOD", 40);
    route(2, "PW", 110);
    emit(9);

    solo("FM-STAT", FM_STAT);
    put(1, "1FRQ", 21); put(1, "2VOL", 40); route(1, "1FIN", 100);
    emit(10);

    solo("FM-PAR", FM_PAR);
    put(1, "1FRQ", 5); put(1, "2FRQ", 21); put(1, "3FRQ", 90); put(1, "2ENV", 120); route(1, "3FRQ", 40);
    emit(11);

    solo("FM-DYN", FM_DYN);
    put(1, "1FEN", 100); put(1, "1VEN", 100); put(1, "2FB", 90); route(1, "2FRQ", 50);
    emit(12);

    solo("GND-SIN", GND_SIN);
    emit(13);

    fresh("KIT CONTROL");
    sample(1, 1, 0);
    sample(2, 2, 0);
    sample(3, 3, 0);
    sample(4, 4, 0);
    sample(5, 5, 1);
    sample(6, 6, 1);
    pan(3, 40);
    pan(4, -35);
    pan(5, -15);
    pan(6, 30);
    emit(14);

    fresh("KIT PROBE");
    set(1, GND_SIN);
    set(2, GND_SIN);
    set(3, GND_SIN);
    set(7, GND_SIN);
    pitched(1);
    pitched(2);
    pitched(3);
    pitched(7);
    p.ch[0].pan = -100;
    p.ch[1].pan = 100;
    emit(15);

    solo("DP-WAVE", DP_WAVE);
    put(1, "WPM", 32); route(1, "WAVE", 16);
    waves(1, dp_wave, sizeof(dp_wave) / sizeof(*dp_wave));
    delay_tempo(120);
    emit(16);

    solo("DP-DDRW", DP_DDRW);
    put(1, "MIX", 40); put(1, "WAV2", 6); put(1, "TIME", 15); put(1, "WID", 40); route(1, "WAV1", 16);
    waves(1, dp_ddrw, sizeof(dp_ddrw) / sizeof(*dp_ddrw));
    delay_tempo(120);
    emit(17);

    solo("DP-DENS", DP_DENS);
    put(1, "PCH2", 73); put(1, "PCH3", 100); put(1, "PCH4", 117); put(1, "CHRL", 90); put(1, "CHRW", 64);
    route(1, "WAVE", 8);
    waves(1, dp_dens, sizeof(dp_dens) / sizeof(*dp_dens));
    delay_tempo(120);
    emit(18);

    for (int i = 0; i < 3; i++) {
        static const int chrl[3] = { 0, 64, 127 };

        solo("SW-ENS", SW_ENS);
        put(1, "PCH2", 73); put(1, "PCH3", 100); put(1, "PCH4", 125); put(1, "CHRL", chrl[i]); put(1, "CHRW", 64);
        emit(19 + i);
    }
    for (int i = 0; i < 3; i++) {
        static const int chrl[3] = { 0, 64, 127 };

        solo("DP-DENS", DP_DENS);
        put(1, "PCH2", 73); put(1, "PCH3", 100); put(1, "PCH4", 125); put(1, "CHRL", chrl[i]); put(1, "CHRW", 64);
        waves(1, dp_dens_osc, sizeof(dp_dens_osc) / sizeof(*dp_dens_osc));
        delay_tempo(120);
        emit(22 + i);
    }

    return check();
}
