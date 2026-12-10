/* Native twin of fw/src/main.c check_dump, for emu/voicecost.py --ref.
 * Built with -DSYM=<descriptor symbol> [-DPITCHED] against another tree's
 * voice sources. usage: voicecost_ref DEFAULT... (one per parameter). */
#include <stdio.h>
#include <stdlib.h>
#include "mdkit.h"
#include "mdkit_tables.h"

/* fw/src/voices.c defines it (0 in the check run); older trees lack it. */
__attribute__((weak)) unsigned mdkit_noise_salt;

#define CHECK_FRAMES 22050
#define CHECK_MOVE 11008
#define CHECK_OCTAVES 38229

#ifdef PITCHED
/* Layout of struct pitched_voice in fw/src/voices.h; that header needs the firmware. */
struct pitched_voice {
    mdkit_voice v;
    void (*set_pitch)(void *state, int32_t octaves);
    void (*set_source)(void *state, int32_t octaves);
};
extern const struct pitched_voice SYM;
#define VOICE (&SYM.v)
#else
extern const mdkit_voice SYM;
#define VOICE (&SYM)
#endif

int main(int argc, char **argv) {
    const mdkit_voice *v = VOICE;
    void *st;
    float buf[32];
    if (posix_memalign(&st, 16, v->state_bytes + 16)) return 1;
    mdkit_tables_init();
    v->init(st);
    for (int i = 1; i < argc; i++)
        v->set_control(st, i - 1, (unsigned)atoi(argv[i]));
    v->trigger(st);
    for (int n = 0; n < CHECK_FRAMES; n += 32) {
#ifdef PITCHED
        if (n == CHECK_MOVE) SYM.set_pitch(st, CHECK_OCTAVES);
#endif
        v->render(st, buf, 32);
        fwrite(buf, 4, 32, stdout);
    }
    return 0;
}
