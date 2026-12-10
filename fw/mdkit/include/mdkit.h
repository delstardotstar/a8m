/* SPDX-License-Identifier: CC0-1.0
 * mdkit.h - standalone Machinedrum voice API.
 *
 * A voice is a caller-owned state block plus four operations. Controls are
 * 0..127, output is mono float at 44.1 kHz. One state block per instance.
 */
#ifndef MDKIT_H
#define MDKIT_H
#include <stddef.h>

#define MDKIT_MAX_CONTROLS 8u

typedef struct mdkit_voice {
    const char *name;
    unsigned machine_id;
    unsigned control_count;
    const char *const *control_names;
    size_t state_bytes;
    void (*init)(void *state);
    void (*set_control)(void *state, unsigned index, unsigned value);
    void (*trigger)(void *state);
    void (*render)(void *state, float *out, unsigned frames);
    /* control_count entries, in control_names order; NULL means midpoint (64). */
    const unsigned char *control_defaults;
    /* Ours (LOCAL_CHANGES); NULL where a voice has no control clock. idle
     * runs the control clock for `blocks` internal 32-sample blocks without
     * rendering (time passing while the caller does not render the voice);
     * latch moves every control straight to its last set value. Controls
     * set before the first render latch by themselves. */
    void (*idle)(void *state, unsigned blocks);
    void (*latch)(void *state);
} mdkit_voice;

/* Added to the noise generators' start values (ours, LOCAL_CHANGES): 0
 * plays upstream's noise. The firmware sets it around a Stereo/Right
 * voice's calls so a pair's noise decorrelates; GND-NS reads it only at
 * init, to start that voice further along its sequence. */
#ifdef __cplusplus
extern "C" {
#endif
extern unsigned mdkit_noise_salt;
#ifdef __cplusplus
}
#endif

#endif /* MDKIT_H */
