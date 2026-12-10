#include "voice.hpp"
#include "swave.hpp"
#include "sid_6581.hpp"
#include "fmp.hpp"
#include "vo_6.hpp"
#include "gnd_sin.hpp"
#include "gnd_nois.hpp"

// Names and slots: MNMD's machines/<id>/definition.json (SYN page,
// top row then bottom, blanks dropped); defaults: Monomachine OS 1.32B.
MNMD_IDLE_SYNTH(mnmd_voice_swave_saw, swave_saw, "SW-SAW", ("UNIL", "UNIW", "UNIX", "SUBX", "SUB1", "SUB2", "TUNE"),
           (0, 1, 2, 4, 5, 6, 7), (0, 0, 0, 0, 0, 0, 64))
MNMD_FREE_SYNTH(mnmd_voice_sid_6581, sid_6581, "SID-6581", ("PW", "PWAD", "PWRS", "WAVE", "MOD", "MSRC", "MFRQ", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (0, 0, 96, 0, 0, 0, 64, 64))
MNMD_IDLE_SYNTH(mnmd_voice_swave_pulse, swave_pulse, "SW-PULSE", ("UNIL", "UNIW", "SUB1", "SUB2", "PW", "PWAD", "PWRS", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (0, 0, 0, 0, 64, 0, 0, 64))
MNMD_IDLE_SYNTH(mnmd_voice_swave_ens, swave_ens, "SW-ENS", ("PCH2", "PCH3", "PCH4", "WAVE", "PW", "CHRL", "CHRW", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (63, 63, 63, 0, 64, 0, 127, 64))
MNMD_FREE_SYNTH(mnmd_voice_fmpstat, fmpstat, "FM-STAT", ("1FRQ", "1FIN", "1ENV", "1FB", "2FRQ", "2VOL", "TONE", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (60, 64, 80, 30, 80, 64, 98, 64))
MNMD_FREE_SYNTH(mnmd_voice_fmppar, fmppar, "FM-PAR", ("1FRQ", "1ENV", "2FRQ", "2ENV", "3FRQ", "3ENV", "TONE", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (60, 64, 80, 64, 102, 80, 98, 64))
MNMD_FREE_SYNTH(mnmd_voice_fmpdyn, fmpdyn, "FM-DYN", ("1FRQ", "1FEN", "1VOL", "1VEN", "2FRQ", "2ENV", "2FB", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (64, 64, 64, 64, 74, 80, 30, 64))
MNMD_FREE_SYNTH(mnmd_voice_vo_6, vo_6, "VO-6", ("VOC1", "VOC2", "VSW", "VOIC", "CONS", "CLEN", "CVOL", "TUNE"),
           (0, 1, 2, 3, 4, 5, 6, 7), (64, 64, 96, 0, 0, 64, 64, 64))
MNMD_STEADY_SYNTH(mnmd_voice_gnd_sin, gnd_sin, "GND-SIN", ("TUNE"), (7), (64))
MNMD_STEADY_SYNTH(mnmd_voice_gnd_nois, gnd_nois, "GND-NOIS", ("ST", "RED", "STON", "TUNE", "RES"), (0, 1, 2, 7, 5),
           (0, 0, 0, 64, 0))

extern "C" int mnmd_fmp_ratio_step(unsigned v) { return md::fmp::ratio_step(v < 128 ? v : 127); }
extern "C" int mnmd_swave_ens_step(unsigned v) { return v < 128 ? md::swave_ens::step_of[v] : 0; }
extern "C" void mnmd_tables_init(void) { md::sid_6581::init_tables(); md::swave::init_tables(); }
