#include "wavecvt.h"

const uint16_t bank_level_off[BANK_LEVELS] = { 0x000, 0x400, 0x600, 0x700, 0x780, 0x7c0, 0x7e0, 0x7f0, 0x7f8 };
const uint16_t bank_level_len[BANK_LEVELS] = { 1024, 512, 256, 128, 64, 32, 16, 8, 4 };

float wave_point(const uint8_t *p, unsigned channels, unsigned bits, int is_float)
{
    float v[2] = { 0, 0 };

    for (unsigned c = 0; c < channels; c++, p += bits / 8) {
        switch (bits) {
        case 8:
            v[c] = ((float)p[0] - 128.0f) * (1.0f / 128.0f);
            break;
        case 16:
            v[c] = (float)(int16_t)(p[0] | p[1] << 8) * (1.0f / 32768.0f);
            break;
        case 24:
            v[c] = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) *
                   (1.0f / 8388608.0f);
            break;
        default:
            if (is_float) {
                union { uint32_t u; float f; } x = { (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                                                     (uint32_t)p[3] << 24 };

                v[c] = x.f > 1.0f ? 1.0f : x.f < -1.0f ? -1.0f : x.f == x.f ? x.f : 0.0f;
            } else {
                v[c] = (float)(int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                                         (uint32_t)p[3] << 24) * (1.0f / 2147483648.0f);
            }
        }
    }
    return channels == 2 ? (v[0] + v[1]) * 0.5f : v[0];
}

unsigned wave_cut(uint32_t points, uint32_t clm, unsigned room, uint32_t *start, uint32_t *len)
{
    uint32_t size, total;
    unsigned n;

    if (!room || points < 2) {
        return 0;
    }
    if (clm >= 2 && clm <= points) {
        size = clm;
        total = points / size;
        n = total < room ? (unsigned)total : room;
        for (unsigned k = 0; k < n; k++) {
            start[k] = n > 1 ? (uint32_t)((uint64_t)k * (total - 1) / (n - 1)) * size : 0;
        }
    } else if (points <= FRAME_SINGLE_MAX) {
        size = points;
        n = 1;
        start[0] = 0;
    } else {
        size = FRAME_POINTS;
        total = points / size;
        n = total < room ? (unsigned)total : room;
        for (unsigned k = 0; k < n; k++) {
            start[k] = n > 1 ? (uint32_t)((uint64_t)k * (total - 1) / (n - 1)) * size : 0;
        }
    }
    *len = size;
    return n;
}

void wave_to_table(const float *picks, int16_t *out)
{
    double mean = 0;
    float peak = 0;
    float t[WAVE_POINTS];

    for (unsigned i = 0; i < WAVE_POINTS; i++) {
        mean += picks[i];
    }
    mean /= WAVE_POINTS;
    for (unsigned i = 0; i < WAVE_POINTS; i++) {
        t[i] = (float)(picks[i] - mean);
        float a = t[i] < 0 ? -t[i] : t[i];
        peak = a > peak ? a : peak;
    }
    float g = peak > 1e-9f ? WAVE_PEAK / peak : 0.0f;
    for (unsigned i = 0; i < WAVE_POINTS; i++) {
        float v = t[i] * g;
        int r = (int)(v < 0 ? v - 0.5f : v + 0.5f);
        out[i] = (int16_t)(r < -2048 ? -2048 : r > 2047 ? 2047 : r);
    }
}

/* cos and sin of a (|a| <= 1.6): Taylor series in double. */
static void cos_sin(double a, double *c, double *s)
{
    double a2 = a * a;

    *c = 1 - a2 / 2 * (1 - a2 / 12 * (1 - a2 / 30 * (1 - a2 / 56 * (1 - a2 / 90 * (1 - a2 / 132 * (1 - a2 / 182 * (1 - a2 / 240)))))));
    *s = a * (1 - a2 / 6 * (1 - a2 / 20 * (1 - a2 / 42 * (1 - a2 / 72 * (1 - a2 / 110 * (1 - a2 / 156 * (1 - a2 / 210 * (1 - a2 / 272))))))));
}

