/* Voice descriptors, in machine-id order. */
#include "voices.h"

_Static_assert((VF_PM_IN + VF_LOOP + VF_PITCH_IN + VF_GATED + VF_SOURCE_IN + VF_BUSY + VF_ENV_IN + VF_WAVES) == VF_ALL
                   && VF_ALL <= 255,
               "VF_* flag bits must be distinct and fit voice_desc.flags");

extern const mdkit_voice mdkit_voice_trx_bd;
extern const mdkit_voice mdkit_voice_trx_sd;
extern const mdkit_voice mdkit_voice_trx_xt;
extern const mdkit_voice mdkit_voice_trx_cp;
extern const mdkit_voice mdkit_voice_trx_rs;
extern const mdkit_voice mdkit_voice_trx_cb;
extern const mdkit_voice mdkit_voice_trx_ch;
extern const mdkit_voice mdkit_voice_trx_oh;
extern const mdkit_voice mdkit_voice_trx_cy;
extern const mdkit_voice mdkit_voice_trx_ma;
extern const mdkit_voice mdkit_voice_trx_cl;
extern const mdkit_voice mdkit_voice_trx_xc;
extern const mdkit_voice mdkit_voice_trx_b2;
extern const mdkit_voice mdkit_voice_efm_bd;
extern const mdkit_voice mdkit_voice_efm_sd;
extern const mdkit_voice mdkit_voice_efm_xt;
extern const mdkit_voice mdkit_voice_efm_cp;
extern const mdkit_voice mdkit_voice_efm_rs;
extern const mdkit_voice mdkit_voice_efm_cb;
extern const mdkit_voice mdkit_voice_efm_hh;
extern const mdkit_voice mdkit_voice_efm_cy;
extern const mdkit_voice mdkit_voice_pi_bd;
extern const mdkit_voice mdkit_voice_pi_sd;
extern const mdkit_voice mdkit_voice_pi_mt;
extern const mdkit_voice mdkit_voice_pi_ml;
extern const mdkit_voice mdkit_voice_pi_ma;
extern const mdkit_voice mdkit_voice_pi_rs;
extern const mdkit_voice mdkit_voice_pi_rc;
extern const mdkit_voice mdkit_voice_pi_cc;
extern const mdkit_voice mdkit_voice_pi_hh;
extern const mdkit_voice mnmd_voice_gnd_sn;
extern const mdkit_voice mnmd_voice_gnd_ns;
extern const struct busy_voice mnmd_voice_gnd_im;
extern const struct pitched_voice mnmd_voice_swave_saw;
extern const struct pitched_voice mnmd_voice_sid_6581;
extern const struct pitched_voice mnmd_voice_swave_pulse;
extern const struct pitched_voice mnmd_voice_swave_ens;
extern const struct pitched_voice mnmd_voice_fmpstat;
extern const struct pitched_voice mnmd_voice_fmppar;
extern const struct pitched_voice mnmd_voice_fmpdyn;
extern const struct pitched_voice mnmd_voice_vo_6;
extern const struct pitched_voice mnmd_voice_gnd_sin;
extern const struct pitched_voice mnmd_voice_gnd_nois;
extern const struct wave_voice mnmd_voice_dp_wave;
extern const struct wave_voice mnmd_voice_dp_ddrw;
extern const struct wave_voice mnmd_voice_dp_dens;
int mnmd_swave_ens_step(unsigned v);
int mnmd_fmp_ratio_step(unsigned v);

#define P(n, d, t) { n, 0, 127, d, PF_INT, TAG_##t, 0, 0 }
#define C(n, d, t, ch) { n, 0, 127, d, PF_CHOICE, TAG_##t, &ch, 0 }
#define S(n, d, t, ch, first) { n, 0, 127, d, PF_CHOICE, TAG_##t, &ch, first }

int param_choice_index(const struct param_choice *c, int v)
{
    uint32_t q = v >= 127 ? 0x7fffffffu : (uint32_t)v * 16909320u;
    uint32_t i = c->step ? (uint32_t)c->step(q >> 24) : c->q15 ? ((q >> 16) * c->n) >> 15 : ((q >> 24) * c->n) >> 7;

    return i < c->n ? (int)i : c->n - 1;
}

