#ifndef WAVEFILE_H_INCLUDED
#define WAVEFILE_H_INCLUDED

#include <stdint.h>

#include "wavecvt.h"

/*
 * A frame of a file converted into a wave, in bounded steps and bounded
 * memory (static scratch, no allocation; one conversion at a time). The
 * file is reached only through a wf_src, so the card reader (wavelist.c)
 * and the host tests share the code.
 *
 * DP-WAVE takes 512 picked points of the frame: a frame up to WF_READ_ALL
 * points is read whole, a longer one by seeking to each pick. The banks
 * take the frame box-averaged to at most BANK_MID_POINTS points, read a
 * step of WF_STEP_POINTS at a time. Either way a step reads at most
 * WF_STEP_POINTS points (WF_STEP_PICKS seeks), whatever the file's size. A
 * bank's build is then bank_job_step()s of BANK_STEP_OPS each.
 */

#define WF_READ_ALL     4096u
#define WF_STEP_POINTS  4096u
#define WF_STEP_PICKS   8u

struct wf_src {
    uint32_t points;                    /* in the file */
    uint32_t frame_points;              /* a `clm ` chunk's frame size, 0 if none */
    int (*seek)(void *ctx, uint32_t point);                         /* 1 if it is in the file */
    uint32_t (*next)(void *ctx, float *out, uint32_t n);            /* points read on from the position */
    void *ctx;
};

enum { WF_OK, WF_TOO_LONG, WF_EMPTY };

/* Whether the file can be cut at all: WF_TOO_LONG above WAVE_FILE_MAX_POINTS. */
int wf_check(const struct wf_src *src);

struct wf_frame {
    const struct wf_src *src;
    uint8_t bank;                       /* the bank format, else the WAVE table */
    uint32_t start, len, got;
    unsigned pick;
    uint32_t bin, rem;                  /* the box-average bin of point `got`: floor(got * m / len), and the remainder */
    uint8_t converting;                 /* the bank's points are read; its build runs (wavecvt.h) */
};

void wf_begin(struct wf_frame *f, const struct wf_src *src, uint32_t start, uint32_t len, int bank);
/* One bounded step; 1 when the frame is converted into `out` (an int16
 * WAVE_POINTS table, or a bank_slot), else 0 (call again). A short or failed
 * read leaves the missing points silent. */
int wf_step(struct wf_frame *f, void *out);

#endif
