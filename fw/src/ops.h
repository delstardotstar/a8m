#ifndef OPS_H_INCLUDED
#define OPS_H_INCLUDED

#include "preset.h"

/*
 * Pure helpers of the Channel/Zone Ops and truncation. Freestanding
 * (host-tested by tools/ymltest.sh).
 */

#define SLICES_MAX  8

/* Boundaries b[0..n] of n slices of [start, end): b[0] = start, b[n] = end. */
void slices_equal(uint32_t start, uint32_t end, int n, uint32_t *b);

/*
 * Onset-based slicing of frames [start, end) of a sample (planes in the
 * samples.h Q31 format; r == l for mono) into n slices: the n-1 strongest
 * onsets, at least a minimum spacing apart; fewer onsets than that are
 * made up by halving the longest slice. b as for slices_equal.
 *
 * Detector: the signal (L+R)/2 is cut into hops of 256 frames (doubled
 * until there are at most 8192) and each hop's mean absolute first
 * difference (a high-pass energy, so tonal bass and DC don't hide a hit) is
 * taken in log2 against a floor 80 dB below the loudest hop. A hop's onset
 * strength is its rise over the mean of the three hops before it. Local
 * maxima above 0.25 (1.5 dB) are candidates; the strongest are taken
 * greedily when they are at least max(30 ms, 1/(8n) of the region) from
 * those taken and from both ends. Each is then moved to the first frame
 * within a hop either side whose first difference reaches a quarter of
 * that neighbourhood's largest.
 */
void slices_chop(const int32_t *l, const int32_t *r, uint32_t start, uint32_t end, uint32_t rate, int n,
                 uint32_t *b);

/*
 * A zone's points for a sample cut to frames [from, to) of its old_frames:
 * everything is moved down by from and clamped into the new length; an end
 * or loop end at the new end becomes POS_END.
 */
void zone_trim(struct zone_cfg *z, uint32_t from, uint32_t to, uint32_t old_frames);

/*
 * A sampler channel's zone list: zones 0..n-1 have a sample, the last one's
 * MinVoltage is -5 V. A Stereo/Right side applies the same operations to
 * its own list (stock 2.0), so each side keeps its own boundaries.
 */
int zones_count(const struct sampler_cfg *s);

/* Spreads the zones' MinVoltages evenly over the RANGE's span (+-5 V or
 * 0..5 V, the last zone -5 V); ZR_SPLIT leaves them. The append, delete and
 * insert below call it. */
void zones_spread(struct sampler_cfg *s);

/* RAM-only memory of the boundaries RANGE left behind. */
struct zones_stash {
    int16_t minv[ZONES];
    uint32_t sig;               /* the list as the spread left it */
    uint8_t n, have;
};

/* Sets RANGE. Leaving SPLIT keeps its boundaries in k and spreads; back on
 * SPLIT they return if the list is still as the spread left it (boundaries,
 * count and sources), else it takes the layout stock's appends make (the
 * bottom zone halved each time: 0, -2.5, -3.75 ...). */
void zones_set_range(struct sampler_cfg *s, int range, struct zones_stash *k);

/* Appends z as the new last zone; under ZR_SPLIT the zone above takes the
 * lower half of its range. Returns its index, -1 if all are used. */
int zones_append(struct sampler_cfg *s, const struct zone_cfg *z);

/* Removes zone z; the ones below move up with their own settings. */
void zones_delete(struct sampler_cfg *s, int z);

/* Duplicates zone z in front of itself: the copy takes the upper half of
 * the zone's range; the last zone is lost when all are used. */
void zones_insert(struct sampler_cfg *s, int z);

/* Reverses the order of zones z..z+n-1, keeping their voltage ranges. */
void zones_flip(struct sampler_cfg *s, int z, int n);

/* The Stereo/Right zone that follows master zone m: a copy, playing the
 * other plane of a stereo sample, else the same file. */
void zone_follow(struct zone_cfg *r, const struct zone_cfg *m, int stereo);

/* Right zone r mirrors master zone m when its source fields (machine, smp,
 * side, ctrl, mod, beats) equal those of zone_follow(m, stereo). Positions,
 * pitch, level, minv and the Tallent overrides do not decide it. */
int zone_mirrors(const struct zone_cfg *r, const struct zone_cfg *m, int stereo);

/* Stores zone_follow copies of master zones count(r)..upto-1 on r (bit k of
 * stereo: master zone k is a stereo sample), so r holds no gap before them. */
void zones_fill(const struct sampler_cfg *m, struct sampler_cfg *r, int upto, unsigned stereo);

/* Right zones k < min(rn, n) take the master's MinVoltage, except that the
 * master's closing -5.00 stays off a right zone with stored zones after it. */
void zones_minv_sync(const struct sampler_cfg *m, struct sampler_cfg *r);

/* Stereo/Right r's boundary z (zone z's MinVoltage, z < the master's count - 1)
 * is its own: r stores all of the master's zones and holds another value.
 * The master's closing boundary and zones past it have no master value. */
int zones_bound_own(const struct sampler_cfg *m, const struct sampler_cfg *r, int z);

/* The zone list whose MinVoltages select on r: its own when it holds more
 * zones than the master or any boundary is its own, else the master's. */
const struct zone_cfg *zones_bounds(const struct sampler_cfg *m, const struct sampler_cfg *r);

/* r's zones from `from` up take the master's MinVoltages (zones just stored). */
void zones_minv_fill(const struct sampler_cfg *m, struct sampler_cfg *r, int from);

/*
 * After master m's zone z got a new source (n: the master's zone count
 * before; mir: right zone z mirrored the zone as it was; bit k of stereo:
 * master zone k is a stereo sample, bit z the new pick), Stereo/Right side
 * r follows as stock 2.0 does: its zone z becomes zone_follow of it. A
 * mirrored zone follows; an own one only a stereo pick, which claims it. A
 * zone past r's end stays past-end (the engine reads the master's) unless
 * it is the "++" zone and r held n zones, or the pick is stereo (zones
 * rn..z-1 are stored first). Returns 1 if r changed.
 */
int zones_sr_follow(const struct sampler_cfg *m, struct sampler_cfg *r, int z, int mir, int n, unsigned stereo);

/* "- -" on r's own zone z: it mirrors the master's zone z again (stays in
 * place) when the master has one, else it is deleted. */
void zones_unown(const struct sampler_cfg *m, struct sampler_cfg *r, int z, unsigned stereo);

#endif
