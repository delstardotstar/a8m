/*
 * The stock-form presets of the A8M ZONES folder (52-55, 57): sample zones and
 * stock keys only, built from fields both trees have, so the main tree's
 * yml_write writes the same bytes (tools/zones-stock.c builds this against
 * either tree).
 */
#ifndef ZONES_STOCK_H
#define ZONES_STOCK_H

#include <string.h>
#include "preset.h"

enum { STK_SINE = 1, STK_CLICK, STK_L, STK_R };

static const int stock_slots[] = { 52, 53, 54, 55, 57 };

static void stock_channel(struct preset *q, int c)
{
    struct channel_cfg *ch = &q->ch[c];

    ch->mix_on = 1;
    ch->mode = MODE_MASTER;
    ch->mix = -60;
    ch->bits = BITS_MAX;
    for (int d = 0; d < D_CTRL; d++) {
        ch->mod[d].src = CV_OFF;
        ch->mod[d].amt = AMT_DEFAULT(d);
    }
    channel_fx_defaults(ch);
    sampler_defaults(&ch->s);
}

static void stock_zones(struct preset *q, int c, int n, const int *minv, const int *smp, int rt)
{
    struct sampler_cfg *s = &q->ch[c].s;

    for (int z = 0; z < n; z++) {
        s->zone[z].smp = (uint16_t)smp[z];
        s->zone[z].minv = (int16_t)minv[z];
    }
    s->zones_rt = (uint8_t)rt;
    s->zones_cv = CV_REL_A;
#ifdef ZWIDTH_DEFAULT
    s->range = ZR_SPLIT;
#endif
}

static void stock_build(struct preset *q, int slot)
{
    static const int even[] = { 250, 0, -250, -500 }, halved[] = { 0, -250, -375, -500 };
    static const int pair2[] = { 0, -500 };
    static const int mix4[] = { STK_SINE, STK_CLICK, STK_SINE, STK_CLICK };
    static const int left2[] = { STK_L, STK_L }, right2[] = { STK_R, STK_R };
    static const char *const names[] = { "STK GATE", "STK CONT", "STK RANDOM", "STK ADVANCE", 0, "STK PAIR" };

    memset(q, 0, sizeof(*q));
    q->magic = PRESET_MAGIC;
    q->version = PRESET_VERSION;
    strncpy(q->name, names[slot - 52], PRESET_NAME_LEN);
    for (int c = 0; c < CHANNELS; c++) {
        stock_channel(q, c);
    }
    for (int g = 0; g < XFADE_GROUPS; g++) {
        q->xfade_width[g] = XFW_DEFAULT;
    }
    if (slot == 57) {
        static const int one[] = { -500 }, l1[] = { STK_L }, r1[] = { STK_R };

        stock_zones(q, 0, 1, one, l1, ZSEL_GATE);
        q->ch[1].mode = MODE_STEREO;
        stock_zones(q, 1, 1, one, r1, ZSEL_GATE);
        stock_zones(q, 2, 2, pair2, left2, ZSEL_ADVANCE);
        q->ch[3].mode = MODE_STEREO;
        stock_zones(q, 3, 2, pair2, right2, ZSEL_ADVANCE);
        return;
    }
    for (int c = 0; c < 3; c++) {
        stock_zones(q, c, 4, slot < 54 ? even : halved, mix4, slot - 52);
    }
}

#endif
