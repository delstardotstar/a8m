#ifndef WAVECVT_H_INCLUDED
#define WAVECVT_H_INCLUDED

#include <stdint.h>

/*
 * The DPRO machines' native wave formats and the conversion of a frame (a
 * run of points cut from a file) into them. Pure functions: no card, no
 * allocation, no audio-side use (the callers convert at load).
 *
 * WAVE: a table of WAVE_POINTS signed 12-bit values (int16).
 * DDRW/DENS: a bank slot of 9 levels (1024, 512 ... 4 points; level N holds
 * the harmonics below N/2), each level's points in the top of a 16-bit
 * word, and the fade points (harmonics below N/4 of level N, level N-1's
 * words' low bytes, high byte in the even word).
 */

#define WAVE_POINTS         512
#define WAVE_SLOTS          32
#define WAVE_TABLES         (WAVE_SLOTS + 1)    /* + the guard (the last slot repeated) */
#define BANK_SLOTS          64
#define BANK_WORDS          2048
#define BANK_LEVELS         9
#define BANK_PEAK           4000.0f             /* the largest point of a slot, 16-bit scale */
/* The Monomachine's WAVE clips a table's value at +-1024 on the way into its filters (measured), so a
 * full-scale 12-bit wave would be hard-clipped to half its height: user waves peak just under that. */
#define WAVE_PEAK           1023.0f

/* Frame cutting. */
#define FRAME_SINGLE_MAX    2048u   /* a file of at most this many points is one frame */
#define FRAME_POINTS        2048u   /* the naive frame length */
/* Files above this many points are rejected (TOO LONG). */
#define WAVE_FILE_MAX_POINTS 1048576u
/* A bank is built from the file's points box-averaged to at most this many. */
#define BANK_MID_POINTS     8192u

struct bank_slot {
    int16_t pt[BANK_WORDS];
    uint8_t fade[BANK_WORDS];
};

extern const uint16_t bank_level_off[BANK_LEVELS];
extern const uint16_t bank_level_len[BANK_LEVELS];

/* One point of a file's data, folded to mono: p holds the frame (channels
 * of bits-bit integers, or 32-bit floats), (L + R) / 2 for stereo; in +-1. */
float wave_point(const uint8_t *p, unsigned channels, unsigned bits, int is_float);

/* Cuts a file of `points` points into frames: a `clm ` frame size (0 if the
 * file has none) gives frames of that many points (as many as fit); else a
 * file of up to FRAME_SINGLE_MAX points is one frame; else frames of
 * FRAME_POINTS. Either way, when more than `room` frames fit they are evenly
 * spaced across the file (first and last included). Writes up to `room` frame starts and returns
 * how many; *len is the frame length. 0 if no frame fits. */
unsigned wave_cut(uint32_t points, uint32_t clm, unsigned room, uint32_t *start, uint32_t *len);

/* Point i of 512 of a frame of n points: floor(i * n / 512) (nearest point,
 * shorter frames repeat points, longer drop them). */
static inline uint32_t wave_pick(uint32_t i, uint32_t n)
{
    return (uint32_t)((uint64_t)i * n / WAVE_POINTS);
}

/* 512 picked points (any scale) to the 12-bit table: mean removed, peak
 * to WAVE_PEAK, rounded. A silent frame gives zeros. */
void wave_to_table(const float *picks, int16_t *out);

/* A frame's points box-averaged to at most BANK_MID_POINTS: bin j of m takes
 * the points from j*n/m to (j+1)*n/m. */
static inline uint32_t bank_mid_points(uint32_t n)
{
    return n < BANK_MID_POINTS ? n : BANK_MID_POINTS;
}

/* The bank slot from the m points of a frame (m <= BANK_MID_POINTS): mean
 * removed, resampled to level 0's 1024 points by keeping the harmonics
 * below 512 (those that fit), then the levels and fade points, one gain
 * for the largest point of all at BANK_PEAK. Runs the job above to the end. */
void wave_to_bank(const float *mid, uint32_t m, struct bank_slot *out);

/* The same conversion in bounded steps (one at a time): begin, then step until
 * it returns 1 (`out` written, `mid` read throughout). A step is about
 * BANK_STEP_OPS ops of work, a fraction of a millisecond on the A8. The
 * harmonics come from an FFT (Bluestein for lengths that are not powers of
 * two), so the whole takes tens of steps. */
#define BANK_STEP_OPS 8192
void bank_job_begin(const float *mid, uint32_t m, struct bank_slot *out);
int bank_job_step(void);

/* The built-in waves (n = 0..WAVE_BUILTIN-1): one cycle each, 1024 points. */
#define WAVE_BUILTIN 8
void wave_builtin(unsigned n, float *cycle);

#endif
