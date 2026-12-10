/*
 * Writes the stock-form presets of tools/zones.c with whichever tree it is built
 * against: SRC=tools/zones-stock.c tools/presets.sh OUTDIR (main tree and zones
 * tree), then diff the folders.
 */
#include <stdio.h>
#include <stdlib.h>
#include "yml.h"
#include "zones-stock.h"

static const char *name_of(unsigned smp)
{
    static const char *const n[] = { "", "Sine.wav", "Click.wav", "160-09L.wav", "160-09R.wav" };

    return smp < 5 ? n[smp] : "";
}

int main(int argc, char **argv)
{
    static struct preset q;
    static char out[65536];

    if (argc != 2) {
        fprintf(stderr, "usage: zones-stock OUTDIR\n");
        return 2;
    }
    yml_sample_name = name_of;
    for (unsigned i = 0; i < sizeof(stock_slots) / sizeof(stock_slots[0]); i++) {
        char path[512];
        FILE *f;
        int n;

        stock_build(&q, stock_slots[i]);
        n = yml_write(&q, NULL, stock_slots[i], out, sizeof(out));
        snprintf(path, sizeof(path), "%s/prst%03d.yml", argv[1], stock_slots[i]);
        f = fopen(path, "wb");
        if (n < 0 || !f || fwrite(out, 1, (size_t)n, f) != (size_t)n) {
            perror(path);
            return 1;
        }
        fclose(f);
    }
    return 0;
}