static double renorm(double x, double y)
{
    return 1.5 - 0.5 * (x * x + y * y);
}

/* A bank slot is built by a job of bounded steps: the frame's harmonics by
 * an FFT (a power-of-two frame directly, any other length by Bluestein's
 * chirp-z, so the result is the exact DFT), then each level's points and
 * fade points by an inverse FFT of the harmonics it keeps. The scratch
 * below is static: one job at a time. */
#define KMAX        511
#define FFT_MAX     16384u      /* the smallest power of two >= 2 * BANK_MID_POINTS - 1 */
#define SYN_FFT_MAX 1024u

static float ar[FFT_MAX], ai[FFT_MAX], br[FFT_MAX], bi[FFT_MAX];
static float wr[BANK_MID_POINTS], wi[BANK_MID_POINTS];
static float twc[FFT_MAX / 2], tws[FFT_MAX / 2];
static float xr[KMAX + 1], xi[KMAX + 1];
static float lvl[BANK_WORDS], fdl[BANK_WORDS];

struct fft {
    float *re, *im;
    unsigned n, bits, i, h, base, k;
    int sign;
};

/* Costs in ops, against BANK_STEP_OPS a step. */
#define COST_REV    2
#define COST_BFLY   4
#define COST_TW     4
#define COST_ELEM   1

static void fft_begin(struct fft *f, float *re, float *im, unsigned n, int sign)
{
    f->re = re;
    f->im = im;
    f->n = n;
    f->bits = 0;
    while ((1u << f->bits) < n) {
        f->bits++;
    }
    f->sign = sign;
    f->i = f->h = f->base = f->k = 0;
}

/* Runs the transform while *left > 0; 1 when done. The twiddles are the
 * job's table of tw_n points (a multiple of n). */
static int fft_run(struct fft *f, int *left, unsigned tw_n)
{
    unsigned n = f->n;
    float *re = f->re, *im = f->im;

    if (!f->h) {
        while (f->i < n) {
            unsigned i = f->i, j = 0;

            if (*left <= 0) {
                return 0;
            }
            for (unsigned b = 0; b < f->bits; b++) {
                j |= ((i >> b) & 1u) << (f->bits - 1 - b);
            }
            if (j > i) {
                float t = re[i];

                re[i] = re[j];
                re[j] = t;
                t = im[i];
                im[i] = im[j];
                im[j] = t;
            }
            f->i++;
            *left -= COST_REV;
        }
        f->h = 1;
        f->base = f->k = 0;
    }
    while (f->h < n) {
        unsigned h = f->h, step = tw_n / (2 * h);

        while (f->base < n) {
            while (f->k < h) {
                unsigned p, q, t;
                float c, s, xr_, xi_;

                if (*left <= 0) {
                    return 0;
                }
                p = f->base + f->k;
                q = p + h;
                t = f->k * step;
                c = twc[t];
                s = f->sign < 0 ? -tws[t] : tws[t];
                xr_ = re[q] * c - im[q] * s;
                xi_ = re[q] * s + im[q] * c;
                re[q] = re[p] - xr_;
                im[q] = im[p] - xi_;
                re[p] += xr_;
                im[p] += xi_;
                f->k++;
                *left -= COST_BFLY;
            }
            f->k = 0;
            f->base += 2 * h;
        }
        f->base = 0;
        f->h = 2 * h;
    }
    return 1;
}

enum { PH_TW, PH_MEAN, PH_CHIRP, PH_LOAD, PH_FFT_A, PH_LOADB, PH_FFT_B, PH_MUL, PH_IFFT_A, PH_SPEC,
       PH_SYN_LOAD, PH_SYN_FFT, PH_SYN_STORE, PH_OUT, PH_DONE };

