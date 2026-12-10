/*
 * Preset-building helpers shared by the card generators (presets.c and
 * friends). Presets are written by the firmware's own yml_write, so a
 * generated file is exactly what the firmware would save.
 */
#ifndef PRESETKIT_H
#define PRESETKIT_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "preset.h"
#include "voices.h"
#include "yml.h"

enum {
    TRX_BD = 1, TRX_SD, TRX_XT, TRX_CP, TRX_RS, TRX_CB, TRX_CH, TRX_OH, TRX_CY, TRX_MA,
    TRX_CL, TRX_XC, TRX_B2, EFM_BD, EFM_SD, EFM_XT, EFM_CP, EFM_RS, EFM_CB, EFM_HH,
    EFM_CY, PI_BD, PI_SD, PI_MT, PI_ML, PI_MA, PI_RS, PI_RC, PI_CC, PI_HH,
    GND_SN, GND_NS, GND_IM, SW_SAW, SID_6581, SW_PULSE, SW_ENS, FM_STAT, FM_PAR,
    FM_DYN, VO_6, GND_SIN, GND_NOIS, DP_WAVE, DP_DDRW, DP_DENS
};

/* An absolute CV source: jack(1, 'C') is input 1C. */
#define jack(ch, letter) (CV_ABS + ((ch) - 1) * 3 + ((letter) - 'A'))

static struct preset p;
static const char *outdir;


static void kit(const char *name)
{
    memset(&p, 0, sizeof(p));
    p.magic = PRESET_MAGIC;
    p.version = PRESET_VERSION;
    strncpy(p.name, name, PRESET_NAME_LEN);
    for (int c = 0; c < CHANNELS; c++) {
        struct channel_cfg *ch = &p.ch[c];
        ch->mix_on = 1;
        ch->mode = MODE_MASTER;
        ch->mix = -60;                  /* -6 dB into the mix */
        ch->bits = BITS_MAX;
        for (int d = 0; d < D_CTRL; d++) {
            ch->mod[d].src = CV_OFF;
            ch->mod[d].amt = AMT_DEFAULT(d);
        }
        channel_fx_defaults(ch);
    }
}

/* Channel 1-8 runs machine m with its default controls. */
static void m(int c, int machine)
{
    struct channel_cfg *ch = &p.ch[c - 1];

    preset_set_machine(ch, machine);
    ch->s.play_mode = PLAY_DEFAULT(machine);
}

static int control(int c, const char *name)
{
    const struct voice_desc *v = voices[preset_machine(&p.ch[c - 1])];

    for (unsigned i = 0; i < v->nparams; i++) {
        if (!strcmp(v->params[i].name, name)) {
            return (int)i;
        }
    }
    fprintf(stderr, "%s: channel %d (%s) has no control %s\n", p.name, c, v->name, name);
    exit(1);
}

/* Set a machine control by name, 0..127. */
static void k(int c, const char *name, int value)
{
    p.ch[c - 1].s.zone[0].ctrl[control(c, name)] = (uint8_t)value;
}

/* Route a CV to a destination (CV_REL_A.. or CV_ABS + n), amount in 1/100. */
static void cv(int c, int dest, int src, int amt)
{
    preset_mod(&p.ch[c - 1], dest)->src = (uint8_t)src;
    preset_mod(&p.ch[c - 1], dest)->amt = (int16_t)amt;
}

static struct zone_cfg *zone_at(int c, int z)
{
    return &p.ch[c - 1].s.zone[z - 1];
}

/* Zone z (1-based) of channel c plays sample smp (the generator's hook names it). */
static void zs(int c, int z, int smp)
{
    zone_defaults(zone_at(c, z));
    zone_at(c, z)->smp = (uint16_t)smp;
}

/* Zone z plays machine m with its default controls. */
static void zm(int c, int z, int machine)
{
    zone_defaults(zone_at(c, z));
    preset_zone_set_source(zone_at(c, z), machine);
}

static int zcontrol(int c, int z, const char *name)
{
    const struct voice_desc *v = voices[zone_at(c, z)->machine];

    for (unsigned i = 0; v && i < v->nparams; i++) {
        if (!strcmp(v->params[i].name, name)) {
            return (int)i;
        }
    }
    fprintf(stderr, "%s: channel %d zone %d has no control %s\n", p.name, c, z, name);
    exit(1);
}

/* Set a machine zone's control by name, 0..127. */
static void zk(int c, int z, const char *name, int value)
{
    zone_at(c, z)->ctrl[zcontrol(c, z, name)] = (uint8_t)value;
}

/* Route a CV to a machine zone's control, amount in 1/100. */
static void zroute(int c, int z, const char *name, int src, int amt)
{
    struct mod *r = &zone_at(c, z)->mod[zcontrol(c, z, name)];

    r->src = (uint8_t)src;
    r->amt = (int16_t)amt;
}

/* ZONE SETUP of channel c: RANGE ZR_*, SELECT ZSEL_* with its CV, STEP ZS_*
 * (step in 0.01 V for ZS_VOLT), BY ZB_*, HOLD ZH_*, MIX ZX_*, WIDTH 0..100. */
static void zsetup(int c, int range, int rt, int cv_src, int stepm, int step, int by, int hold, int mix,
                   int width)
{
    struct sampler_cfg *s = &p.ch[c - 1].s;

    s->range = (uint8_t)range;
    s->zones_rt = (uint8_t)rt;
    s->zones_cv = (uint8_t)cv_src;
    s->stepm = (uint8_t)stepm;
    s->step = (int16_t)step;
    s->rby = (uint8_t)by;
    s->hold = (uint8_t)hold;
    s->zmix = (uint8_t)mix;
    s->width = (uint8_t)width;
}

static void save(int slot)
{
    static char out[65536];
    char path[512];
    FILE *f;
    int n = yml_write(&p, NULL, slot, out, sizeof(out));

    snprintf(path, sizeof(path), "%s/prst%03d.yml", outdir, slot);
    f = fopen(path, "wb");
    if (n < 0 || !f || fwrite(out, 1, (size_t)n, f) != (size_t)n) {
        perror(path);
        exit(1);
    }
    fclose(f);
    printf("%s  %s\n", path, p.name);
}

#endif
