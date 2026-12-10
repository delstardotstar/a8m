#include "preset.h"
#include "voices.h"
#include "eq.h"

#include <string.h>

struct preset preset;
int preset_number = 1;

int preset_machine(const struct channel_cfg *c)
{
    return c->s.zone[0].machine;
}

struct mod *preset_mod(struct channel_cfg *c, int d)
{
    return d >= D_CTRL ? &c->s.zone[0].mod[d - D_CTRL] : &c->mod[d];
}

int preset_mixed(const struct channel_cfg *c)
{
    int smp = 0, mac = 0;

    for (int z = 0; z < ZONES; z++) {
        smp |= c->s.zone[z].smp != 0;
        mac |= c->s.zone[z].machine != 0;
    }
    return smp && mac;
}

void preset_zone_set_source(struct zone_cfg *z, int machine)
{
    const struct voice_desc *v = voices[machine];

    z->machine = (uint8_t)machine;
    if (machine) {
        z->smp = 0;
        z->eq.override = 0;
        z->filter.override = 0;
    }
    for (unsigned i = 0; i < CONTROLS; i++) {
        z->ctrl[i] = machine ? (v && i < v->nparams ? (uint8_t)v->params[i].def : 64) : 0;
        z->mod[i].src = CV_OFF;
        z->mod[i].pad = 0;
        z->mod[i].amt = machine ? 100 : 0;
    }
}

void preset_set_machine(struct channel_cfg *c, int machine)
{
    struct zone_cfg *z = &c->s.zone[0];

    if (PLAY_DEFAULT(z->machine) != PLAY_DEFAULT(machine)) {
        c->s.play_mode = PLAY_DEFAULT(machine);
    }
    if (!machine) {
        if (z->machine) {
            zone_defaults(z);
        }
        return;
    }
    for (int k = 1; k < ZONES; k++) {
        zone_defaults(&c->s.zone[k]);
    }
    if (!ZONE_LIVE(z)) {
        zone_defaults(z);
    } else if (z->smp) {
        z->pitch = z->level = 0;
    }
    z->minv = -500;
    preset_zone_set_source(z, machine);
}

void preset_init(struct preset *p)
{
    memset(p, 0, sizeof(*p));
    p->magic = PRESET_MAGIC;
    p->version = PRESET_VERSION;
    memcpy(p->name, "INIT", 5);
    for (int g = 0; g < XFADE_GROUPS; g++) {
        p->xfade_width[g] = XFW_DEFAULT;
    }
    for (int e = 0; e < REVERB_EDITS; e++) {
        p->reverb_edit[e] = -1;
        p->reverb_route[e].source = TA_SRC_OFF;
    }
    for (int c = 0; c < CHANNELS; c++) {
        struct channel_cfg *ch = &p->ch[c];

        ch->mix_on = 1;
        ch->level = 0;
        ch->mix = 0;
        ch->bits = BITS_MAX;
        for (int d = 0; d < D_CTRL; d++) {
            ch->mod[d].src = CV_OFF;
            ch->mod[d].amt = AMT_DEFAULT(d);
        }
        sampler_defaults(&ch->s);
        channel_fx_defaults(ch);
    }
}

void preset_copy_setup(struct sampler_cfg *to, const struct sampler_cfg *from)
{
    to->range = from->range;
    to->hold = from->hold;
    to->zmix = from->zmix;
    to->width = from->width;
    to->stepm = from->stepm;
    to->step = from->step;
    to->rby = from->rby;
    to->mod[SM_WIDTH] = from->mod[SM_WIDTH];
}

int preset_param_channel(int ch)
{
    while (ch > 0 && preset.ch[ch].mode == MODE_STEREO) {
        ch--;
    }
    return ch;
}

int preset_has_offsets(const struct channel_cfg *c)
{
    for (int i = 0; i < PO_COUNT; i++) {
        if (c->ofs[i]) {
            return 1;
        }
    }
    return 0;
}

void preset_offset_range(int k, int machine, int *lo, int *hi)
{
    if (machine == 2) {
        int l0, h0;

        preset_offset_range(k, 0, &l0, &h0);
        preset_offset_range(k, 1, lo, hi);
        *lo = *lo < l0 ? *lo : l0;
        *hi = *hi > h0 ? *hi : h0;
        return;
    }
    switch (k) {
    case PO_PITCH:   *lo = machine ? -2400 : SPITCH_MIN; *hi = machine ? 2400 : SPITCH_MAX; return;
    case PO_LEVEL:   *lo = machine ? MIX_MIN : SLEVEL_MIN; *hi = machine ? LEVEL_MAX : SLEVEL_MAX; return;
    case PO_MIX:     *lo = MIX_MIN; *hi = LEVEL_MAX; return;
    case PO_BITS:    *lo = BITS_MIN; *hi = BITS_MAX; return;
    case PO_ATTACK:
    case PO_RELEASE: *lo = 0; *hi = ENV_STEPS; return;
    case PO_ALIAS:
    case PO_PMINDEX: *lo = 0; *hi = 100; return;
    case PO_DELAY:   *lo = 0; *hi = SDELAY_MAX; return;
    case PO_EQGAIN:
    case PO_EQGAIN + 1:
    case PO_EQGAIN + 2: *lo = -EQ_GAIN_MAX; *hi = EQ_GAIN_MAX; return;
    default:         *lo = 0; *hi = 127; return;
    }
}

int preset_offset_apply(int k, int machine, int v, int o)
{
    int lo, hi;

    if (!o) {
        return v;
    }
    preset_offset_range(k, machine, &lo, &hi);
    v += o;
    return v < lo ? lo : v > hi ? hi : v;
}

int preset_drop_sample(struct preset *p, unsigned smp)
{
    int n = 0;

    for (int c = 0; c < CHANNELS; c++) {
        struct channel_cfg *ch = &p->ch[c];
        struct sampler_cfg *s = &ch->s;

        for (unsigned k = 0; k < ch->nwave_files; k++) {
            if (ch->wave_files[k] == smp) {
                ch->wave_files[k] = 0;
                n++;
            }
        }
        for (int z = 0; z < ZONES;) {
            if (s->zone[z].smp != smp) {
                z++;
                continue;
            }
            for (int k = z; k + 1 < ZONES; k++) {
                s->zone[k] = s->zone[k + 1];
            }
            zone_defaults(&s->zone[ZONES - 1]);
            n++;
        }
    }
    return n;
}