static struct {
    const float *mid;
    uint32_t m;
    struct bank_slot *out;
    unsigned phase, kmax, n_fft, tw_n, bluestein;
    unsigned i, level, fade;
    double mean, x, y, cr, ci, dr, di, er, ei;
    float peak;
    struct fft f;
} J;

void bank_job_begin(const float *mid, uint32_t m, struct bank_slot *out)
{
    J.mid = mid;
    J.m = m;
    J.out = out;
    for (unsigned i = 0; i < BANK_WORDS; i++) {
        out->pt[i] = 0;
        out->fade[i] = 0;
    }
    J.kmax = m >= 3 ? (unsigned)((m - 1) / 2) : 0;
    if (J.kmax > KMAX) {
        J.kmax = KMAX;
    }
    if (!J.kmax) {
        J.phase = PH_DONE;
        return;
    }
    J.bluestein = (m & (m - 1)) != 0;
    J.n_fft = 4;
    while (J.n_fft < (J.bluestein ? 2 * m - 1 : m)) {
        J.n_fft *= 2;
    }
    J.tw_n = J.n_fft < SYN_FFT_MAX ? SYN_FFT_MAX : J.n_fft;
    cos_sin(6.283185307179586 / J.tw_n, &J.er, &J.ei);
    J.x = 1;
    J.y = 0;
    J.mean = 0;
    J.i = 0;
    J.peak = 0;
    J.phase = PH_TW;
}

static void next(unsigned phase)
{
    J.phase = phase;
    J.i = 0;
}

static void fft_phase(int *left, unsigned next_phase)
{
    if (fft_run(&J.f, left, J.tw_n)) {
        next(next_phase);
    }
}