int32_t voice_source(const struct voice_desc *d, unsigned ctl, int out_ch, const int32_t cents[8])
{
    const struct voice_param *p = &d->params[voice_source_ctl(d)];
    int ch = param_choice_index(p->choice, (int)ctl) - p->src_first;

    if (ch < 0 || ch >= 8 || ch == out_ch || cents[ch] == INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)((int64_t)cents[ch] * 65536 / 1200);
}

int param_choice_value(const struct param_choice *c, int i)
{
    int lo = -1, hi = 0;

    for (int v = 0; v < 128; v++) {
        if (param_choice_index(c, v) == i) {
            if (lo < 0) {
                lo = v;
            }
            hi = v;
        }
    }
    return lo < 0 ? 0 : (lo + hi) / 2;
}

static const char *const l_offon[] = { "OFF", "ON" };
static const struct param_choice ch_offon = { 2, 0, l_offon, 0 };
static const char *const l_wave[] = { "TRI", "SAW", "PULS", "MIX", "NOIS" };
static const struct param_choice ch_wave = { 5, 0, l_wave, 0 };
static const char *const l_sidmod[] = { "OFF", "RING", "SYNC", "R+S" };
static const struct param_choice ch_sidmod = { 4, 0, l_sidmod, 0 };
static const char *const l_msrc[] = { "OWN", "PREV", "CH1", "CH2", "CH3", "CH4", "CH5", "CH6", "CH7", "CH8" };
static int msrc_step(unsigned v)
{
    return v < 56 ? 0 : v < 64 ? 1 : 2 + (int)((v - 64) >> 3);
}
static const struct param_choice ch_msrc = { 10, 0, l_msrc, msrc_step };
static const char *const l_ratio[] = {
    "1:64", "1:32", "1:16", "3:32", "1:8", "5:32", "3:16", "1:4", "5:16", "3:8", "7:16", "1:2",
    "5:8", "3:4", "7:8", "1", "1.25", "1.5", "1.75", "2", "2.5", "3", "3.5", "4",
};
static const struct param_choice ch_ratio = { 24, 0, l_ratio, mnmd_fmp_ratio_step };
static const char *const l_cons[] = {
    "-", "B", "D", "F", "G", "H", "J", "K", "L", "M", "N", "P", "R", "RR", "S", "SJ", "T", "TJ", "TH", "V", "Z",
};
static const struct param_choice ch_cons = { 21, 1, l_cons, 0 };
#define N(p) (uint8_t)(sizeof(p) / sizeof((p)[0]))

