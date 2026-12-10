#include "voice.hpp"

// Weak so hosts that link no voices.c (the MM harness) still link; voices.c's definition wins.
extern "C" {
__attribute__((weak)) unsigned mdkit_noise_salt = 0;
}

namespace mnmd {
u32 owners;
const u32 middle_c[opxy::block_frames] = {
#define C8 md::kit::middle_c, md::kit::middle_c, md::kit::middle_c, md::kit::middle_c, \
           md::kit::middle_c, md::kit::middle_c, md::kit::middle_c, md::kit::middle_c
    C8, C8, C8, C8, C8, C8, C8, C8
#undef C8
};
}