int bank_job_step(void)
{
    int left = BANK_STEP_OPS;
    unsigned m = J.m;

    while (left > 0 && J.phase != PH_DONE) {
        switch (J.phase) {
        case PH_TW:
            for (; J.i < J.tw_n / 2 && left > 0; J.i++, left -= COST_TW) {
                twc[J.i] = (float)J.x;
                tws[J.i] = (float)J.y;
                double nx = J.x * J.er - J.y * J.ei;
                J.y = J.x * J.ei + J.y * J.er;
                J.x = nx;
                if ((J.i & 255) == 255) {
                    double r = renorm(J.x, J.y);

                    J.x *= r;
                    J.y *= r;
                }
            }
            if (J.i >= J.tw_n / 2) {
                next(PH_MEAN);
            }
            break;
        case PH_MEAN:
            for (; J.i < m && left > 0; J.i++, left -= COST_ELEM) {
                J.mean += J.mid[J.i];
            }
            if (J.i >= m) {
                J.mean /= m;
                if (J.bluestein) {
                    double c1, s1;

                    cos_sin(3.141592653589793 / m, &c1, &s1);
                    J.cr = 1;
                    J.ci = 0;
                    J.dr = c1;
                    J.di = -s1;
                    J.er = c1 * c1 - s1 * s1;
                    J.ei = -2 * c1 * s1;
                    next(PH_CHIRP);
                } else {
                    next(PH_LOAD);
                }
            }
            break;
        case PH_CHIRP:
            /* w_n = exp(-i pi n^2 / m): w_(n+1) = w_n d_n, d_(n+1) = d_n e, d_0 = exp(-i pi / m), e = d_0^2 */
            for (; J.i < m && left > 0; J.i++, left -= 3 * COST_ELEM) {
                double nr, ni;

                wr[J.i] = (float)J.cr;
                wi[J.i] = (float)J.ci;
                nr = J.cr * J.dr - J.ci * J.di;
                ni = J.cr * J.di + J.ci * J.dr;
                J.cr = nr;
                J.ci = ni;
                nr = J.dr * J.er - J.di * J.ei;
                ni = J.dr * J.ei + J.di * J.er;
                J.dr = nr;
                J.di = ni;
                if ((J.i & 255) == 255) {
                    double r = renorm(J.cr, J.ci), q = renorm(J.dr, J.di);

                    J.cr *= r;
                    J.ci *= r;
                    J.dr *= q;
                    J.di *= q;
                }
            }
            if (J.i >= m) {
                next(PH_LOAD);
            }
            break;
        case PH_LOAD:
            for (; J.i < J.n_fft && left > 0; J.i++, left -= COST_ELEM) {
                float v = J.i < m ? (float)(J.mid[J.i] - J.mean) : 0.0f;

                ar[J.i] = J.bluestein && J.i < m ? v * wr[J.i] : v;
                ai[J.i] = J.bluestein && J.i < m ? v * wi[J.i] : 0.0f;
            }
            if (J.i >= J.n_fft) {
                fft_begin(&J.f, ar, ai, J.n_fft, -1);
                next(PH_FFT_A);
            }
            break;
        case PH_FFT_A:
            fft_phase(&left, J.bluestein ? PH_LOADB : PH_SPEC);
            break;
        case PH_LOADB:
            /* b_n = conj(w_n), b_(N-n) = b_n */
            for (; J.i < J.n_fft && left > 0; J.i++, left -= COST_ELEM) {
                unsigned src = J.i < m ? J.i : J.i > J.n_fft - m ? J.n_fft - J.i : m;

                br[J.i] = src < m ? wr[src] : 0.0f;
                bi[J.i] = src < m ? -wi[src] : 0.0f;
            }
            if (J.i >= J.n_fft) {
                fft_begin(&J.f, br, bi, J.n_fft, -1);
                next(PH_FFT_B);
            }
            break;
        case PH_FFT_B:
            fft_phase(&left, PH_MUL);
            break;
        case PH_MUL:
            for (; J.i < J.n_fft && left > 0; J.i++, left -= COST_ELEM) {
                float re = ar[J.i] * br[J.i] - ai[J.i] * bi[J.i];

                ai[J.i] = ar[J.i] * bi[J.i] + ai[J.i] * br[J.i];
                ar[J.i] = re;
            }
            if (J.i >= J.n_fft) {
                fft_begin(&J.f, ar, ai, J.n_fft, 1);
                next(PH_IFFT_A);
            }
            break;
        case PH_IFFT_A:
            fft_phase(&left, PH_SPEC);
            break;
        case PH_SPEC:
            /* X_k = sum v e^(-2 pi i k j / m), k = 1..kmax */
            for (; J.i < J.kmax && left > 0; J.i++, left -= COST_ELEM) {
                unsigned k = J.i + 1;

                if (J.bluestein) {
                    float sc = 1.0f / (float)J.n_fft;

                    xr[k] = (ar[k] * wr[k] - ai[k] * wi[k]) * sc;
                    xi[k] = (ar[k] * wi[k] + ai[k] * wr[k]) * sc;
                } else {
                    xr[k] = ar[k];
                    xi[k] = ai[k];
                }
            }
            if (J.i >= J.kmax) {
                J.level = J.fade = 0;
                next(PH_SYN_LOAD);
            }
            break;
        case PH_SYN_LOAD: {
            unsigned n = bank_level_len[J.level], below = J.fade ? (n / 4 < 1 ? 1 : n / 4) : n / 2;
            unsigned top = below - 1 < J.kmax ? below - 1 : J.kmax;

            for (unsigned k = 0; k < n; k++) {
                ar[k] = k >= 1 && k <= top ? xr[k] : 0.0f;
                ai[k] = k >= 1 && k <= top ? xi[k] : 0.0f;
            }
            left -= (int)n * COST_ELEM;
            fft_begin(&J.f, ar, ai, n, 1);
            next(PH_SYN_FFT);
            break;
        }
        case PH_SYN_FFT:
            fft_phase(&left, PH_SYN_STORE);
            break;
        case PH_SYN_STORE: {
            unsigned n = bank_level_len[J.level], off = bank_level_off[J.level];
            float *dst = J.fade ? fdl : lvl, sc = 2.0f / (float)m;

            for (unsigned i = 0; i < n; i++) {
                float y = ar[i] * sc, a = y < 0 ? -y : y;

                dst[off + i] = y;
                J.peak = a > J.peak ? a : J.peak;
            }
            left -= (int)n * COST_ELEM;
            if (!J.fade && J.level > 0) {
                J.fade = 1;
            } else {
                J.level++;
                J.fade = 0;
            }
            if (J.level >= BANK_LEVELS) {
                next(PH_OUT);
            } else {
                next(PH_SYN_LOAD);
            }
            break;
        }
        case PH_OUT: {
            float g = J.peak < 1e-9f ? 0.0f : BANK_PEAK / J.peak;

            if (g == 0.0f) {
                J.phase = PH_DONE;
                break;
            }
            for (; J.i < BANK_WORDS && left > 0; J.i++, left -= 2 * COST_ELEM) {
                float v = lvl[J.i] * g;

                J.out->pt[J.i] = (int16_t)(int)(v < 0 ? v - 0.5f : v + 0.5f);
                if (J.i < BANK_WORDS / 2 - 4) {
                    v = fdl[BANK_WORDS / 2 + J.i] * g;
                    uint16_t w = (uint16_t)(int16_t)(int)(v < 0 ? v - 0.5f : v + 0.5f);

                    J.out->fade[2 * J.i] = (uint8_t)(w >> 8);
                    J.out->fade[2 * J.i + 1] = (uint8_t)w;
                }
            }
            if (J.i >= BANK_WORDS) {
                J.phase = PH_DONE;
            }
            break;
        }
        }
    }
    return J.phase == PH_DONE;
}