static const struct voice_param p_trx_bd[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("RAMP", 0, PITCH), P("RDEC", 0, PITCH),
    P("STRT", 0, TIMBRE), P("NOIS", 0, TIMBRE), P("HARM", 0, TIMBRE), P("CLIP", 0, TIMBRE),
};
static const struct voice_desc v_trx_bd = {
    "TRX-BD", FAM_TRX, N(p_trx_bd), 0, 18, p_trx_bd, &mdkit_voice_trx_bd, 1.0001f,
};
static const struct voice_param p_trx_sd[] = {
    P("PTCH", 64, PITCH), P("DEC", 32, ENV), P("BUMP", 0, PITCH), P("BENV", 64, PITCH),
    P("SNAP", 64, TIMBRE), P("TONE", 64, TIMBRE), P("TUNE", 64, TIMBRE), P("CLIP", 0, TIMBRE),
};
static const struct voice_desc v_trx_sd = {
    "TRX-SD", FAM_TRX, N(p_trx_sd), 0, 18, p_trx_sd, &mdkit_voice_trx_sd, 1.0317f,
};
static const struct voice_param p_trx_xt[] = {
    P("PTCH", 64, PITCH), P("DEC", 48, ENV), P("RAMP", 48, PITCH), P("RDEC", 102, PITCH),
    P("DAMP", 64, TIMBRE), P("DIST", 0, TIMBRE), P("DTYP", 0, TIMBRE),
};
static const struct voice_desc v_trx_xt = {
    "TRX-XT", FAM_TRX, N(p_trx_xt), 0, 9, p_trx_xt, &mdkit_voice_trx_xt, 1.3546f,
};
static const struct voice_param p_trx_cp[] = {
    P("CLPY", 64, TIMBRE), P("TONE", 64, TIMBRE), P("HARD", 127, TIMBRE), P("RICH", 64, TIMBRE),
    P("RATE", 64, TIMBRE), P("ROOM", 32, TIMBRE), P("RSIZ", 32, TIMBRE), P("RTUN", 64, TIMBRE),
};
static const struct voice_desc v_trx_cp = {
    "TRX-CP", FAM_TRX, N(p_trx_cp), 0, 24, p_trx_cp, &mdkit_voice_trx_cp, 3.4561f,
};
static const struct voice_param p_trx_rs[] = {
    P("PTCH", 64, PITCH), P("DEC", 32, ENV), P("DIST", 0, TIMBRE),
};
static const struct voice_desc v_trx_rs = {
    "TRX-RS", FAM_TRX, N(p_trx_rs), 0, 16, p_trx_rs, &mdkit_voice_trx_rs, 2.8921f,
};
static const struct voice_param p_trx_cb[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("ENH", 64, TIMBRE), P("DAMP", 0, TIMBRE),
    P("TONE", 64, TIMBRE), P("BUMP", 64, PITCH),
};
static const struct voice_desc v_trx_cb = {
    "TRX-CB", FAM_TRX, N(p_trx_cb), 0, 18, p_trx_cb, &mdkit_voice_trx_cb, 2.6160f,
};
static const struct voice_param p_trx_ch[] = {
    P("GAP", 32, TIMBRE), P("DEC", 32, ENV), P("HPF", 64, TIMBRE), P("LPF", 64, TIMBRE),
    P("MTAL", 64, TIMBRE),
};
static const struct voice_desc v_trx_ch = {
    "TRX-CH", FAM_TRX, N(p_trx_ch), 0, 24, p_trx_ch, &mdkit_voice_trx_ch, 5.8501f,
};
static const struct voice_param p_trx_oh[] = {
    P("GAP", 64, TIMBRE), P("DEC", 64, ENV), P("HPF", 64, TIMBRE), P("LPF", 64, TIMBRE),
    P("MTAL", 64, TIMBRE),
};
static const struct voice_desc v_trx_oh = {
    "TRX-OH", FAM_TRX, N(p_trx_oh), 0, 27, p_trx_oh, &mdkit_voice_trx_oh, 5.3003f,
};
static const struct voice_param p_trx_cy[] = {
    P("RICH", 64, TIMBRE), P("DEC", 64, ENV), P("TOP", 64, TIMBRE), P("TTUN", 64, TIMBRE),
    P("SIZE", 64, TIMBRE), P("PEAK", 64, TIMBRE),
};
static const struct voice_desc v_trx_cy = {
    "TRX-CY", FAM_TRX, N(p_trx_cy), 0, 38, p_trx_cy, &mdkit_voice_trx_cy, 5.9707f,
};
static const struct voice_param p_trx_ma[] = {
    P("ATT", 32, ENV), P("SUS", 32, ENV), P("REV", 0, ENV), P("DAMP", 0, TIMBRE),
    P("RATL", 64, TIMBRE), P("RTYP", 64, TIMBRE), P("TONE", 64, TIMBRE), P("HARD", 64, TIMBRE),
};
static const struct voice_desc v_trx_ma = {
    "TRX-MA", FAM_TRX, N(p_trx_ma), 0, 24, p_trx_ma, &mdkit_voice_trx_ma, 8.4830f,
};
static const struct voice_param p_trx_cl[] = {
    P("PTCH", 64, PITCH), P("DEC", 32, ENV), P("DUAL", 64, TIMBRE), P("ENH", 0, TIMBRE),
    P("TUNE", 64, TIMBRE), P("CLIC", 0, TIMBRE),
};
static const struct voice_desc v_trx_cl = {
    "TRX-CL", FAM_TRX, N(p_trx_cl), 0, 16, p_trx_cl, &mdkit_voice_trx_cl, 4.5049f,
};
static const struct voice_param p_trx_xc[] = {
    P("PTCH", 64, PITCH), P("DEC", 32, ENV), P("RAMP", 32, PITCH), P("RDEC", 96, PITCH),
    P("DAMP", 0, TIMBRE), P("DIST", 0, TIMBRE), P("DTYP", 0, TIMBRE),
};
static const struct voice_desc v_trx_xc = {
    "TRX-XC", FAM_TRX, N(p_trx_xc), 0, 9, p_trx_xc, &mdkit_voice_trx_xc, 1.0459f,
};
static const struct voice_param p_trx_b2[] = {
    P("PTCH", 0, PITCH), P("DEC", 64, ENV), P("RAMP", 96, PITCH), P("HOLD", 64, ENV),
    P("TICK", 0, TIMBRE), P("NOIS", 0, TIMBRE), P("DIRT", 0, TIMBRE), P("DIST", 0, TIMBRE),
};
static const struct voice_desc v_trx_b2 = {
    "TRX-B2", FAM_TRX, N(p_trx_b2), 0, 15, p_trx_b2, &mdkit_voice_trx_b2, 1.3467f,
};
static const struct voice_param p_efm_bd[] = {
    P("PTCH", 36, PITCH), P("DEC", 76, ENV), P("RAMP", 64, PITCH), P("RDEC", 55, PITCH),
    P("MOD", 64, MOD), P("MFRQ", 64, MOD), P("MDEC", 32, MOD), P("MFB", 127, MOD),
};
static const struct voice_desc v_efm_bd = {
    "EFM-BD", FAM_EFM, N(p_efm_bd), 0, 14, p_efm_bd, &mdkit_voice_efm_bd, 1.5898f,
};
static const struct voice_param p_efm_sd[] = {
    P("PTCH", 64, PITCH), P("DEC", 55, ENV), P("NOIS", 64, TIMBRE), P("NDEC", 64, ENV),
    P("MOD", 64, MOD), P("MFRQ", 32, MOD), P("MDEC", 44, MOD), P("HPF", 16, TIMBRE),
};
static const struct voice_desc v_efm_sd = {
    "EFM-SD", FAM_EFM, N(p_efm_sd), 0, 17, p_efm_sd, &mdkit_voice_efm_sd, 1.4457f,
};
static const struct voice_param p_efm_xt[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("RAMP", 38, PITCH), P("RDEC", 87, PITCH),
    P("MOD", 48, MOD), P("MFRQ", 84, MOD), P("MDEC", 55, MOD), P("CLIC", 127, TIMBRE),
};
static const struct voice_desc v_efm_xt = {
    "EFM-XT", FAM_EFM, N(p_efm_xt), 0, 15, p_efm_xt, &mdkit_voice_efm_xt, 1.8599f,
};
static const struct voice_param p_efm_cp[] = {
    P("PTCH", 83, PITCH), P("DEC", 41, ENV), P("CLPS", 64, TIMBRE), P("CDEC", 36, ENV),
    P("MOD", 32, MOD), P("MFRQ", 64, MOD), P("MDEC", 127, MOD), P("HPF", 32, TIMBRE),
};
static const struct voice_desc v_efm_cp = {
    "EFM-CP", FAM_EFM, N(p_efm_cp), 0, 16, p_efm_cp, &mdkit_voice_efm_cp, 1.5504f,
};
static const struct voice_param p_efm_rs[] = {
    P("PTCH", 64, PITCH), P("DEC", 32, ENV), P("MOD", 64, MOD), P("HPF", 32, TIMBRE),
    P("SNAR", 64, TIMBRE), P("SPTC", 64, TIMBRE), P("SDEC", 44, ENV), P("SMOD", 64, MOD),
};
static const struct voice_desc v_efm_rs = {
    "EFM-RS", FAM_EFM, N(p_efm_rs), 0, 18, p_efm_rs, &mdkit_voice_efm_rs, 1.1270f,
};
static const struct voice_param p_efm_cb[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("SNAP", 64, TIMBRE), P("FB", 96, MOD),
    P("MOD", 64, MOD), P("MFRQ", 64, MOD), P("MDEC", 64, MOD),
};
static const struct voice_desc v_efm_cb = {
    "EFM-CB", FAM_EFM, N(p_efm_cb), 0, 19, p_efm_cb, &mdkit_voice_efm_cb, 1.5952f,
};
static const struct voice_param p_efm_hh[] = {
    P("PTCH", 96, PITCH), P("DEC", 32, ENV), P("TREM", 0, MOD), P("TFRQ", 0, MOD),
    P("MOD", 64, MOD), P("MFRQ", 64, MOD), P("MDEC", 64, MOD), P("FB", 127, MOD),
};
static const struct voice_desc v_efm_hh = {
    "EFM-HH", FAM_EFM, N(p_efm_hh), 0, 19, p_efm_hh, &mdkit_voice_efm_hh, 1.0000f,
};
static const struct voice_param p_efm_cy[] = {
    P("PTCH", 64, PITCH), P("DEC", 72, ENV), P("FB", 96, MOD), P("HPF", 127, TIMBRE),
    P("MOD", 64, MOD), P("MFRQ", 32, MOD), P("MDEC", 64, MOD),
};
static const struct voice_desc v_efm_cy = {
    "EFM-CY", FAM_EFM, N(p_efm_cy), 0, 26, p_efm_cy, &mdkit_voice_efm_cy, 1.7036f,
};
static const struct voice_param p_pi_bd[] = {
    P("PTCH", 80, PITCH), P("DEC", 26, ENV), P("HAMR", 96, TIMBRE),
    P("TENS", 29, TIMBRE), P("DAMP", 122, TIMBRE),
};
static const struct voice_desc v_pi_bd = {
    "PI-BD", FAM_PI, N(p_pi_bd), 0, 53, p_pi_bd, &mdkit_voice_pi_bd, 1.0000f,
};
static const struct voice_param p_pi_sd[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("HARD", 64, TIMBRE), P("RING", 16, TIMBRE),
    P("TENS", 0, TIMBRE), P("RVOL", 127, TIMBRE), P("RDEC", 96, ENV),
};
static const struct voice_desc v_pi_sd = {
    "PI-SD", FAM_PI, N(p_pi_sd), 0, 61, p_pi_sd, &mdkit_voice_pi_sd, 1.0000f,
};
static const struct voice_param p_pi_mt[] = {
    P("PTCH", 22, PITCH), P("DEC", 24, ENV), P("HARD", 127, TIMBRE), P("HAMR", 127, TIMBRE),
    P("TUNE", 127, TIMBRE), P("DAMP", 96, TIMBRE), P("SIZE", 96, TIMBRE), P("POS", 64, TIMBRE),
};
static const struct voice_desc v_pi_mt = {
    "PI-MT", FAM_PI, N(p_pi_mt), 0, 49, p_pi_mt, &mdkit_voice_pi_mt, 1.0000f,
};
static const struct voice_param p_pi_ml[] = {
    P("PTCH", 64, PITCH), P("DEC", 64, ENV), P("HARD", 127, TIMBRE), P("TENS", 0, TIMBRE),
};
static const struct voice_desc v_pi_ml = {
    "PI-ML", FAM_PI, N(p_pi_ml), 0, 37, p_pi_ml, &mdkit_voice_pi_ml, 2.0664f,
};
static const struct voice_param p_pi_ma[] = {
    P("GRNS", 99, TIMBRE), P("DEC", 0, ENV), P("GLEN", 72, TIMBRE), P("SIZE", 96, TIMBRE),
    P("HARD", 64, TIMBRE),
};
static const struct voice_desc v_pi_ma = {
    "PI-MA", FAM_PI, N(p_pi_ma), 0, 14, p_pi_ma, &mdkit_voice_pi_ma, 1.7753f,
};
static const struct voice_param p_pi_rs[] = {
    P("PTCH", 96, PITCH), P("DEC", 48, ENV), P("HARD", 64, TIMBRE), P("RING", 64, TIMBRE),
    P("RVOL", 64, TIMBRE), P("RDEC", 64, ENV),
};
static const struct voice_desc v_pi_rs = {
    "PI-RS", FAM_PI, N(p_pi_rs), 0, 59, p_pi_rs, &mdkit_voice_pi_rs, 1.0000f,
};
static const struct voice_param p_pi_rc[] = {
    P("PTCH", 64, PITCH), P("DEC", 70, ENV), P("HARD", 96, TIMBRE), P("RING", 32, TIMBRE),
    P("AG", 127, TIMBRE), P("AU", 127, TIMBRE), P("BR", 64, TIMBRE), P("GRAB", 127, ENV),
};
static const struct voice_desc v_pi_rc = {
    "PI-RC", FAM_PI, N(p_pi_rc), 0, 50, p_pi_rc, &mdkit_voice_pi_rc, 2.2225f,
};
static const struct voice_param p_pi_cc[] = {
    P("PTCH", 64, PITCH), P("DEC", 70, ENV), P("HARD", 96, TIMBRE), P("RING", 32, TIMBRE),
    P("AG", 127, TIMBRE), P("AU", 127, TIMBRE), P("BR", 64, TIMBRE), P("GRAB", 127, ENV),
};
static const struct voice_desc v_pi_cc = {
    "PI-CC", FAM_PI, N(p_pi_cc), 0, 50, p_pi_cc, &mdkit_voice_pi_cc, 2.2907f,
};
static const struct voice_param p_pi_hh[] = {
    P("PTCH", 64, PITCH), P("DEC", 70, ENV), P("CLSN", 96, TIMBRE), P("RING", 32, TIMBRE),
    P("AG", 127, TIMBRE), P("AU", 127, TIMBRE), P("BR", 64, TIMBRE), P("CLOS", 127, ENV),
};
static const struct voice_desc v_pi_hh = {
    "PI-HH", FAM_PI, N(p_pi_hh), 0, 50, p_pi_hh, &mdkit_voice_pi_hh, 1.5769f,
};

