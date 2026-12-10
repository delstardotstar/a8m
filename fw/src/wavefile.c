#include "wavefile.h"

#include <string.h>

static float frame_buf[WF_READ_ALL];
static float picks[WAVE_POINTS];
static float mid[BANK_MID_POINTS];
static uint32_t mid_n[BANK_MID_POINTS];

int wf_check(const struct wf_src *src)
{
    return !src->points ? WF_EMPTY : src->points > WAVE_FILE_MAX_POINTS ? WF_TOO_LONG : WF_OK;
}

void wf_begin(struct wf_frame *f, const struct wf_src *src, uint32_t start, uint32_t len, int bank)
{
    f->src = src;
    f->bank = (uint8_t)bank;
    f->start = start;
    f->len = len;
    f->got = 0;
    f->pick = 0;
    f->converting = 0;
}

static void read_whole(const struct wf_src *s, uint32_t start, uint32_t len, float *dst)
{
    uint32_t n = 0;

    if (s->seek(s->ctx, start)) {
        n = s->next(s->ctx, dst, len);
    }
    for (uint32_t i = n; i < len; i++) {
        dst[i] = 0;
    }
}

int wf_step(struct wf_frame *f, void *out)
{
    const struct wf_src *s = f->src;
    uint32_t len = f->len;

    if (f->converting) {
        return bank_job_step();
    }
    if (!f->bank) {
        if (len <= WF_READ_ALL) {
            read_whole(s, f->start, len, frame_buf);
            for (unsigned i = 0; i < WAVE_POINTS; i++) {
                picks[i] = frame_buf[wave_pick(i, len)];
            }
        } else {
            for (unsigned k = 0; k < WF_STEP_PICKS && f->pick < WAVE_POINTS; k++, f->pick++) {
                float v = 0;

                if (s->seek(s->ctx, f->start + wave_pick(f->pick, len))) {
                    s->next(s->ctx, &v, 1);
                }
                picks[f->pick] = v;
            }
            if (f->pick < WAVE_POINTS) {
                return 0;
            }
        }
        wave_to_table(picks, (int16_t *)out);
        return 1;
    }
    {
        uint32_t m = bank_mid_points(len);

        if (len <= BANK_MID_POINTS) {
            read_whole(s, f->start, len, mid);
        } else {
            uint32_t end = f->got + WF_STEP_POINTS < len ? f->got + WF_STEP_POINTS : len;

            if (!f->got) {
                memset(mid, 0, sizeof(mid));
                memset(mid_n, 0, sizeof(mid_n));
                f->bin = f->rem = 0;
                s->seek(s->ctx, f->start);
            }
            while (f->got < end) {
                uint32_t n = end - f->got < WF_READ_ALL ? end - f->got : WF_READ_ALL, r = s->next(s->ctx, frame_buf, n);

                if (!r) {
                    f->got = len;
                    break;
                }
                for (uint32_t k = 0; k < r; k++, f->got++) {
                    mid[f->bin] += frame_buf[k];
                    mid_n[f->bin]++;
                    f->rem += m;
                    if (f->rem >= len) {
                        f->rem -= len;
                        f->bin++;
                    }
                }
            }
            if (f->got < len) {
                return 0;
            }
            for (uint32_t b = 0; b < m; b++) {
                mid[b] = mid_n[b] ? mid[b] / (float)mid_n[b] : 0.0f;
            }
        }
        bank_job_begin(mid, m, (struct bank_slot *)out);
        f->converting = 1;
    }
    return 0;
}
