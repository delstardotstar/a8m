/*
 * The Machinedrum producer's sine, built once at boot (fw/mdkit/LOCAL_CHANGES,
 * "Behaviour changes"): Y(n) = 2 C Y(n-1) - Y(n-2) on 48-bit fractions with
 * C = cos(2 pi / 32768), Y(0) = 0, Y(1) = sin(2 pi / 32768); the word is the
 * top 24 bits. The truncations and the 48-bit saturation (it clips twice,
 * near n = 24575, shifting the last quarter by 1.5 samples) are part of it.
 */
#include "mdkit_tables.h"
#include "mdkit_trx_coef.h"

uint32_t mdkit_sine[MDKIT_SINE_SIZE];

static int64_t sine_step(int64_t y1, int64_t y2)
{
    const int64_t c_hi = 0x7fffff, c_lo = 0xd88586;
    const int64_t yh = y1 >> 24, yl = y1 & 0xffffff;
    int64_t p = c_lo * yl * 2;
    p = (p >> 24) + c_hi * yl * 2;
    p += yh * c_lo * 2;
    p = (p >> 24) + c_hi * yh * 2;
    int64_t y = p * 2 - y2;
    const int64_t top = (INT64_C(1) << 47) - 1;
    if (y > top) y = top;
    if (y < -top - 1) y = -top - 1;
    return y;
}

uint32_t mdkit_model_memory[MDKIT_MODEL_MEMORY_SIZE];

void mdkit_model_memory_fill(uint32_t (*calc)(unsigned))
{
    static int filled;

    if (!filled) {
        for (unsigned i = 0; i < 256; i++) {
            mdkit_model_memory[i] = calc(i);
        }
        for (unsigned i = 256; i < MDKIT_MODEL_MEMORY_SIZE; i++) {
            mdkit_model_memory[i] = (uint32_t)mdkit_law_trx_coef[i - 256] & 0xffffffu;
        }
        filled = 1;
    }
}

uint32_t mdkit_metal_rom[MDKIT_METAL_ROM_SIZE];

void mdkit_metal_rom_fill(uint32_t (*calc)(uint32_t))
{
    static int filled;

    if (!filled) {
        for (uint32_t i = 0; i < MDKIT_METAL_ROM_SIZE; i++) {
            mdkit_metal_rom[i] = calc(MDKIT_METAL_ROM_BASE + i);
        }
        filled = 1;
    }
}

void mdkit_tables_init(void)
{
    int64_t y2 = 0, y1 = INT64_C(0x0006487ed46b);
    mdkit_sine[0] = 0;
    mdkit_sine[1] = (uint32_t)(y1 >> 24) & 0xffffffu;
    for (unsigned n = 2; n < MDKIT_SINE_SIZE; n++) {
        const int64_t y = sine_step(y1, y2);
        mdkit_sine[n] = (uint32_t)(y >> 24) & 0xffffffu;
        y2 = y1;
        y1 = y;
    }
}