static const struct voice_param p_gnd_sn[] = {
    P("PTCH", 73, PITCH), P("DEC", 96, ENV), P("RAMP", 0, PITCH), P("RDEC", 0, PITCH),
};
static const struct voice_desc v_gnd_sn = {
    "GND-SN", FAM_GND, N(p_gnd_sn), 0, 7, p_gnd_sn, &mnmd_voice_gnd_sn, 4.6226f,
};
static const struct voice_param p_gnd_ns[] = {
    P("DEC", 64, ENV),
};
static const struct voice_desc v_gnd_ns = {
    "GND-NS", FAM_GND, N(p_gnd_ns), 0, 6, p_gnd_ns, &mnmd_voice_gnd_ns, 2.2057f,
};
static const struct voice_param p_gnd_im[] = {
    P("UP", 64, ENV), P("UVAL", 127, LEVEL), P("DOWN", 0, ENV), P("DVAL", 127, LEVEL),
};
static const struct voice_desc v_gnd_im = {
    "GND-IM", FAM_GND, N(p_gnd_im), VF_BUSY, 6, p_gnd_im, &mnmd_voice_gnd_im.v, 1.5210f,
};

#define MM (VF_PITCH_IN | VF_GATED)
static const struct voice_param p_swave_saw[] = {
    P("UNIL", 0, TIMBRE), P("UNIW", 0, TIMBRE), P("UNIX", 0, TIMBRE), P("SUBX", 0, TIMBRE),
    P("SUB1", 0, TIMBRE), P("SUB2", 0, TIMBRE), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_swave_saw = {
    "SW-SAW", FAM_MNM, N(p_swave_saw), MM, 24, p_swave_saw, &mnmd_voice_swave_saw.v, 21.1072f,
};
static const struct voice_param p_sid_6581[] = {
    P("PW", 0, TIMBRE), P("PWAD", 0, MOD), C("PWRS", 96, MOD, ch_offon), C("WAVE", 0, TIMBRE, ch_wave),
    C("MOD", 0, MOD, ch_sidmod), S("MSRC", 0, MOD, ch_msrc, 2), P("MFRQ", 64, MOD), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_sid_6581 = {
    "SID-6581", FAM_MNM, N(p_sid_6581), MM | VF_SOURCE_IN, 18, p_sid_6581, &mnmd_voice_sid_6581.v, 1.7337f,
};

static const struct voice_param p_swave_pulse[] = {
    P("UNIL", 0, TIMBRE), P("UNIW", 0, TIMBRE), P("SUB1", 0, TIMBRE), P("SUB2", 0, TIMBRE),
    P("PW", 64, TIMBRE), P("PWAD", 0, MOD), C("PWRS", 0, MOD, ch_offon), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_swave_pulse = {
    "SW-PULSE", FAM_MNM, N(p_swave_pulse), MM, 25, p_swave_pulse, &mnmd_voice_swave_pulse.v, 6.3954f,
};
/* The engine's interval steps: tempered semitones, and just ratios beside
 * them (3:2 = +7.02 semitones). */
static const char *const l_ens[] = {
    "-12", "-11", "-10", "-9", "-8", "-3:2", "-7", "-6", "-5", "-4:3", "-4", "-5:4", "-6:5", "-3", "-2", "-1",
    "OFF", "+1", "+2", "+3", "+6:5", "+5:4", "+4", "+4:3", "+5", "+6", "+7", "+3:2", "+8", "+9", "+10", "+11",
    "+12",
};
static const struct param_choice ch_ens = { 33, 0, l_ens, mnmd_swave_ens_step };
static const struct voice_param p_swave_ens[] = {
    C("PCH2", 63, PITCH, ch_ens), C("PCH3", 63, PITCH, ch_ens), C("PCH4", 63, PITCH, ch_ens), P("WAVE", 0, TIMBRE),
    P("PW", 64, TIMBRE), P("CHRL", 0, MOD), P("CHRW", 127, MOD), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_swave_ens = {
    "SW-ENS", FAM_MNM, N(p_swave_ens), MM, 28, p_swave_ens, &mnmd_voice_swave_ens.v, 15.5874f,
};
static const struct voice_param p_fmpstat[] = {
    C("1FRQ", 60, MOD, ch_ratio), P("1FIN", 64, PITCH), P("1ENV", 80, ENV), P("1FB", 30, MOD),
    C("2FRQ", 80, MOD, ch_ratio), P("2VOL", 64, MOD), P("TONE", 98, TIMBRE), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_fmpstat = {
    "FM-STAT", FAM_MNM, N(p_fmpstat), MM, 10, p_fmpstat, &mnmd_voice_fmpstat.v, 1.3553f,
};
static const struct voice_param p_fmppar[] = {
    C("1FRQ", 60, MOD, ch_ratio), P("1ENV", 64, ENV), C("2FRQ", 80, MOD, ch_ratio), P("2ENV", 64, ENV),
    C("3FRQ", 102, MOD, ch_ratio), P("3ENV", 80, ENV), P("TONE", 98, TIMBRE), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_fmppar = {
    "FM-PAR", FAM_MNM, N(p_fmppar), MM, 10, p_fmppar, &mnmd_voice_fmppar.v, 1.3606f,
};
static const struct voice_param p_fmpdyn[] = {
    P("1FRQ", 64, MOD), P("1FEN", 64, ENV), P("1VOL", 64, MOD), P("1VEN", 64, ENV),
    P("2FRQ", 74, MOD), P("2ENV", 80, ENV), P("2FB", 30, MOD), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_fmpdyn = {
    "FM-DYN", FAM_MNM, N(p_fmpdyn), MM, 10, p_fmpdyn, &mnmd_voice_fmpdyn.v, 1.3934f,
};
static const struct voice_param p_vo_6[] = {
    P("VOC1", 64, TIMBRE), P("VOC2", 64, TIMBRE), C("VSW", 96, MOD, ch_offon), P("VOIC", 0, TIMBRE),
    C("CONS", 0, TIMBRE, ch_cons), P("CLEN", 64, ENV), P("CVOL", 64, LEVEL), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_vo_6 = {
    "VO-6", FAM_MNM, N(p_vo_6), MM | VF_ENV_IN, 40, p_vo_6, &mnmd_voice_vo_6.v, 5.0152f,
};
static const struct voice_param p_gnd_sin[] = {
    P("TUNE", 64, PITCH),
};
static const struct voice_desc v_gnd_sin = {
    "GND-SIN", FAM_MNM, N(p_gnd_sin), MM, 6, p_gnd_sin, &mnmd_voice_gnd_sin.v, 0.9639f,
};
static const struct voice_param p_gnd_nois[] = {
    P("ST", 0, LEVEL), P("RED", 0, TIMBRE), C("STON", 0, MOD, ch_offon), P("TUNE", 64, PITCH),
    P("RES", 0, TIMBRE),
};
static const struct voice_desc v_gnd_nois = {
    "GND-NOIS", FAM_MNM, N(p_gnd_nois), MM, 11, p_gnd_nois, &mnmd_voice_gnd_nois.v, 13.6611f,
};

/* The WAVE family: the Monomachine's DPRO machines, on the channel's wave list. Names, defaults
 * and slots as the Monomachine's (DPRO-SPEC.md), blanks dropped; the voices' own gain is set
 * by tools/levels.sh as for the others. */
static const char *const l_sync[] = { "OFF", "OWN", "CH1", "CH2", "CH3", "CH4", "CH5", "CH6", "CH7", "CH8" };
static int sync_step(unsigned v)
{
    return v < 43 ? 0 : v < 86 ? 1 : 2 + (int)((v - 86) * 8 / 42);
}
static const struct param_choice ch_sync = { 10, 0, l_sync, sync_step };
#define WV (VF_PITCH_IN | VF_GATED | VF_WAVES)
static const struct voice_param p_dp_wave[] = {
    P("WAVE", 0, TIMBRE), P("WP", 0, TIMBRE), P("WPM", 0, MOD), C("WPRS", 96, MOD, ch_offon),
    S("SYNC", 0, MOD, ch_sync, 2), P("SFRQ", 0, MOD), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_dp_wave = {
    "DP-WAVE", FAM_WAVE, N(p_dp_wave), WV | VF_SOURCE_IN, 16, p_dp_wave, &mnmd_voice_dp_wave.p.v, 7.4398f,
};
static const struct voice_param p_dp_ddrw[] = {
    P("WAV1", 0, TIMBRE), P("MIX", 64, TIMBRE), P("WAV2", 0, TIMBRE), P("TIME", 0, ENV),
    P("BR1", 0, TIMBRE), P("WID", 0, MOD), P("BR2", 0, TIMBRE), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_dp_ddrw = {
    "DP-DDRW", FAM_WAVE, N(p_dp_ddrw), WV, 52, p_dp_ddrw, &mnmd_voice_dp_ddrw.p.v, 2.1950f,
};
static const struct voice_param p_dp_dens[] = {
    C("PCH2", 63, PITCH, ch_ens), C("PCH3", 63, PITCH, ch_ens), C("PCH4", 63, PITCH, ch_ens), P("WAVE", 0, TIMBRE),
    P("CHRL", 0, MOD), P("CHRW", 0, MOD), P("TUNE", 64, PITCH),
};
static const struct voice_desc v_dp_dens = {
    "DP-DENS", FAM_WAVE, N(p_dp_dens), WV, 66, p_dp_dens, &mnmd_voice_dp_dens.p.v, 9.1325f,
};

unsigned mdkit_noise_salt;

const struct voice_desc *const voices[VOICE_COUNT] = {
    0,
    &v_trx_bd,
    &v_trx_sd,
    &v_trx_xt,
    &v_trx_cp,
    &v_trx_rs,
    &v_trx_cb,
    &v_trx_ch,
    &v_trx_oh,
    &v_trx_cy,
    &v_trx_ma,
    &v_trx_cl,
    &v_trx_xc,
    &v_trx_b2,
    &v_efm_bd,
    &v_efm_sd,
    &v_efm_xt,
    &v_efm_cp,
    &v_efm_rs,
    &v_efm_cb,
    &v_efm_hh,
    &v_efm_cy,
    &v_pi_bd,
    &v_pi_sd,
    &v_pi_mt,
    &v_pi_ml,
    &v_pi_ma,
    &v_pi_rs,
    &v_pi_rc,
    &v_pi_cc,
    &v_pi_hh,
    &v_gnd_sn,
    &v_gnd_ns,
    &v_gnd_im,
    &v_swave_saw,
    &v_sid_6581,
    &v_swave_pulse,
    &v_swave_ens,
    &v_fmpstat,
    &v_fmppar,
    &v_fmpdyn,
    &v_vo_6,
    &v_gnd_sin,
    &v_gnd_nois,
    &v_dp_wave,
    &v_dp_ddrw,
    &v_dp_dens,
};

/* Picker order: by instrument, as ui.c machine_grid. */
static const uint8_t fam_trx[] = { 1, 13, 2, 3, 12, 4, 5, 6, 11, 10, 7, 8, 9 };
static const uint8_t fam_efm[] = { 14, 15, 16, 17, 18, 19, 20, 21 };
static const uint8_t fam_pi[] = { 22, 23, 24, 25, 27, 26, 30, 28, 29 };
static const uint8_t fam_gnd[] = { 31, 32, 33 };
static const uint8_t fam_mnm[] = { 34, 35, 36, 37, 38, 39, 40, 41, 42, 43 };
static const uint8_t fam_wave[] = { 44, 45, 46 };

const struct family_desc families[FAMILY_COUNT] = {
    [FAM_TRX] = { "TRX", N(fam_trx), fam_trx },
    [FAM_EFM] = { "EFM", N(fam_efm), fam_efm },
    [FAM_PI] = { "PI", N(fam_pi), fam_pi },
    [FAM_GND] = { "GND", N(fam_gnd), fam_gnd },
    [FAM_MNM] = { "MNM", N(fam_mnm), fam_mnm },
    [FAM_WAVE] = { "WAVE", N(fam_wave), fam_wave },
};