void wave_to_bank(const float *mid, uint32_t m, struct bank_slot *out)
{
    bank_job_begin(mid, m, out);
    while (!bank_job_step()) {
    }
}

/* The unit-circle rotation table: cos and sin of 2 pi i / n, i < n (n >= 4). */
static void rot_table(unsigned n, float *c, float *s)
{
    double cs, sn, x = 1, y = 0;

    cos_sin(6.283185307179586 / n, &cs, &sn);
    for (unsigned i = 0; i < n; i++) {
        c[i] = (float)x;
        s[i] = (float)y;
        double nx = x * cs - y * sn;
        y = x * sn + y * cs;
        x = nx;
        if ((i & 255) == 255) {
            double r = renorm(x, y);
            x *= r;
            y *= r;
        }
    }
}

void wave_builtin(unsigned n, float *c)
{
    static float rc[1024], rs[1024];

    rot_table(1024, rc, rs);
    for (unsigned i = 0; i < 1024; i++) {
        float t = (float)i / 1024.0f;
        float v = 0;

        switch (n) {
        case 0:  v = rs[i]; break;                                                   /* sine */
        case 1:  v = t < 0.25f ? 4 * t : t < 0.75f ? 2 - 4 * t : 4 * t - 4; break;   /* triangle */
        case 2:  v = 1 - 2 * t; break;                                               /* saw */
        case 3:  v = t < 0.5f ? 1.0f : -1.0f; break;                                 /* square */
        case 4:  v = t < 0.25f ? 1.0f : -1.0f; break;                                /* pulse, quarter duty */
        case 5:                                                                      /* soft: harmonics 1/2^k */
            for (unsigned k = 1, d = 1; k <= 8; k++, d *= 2) {
                v += rs[(k * i) & 1023] / (float)d;
            }
            break;
        case 6:                                                                      /* saw, 8 harmonics */
            for (unsigned k = 1; k <= 8; k++) {
                v += rs[(k * i) & 1023] / (float)k;
            }
            break;
        default:                                                                     /* triangle, 7 harmonics */
            for (unsigned k = 1; k <= 7; k += 2) {
                v += rc[(k * i) & 1023] / (float)(k * k);
            }
            break;
        }
        c[i] = v;
    }
}
