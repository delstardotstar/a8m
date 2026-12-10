// The WAVE family's raw output at default controls on the host, as the firmware's check_dump renders it
// (built-in waves, one trigger, 32-frame renders, +7 semitones at frame 11008): emu/voicecost.py compares the two.
// usage: dprohost wave|ddrw|dens  (prints float32s)
#include <cstdio>
#include <cstring>
#include <vector>
extern "C" {
#include "voices.h"
#include "wavecvt.h"
}
extern const wave_voice mnmd_voice_dp_wave, mnmd_voice_dp_ddrw, mnmd_voice_dp_dens;
unsigned mdkit_noise_salt;

int main(int argc, char** argv) {
    const wave_voice* v = !strcmp(argv[1], "wave") ? &mnmd_voice_dp_wave : !strcmp(argv[1], "ddrw") ? &mnmd_voice_dp_ddrw : &mnmd_voice_dp_dens;
    static int16_t table[WAVE_TABLES * WAVE_POINTS];
    static bank_slot bank[BANK_SLOTS];
    static float cycle[1024], pick[WAVE_POINTS];
    wave_set ws = {v->kind, WAVE_BUILTIN, 1, table, bank};
    for (unsigned n = 0; n < WAVE_BUILTIN; ++n) {
        wave_builtin(n, cycle);
        if (v->kind == WS_WAVE) {
            for (unsigned i = 0; i < WAVE_POINTS; ++i) pick[i] = cycle[wave_pick(i, 1024)];
            wave_to_table(pick, table + n * WAVE_POINTS);
        } else {
            wave_to_bank(cycle, 1024, &bank[n]);
        }
    }
    for (unsigned n = WAVE_BUILTIN; v->kind == WS_WAVE && n < WAVE_TABLES; ++n)
        std::memcpy(table + n * WAVE_POINTS, table + (WAVE_BUILTIN - 1) * WAVE_POINTS, sizeof(int16_t) * WAVE_POINTS);
    static const unsigned char defs[3][8] = {{0, 0, 0, 96, 0, 0, 64, 0}, {0, 64, 0, 0, 0, 0, 0, 64}, {63, 63, 63, 0, 0, 0, 64, 0}};
    const unsigned char* d = defs[!strcmp(argv[1], "wave") ? 0 : !strcmp(argv[1], "ddrw") ? 1 : 2];
    unsigned n = !strcmp(argv[1], "ddrw") ? 8 : 7;
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    v->p.v.init(state);
    v->set_waves(state, &ws);
    for (unsigned i = 0; i < n; ++i) v->p.v.set_control(state, i, d[i]);
    v->p.v.trigger(state);
    float buf[32];
    for (int k = 0; k < 22050; k += 32) {
        if (k == 11008) v->p.set_pitch(state, 38229);   // check_dump's pitch move: +7 semitones
        v->p.v.render(state, buf, 32);
        std::fwrite(buf, 4, 32, stdout);
    }
    return 0;
}
