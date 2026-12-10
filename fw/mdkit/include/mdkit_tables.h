/* Local addition (see ../LOCAL_CHANGES): the producer sine, one 15-bit
 * table for every voice, filled once by mdkit_tables_init(). */
#ifndef MDKIT_TABLES_H
#define MDKIT_TABLES_H
#include <stdint.h>

#define MDKIT_SINE_SIZE 32768u

extern uint32_t mdkit_sine[MDKIT_SINE_SIZE];
#define mdkit_sine_efm mdkit_sine
#define mdkit_sine_xt  mdkit_sine
#define mdkit_sine_trx mdkit_sine

void mdkit_tables_init(void);

/* TRX voices' "model memory" (CB CH CL CP CY MA OH RS SD, all identical):
 * filled on the first such voice's init, words 0-255 with its own function,
 * the two coefficient blocks from the law in fw/src/mdkit_trx_coef.h. */
#define MDKIT_MODEL_MEMORY_SIZE 8448u
extern uint32_t mdkit_model_memory[MDKIT_MODEL_MEMORY_SIZE];
void mdkit_model_memory_fill(uint32_t (*calc)(unsigned));

/* PI-RC/CC/HH ROM (identical in the three), 0x140000-0x14ffff: filled on
 * the first such voice's init with its own function. */
#define MDKIT_METAL_ROM_BASE 0x140000u
#define MDKIT_METAL_ROM_SIZE 0x10000u
extern uint32_t mdkit_metal_rom[MDKIT_METAL_ROM_SIZE];
void mdkit_metal_rom_fill(uint32_t (*calc)(uint32_t));

#endif
