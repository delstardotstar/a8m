#ifndef WAVELIST_H_INCLUDED
#define WAVELIST_H_INCLUDED

#include "voices.h"

/*
 * The wave lists of the WAVE-family machines (DP-WAVE, DP-DDRW, DP-DENS):
 * each channel's picked files (channel_cfg.wave_files) converted, at load
 * and whenever the list, the machine or a file changes, into the machine's
 * native waves (wavecvt.h), held in the sample pool. Main loop only; the
 * audio side reads the published wave_set.
 *
 * Files are read from the card as they are, a frame at a time, never
 * loaded whole: DP-WAVE takes 512 picked points of a frame, the banks a
 * box-averaged frame of at most BANK_MID_POINTS points.
 */

/* What a file of the list came to. */
enum {
    WL_PENDING,     /* not converted yet */
    WL_OK,
    WL_MISSING,     /* named by the preset, not in the folder */
    WL_BAD,         /* unusable WAV (its entry's err says why) */
    WL_LONG,        /* more than WAVE_FILE_MAX_POINTS points: TOO LONG */
    WL_NOMEM,       /* the pool is full */
    WL_NOSLOT,      /* the list's slots are used up before this file */
    WL_NOCARD       /* the file could not be opened or read (the front card) */
};

/* Converts what live-preset channels need, a step at a time. */
void wavelist_poll(void);
/* True while a conversion is under way. */
int wavelist_busy(void);

/* A rebuild only replaces the published waves when it is complete: the files
 * the old set already holds (same file, same header) are copied across, the
 * others read from the card. A card fault (WL_NOCARD) during a rebuild keeps
 * the old set playing (a first build is published with those files silent)
 * and the rows say why; wavelist_card_back, when a card mounts, tries again.
 * The hook runs before a rebuild starts (the UI re-checks the card there). */
void wavelist_card_hook(int (*fn)(void));
void wavelist_card_back(void);
/* True while a channel waits for the card to come back. */
int wavelist_waiting(void);
/* True while the channel's last rebuild failed (its rows say which files). */
int wavelist_failed(int ch);
/* Reads every file of the channel's list again and rebuilds (the old waves play until it is done). */
void wavelist_reload(int ch);

/* The channel's published waves for the audio side (a channel that plays
 * its own list: preset_param_channel); 0 until built (the machine is silent). */
const struct wave_set *wavelist_set(int ch);
/* Changes whenever the published set is replaced or withdrawn, even if the pointer comes back the same. */
uint32_t wavelist_gen(int ch);

/* Channel ch's file k: its status (WL_*) and how many waves it gave. */
int wavelist_status(int ch, int k, int *waves);
/* Waves in the channel's list (0: none yet). */
int wavelist_count(int ch);

/* What the list holds now, whether or not it is converted yet (for the selector):
 * slots of the channel's machine (0 if it plays no wave list); a file's status
 * and the waves it gives with `room` slots left (a file that gives nothing
 * playable counts as one silent wave); entry k's status, first slot and waves. */
unsigned wavelist_slots(int ch);
/* Waves a file of `points` points (clm frame size `clm`) gives with `room` slots left: 1 if it is too long. */
unsigned wavelist_waves(uint32_t points, uint32_t clm, unsigned room);
int wavelist_file(unsigned smp, unsigned room, int *waves);
int wavelist_entry(int ch, int k, int *first, int *waves);

/* The sample pool was emptied: published waves are gone. */
void wavelist_pool_reset(void);

#endif
