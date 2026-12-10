/* Host test for the wave-list pool use and the MISSING placeholder; built by tools/wltest.sh. */
#include "samples.h"
#include "voices.h"
#include "preset.h"
#include "wavelist.h"
#include "wavecvt.h"
#include "ff.h"
#include "mmc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t __sample_pool[1u << 20] __attribute__((aligned(64)));
struct preset preset;
const char *mmc_error;
int mmc_use_dma;
int mmc_som_writable;

uint32_t time_us(void)
{
    static uint32_t t;
    return t += 10;
}

#define FAKE_FILES 12
static struct {
    const char *name;
    uint8_t *data;
    uint32_t size;
    unsigned reads;
} fake[FAKE_FILES];
static int card_up, fake_n, reads_left = -1;

static int fake_find(const char *name)
{
    const char *b = strrchr(name, '/');

    b = b ? b + 1 : name;
    for (int i = 0; i < fake_n; i++) {
        if (!strcmp(fake[i].name, b)) {
            return i;
        }
    }
    return -1;
}

static FRESULT fake_open(FIL *f, const char *name)
{
    int i = fake_find(name);

    if (!card_up) {
        return FR_NOT_READY;
    }
    if (i < 0) {
        return FR_NO_FILE;
    }
    memset(f, 0, sizeof(*f));
    f->flag = (BYTE)(i + 1);
    f->obj.objsize = fake[i].size;
    fake[i].reads++;
    return FR_OK;
}

FRESULT f_open(FIL *f, const TCHAR *p, BYTE m) { (void)m; return fake_open(f, p); }
FRESULT f_open_at(FIL *f, const DIR *d, DWORD p, const TCHAR *n) { (void)d; (void)p; return fake_open(f, n); }
FRESULT f_close(FIL *f) { (void)f; return FR_OK; }
FRESULT f_lseek(FIL *f, FSIZE_t o)
{
    if (!card_up) {
        return FR_DISK_ERR;
    }
    f->fptr = o;
    return FR_OK;
}
FRESULT f_read(FIL *f, void *b, UINT n, UINT *r)
{
    uint32_t sz = fake[f->flag - 1].size;

    *r = 0;
    if (!card_up || reads_left == 0) {
        return FR_DISK_ERR;
    }
    if (reads_left > 0) {
        reads_left--;
    }
    n = f->fptr + n > sz ? (UINT)(sz - f->fptr) : n;
    memcpy(b, fake[f->flag - 1].data + f->fptr, n);
    f->fptr += n;
    *r = n;
    return FR_OK;
}

static void nop_set(void *s, const struct wave_set *w) { (void)s; (void)w; }
static const struct wave_voice dp_bank = { .set_waves = nop_set, .kind = WS_BANK };
static const struct wave_voice dp_table = { .set_waves = nop_set, .kind = WS_WAVE };
static const struct voice_desc dp = { .flags = VF_WAVES, .ops = (const void *)&dp_bank };
static const struct voice_desc dpw = { .flags = VF_WAVES, .ops = (const void *)&dp_table };
const struct voice_desc *const voices[VOICE_COUNT] = { [5] = &dp, [6] = &dpw };

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void test_release(void)
{
    uint32_t used0 = samples_pool_used();
    uint8_t *a = samples_aux(300000), *b = samples_aux(300000);

    CHECK(a && b, "two buffers fit");
    samples_aux_release(b, 300000);
    samples_aux_release(a, 300000);
    CHECK(samples_pool_used() == used0, "release returns the space: %u vs %u", samples_pool_used(), used0);
    a = samples_aux(100);
    b = samples_aux(100);
    samples_aux_release(a, 100);
    CHECK(samples_pool_used() == used0 + 256, "only the last block is given back");
    samples_aux_release(b, 100);
    samples_aux_release(a, 100);
    CHECK(samples_pool_used() == used0, "both given back in order");
}

static void test_switch(void)
{
    uint32_t size = samples_pool_size(), used;
    uint8_t *f;

    wavelist_pool_reset();
    preset.ch[0].s.zone[0].machine = 5;
    f = samples_aux(size - samples_pool_used() - 500000u);
    CHECK(f != 0, "fill");
    used = samples_pool_used();
    CHECK(size - used >= 490000u && size - used < 600000u, "free %u: one bank buffer fits, two don't", size - used);
    for (int i = 0; i < 20; i++) {
        preset.ch[0].nwave_files = (uint8_t)(1 + i % 8);
        preset.ch[0].wave_files[0] = (uint16_t)(i + 1);
        wavelist_poll();
        wavelist_poll();
    }
    CHECK(samples_pool_used() == used, "preset switches under a nearly full pool: used %u -> %u", used, samples_pool_used());
}

static void test_missing(void)
{
    int a, b, c;

    samples_reset("x", 0);
    a = samples_add("Saw.wav", 1000);
    CHECK(a >= 0 && samples_ref("Saw.wav") == a, "existing file");
    b = samples_ref_missing("Saw.wav");
    CHECK(b >= 0 && b != a && samples[b].state == SMP_MISSING && !strcmp(samples[b].name, "Saw.wav"), "placeholder is a separate MISSING entry");
    CHECK(samples_find("Saw.wav") == a, "lookups still find the file");
    c = samples_ref_missing("Gone.wav");
    CHECK(c >= 0 && samples[c].state == SMP_MISSING && samples_ref("Gone.wav") == c, "a name with no file is the ordinary MISSING entry");
}

/* A wave machine in a later zone, behind a sample zone, gets the channel's list; the first wave zone sets its format. */
static void test_zone(void)
{
    const struct wave_set *ws = 0;

    wavelist_pool_reset();
    preset.ch[1].s.zone[0].smp = 1;
    preset.ch[1].s.zone[1].machine = 6;
    preset.ch[1].s.zone[2].machine = 5;
    for (int i = 0; i < 10000 && !ws; i++) {
        wavelist_poll();
        ws = wavelist_busy() ? 0 : wavelist_set(1);
    }
    CHECK(ws && ws->kind == WS_WAVE, "zone 2's wave machine has its waves, in its own format");
    memset(&preset.ch[1], 0, sizeof(preset.ch[1]));
    wavelist_poll();
    wavelist_pool_reset();
    ws = 0;
    preset.ch[2].mode = MODE_STEREO;
    preset.ch[2].s.zone[0].machine = 6;
    for (int i = 0; i < 10000 && !ws; i++) {
        wavelist_poll();
        ws = wavelist_busy() ? 0 : wavelist_set(1);
    }
    CHECK(ws && ws->kind == WS_WAVE && !wavelist_set(2), "a Stereo/Right channel's own wave zone plays its master's list");
    memset(&preset.ch[2], 0, sizeof(preset.ch[2]));
    wavelist_poll();
    wavelist_pool_reset();
}

static int add_file(const char *name, int state, uint32_t frames, uint32_t clm)
{
    int i = samples_add(name, 100);

    samples[i].state = (uint8_t)state;
    samples[i].frames = frames;
    samples[i].frame_points = clm;
    return i;
}

static void entry_is(int k, int st, int first, int waves, const char *what)
{
    int f, w, s = wavelist_entry(0, k, &f, &w);

    CHECK(s == st && f == first && w == waves, "%s: entry %d is state %d first %d waves %d, want %d %d %d", what, k, s, f, w, st, first, waves);
}

static void test_entries(void)
{
    int one, miss, bad, multi, lng;
    uint16_t *l = preset.ch[0].wave_files;

    samples_reset("x", 0);
    wavelist_pool_reset();
    preset.ch[0].s.zone[0].machine = 5;
    one = add_file("One.wav", SMP_HEADER, 2048, 0);
    multi = add_file("Multi.wav", SMP_HEADER, 6144, 2048);
    bad = add_file("Bad.wav", SMP_BAD, 0, 0);
    lng = add_file("Long.wav", SMP_HEADER, 2000000, 0);
    miss = samples_ref_missing("Gone.wav");
    CHECK(wavelist_slots(0) == 64, "bank slots");
    l[0] = (uint16_t)(one + 1);
    l[1] = (uint16_t)(miss + 1);
    l[2] = (uint16_t)(bad + 1);
    l[3] = (uint16_t)(multi + 1);
    l[4] = (uint16_t)(lng + 1);
    l[5] = (uint16_t)(one + 1);
    preset.ch[0].nwave_files = 6;
    entry_is(0, WL_OK, 0, 1, "ok");
    entry_is(1, WL_MISSING, 1, 1, "missing");
    entry_is(2, WL_BAD, 2, 1, "bad");
    entry_is(3, WL_OK, 3, 3, "three frames");
    entry_is(4, WL_LONG, 6, 1, "too long");
    entry_is(5, WL_OK, 7, 1, "after");
    for (int k = 0; k < 21; k++) {
        l[k] = (uint16_t)(multi + 1);
    }
    l[21] = l[22] = l[23] = (uint16_t)(multi + 1);
    preset.ch[0].nwave_files = 24;
    entry_is(20, WL_OK, 60, 3, "last whole file");
    entry_is(21, WL_OK, 63, 1, "cut to the room left");
    entry_is(22, WL_NOSLOT, -1, 0, "no slot");
    entry_is(23, WL_NOSLOT, -1, 0, "no slot again");
    CHECK(wavelist_waves(6144, 2048, 2) == 2 && wavelist_waves(2000000, 0, 64) == 1 && wavelist_waves(1, 0, 64) == 0,
          "wavelist_waves: cut to room, too long is one, nothing to cut is zero");
}

static void test_entry_matches_conversion(void)
{
    int miss, bad, lng, n = 40;
    uint16_t *l = preset.ch[0].wave_files;

    samples_reset("x", 0);
    wavelist_pool_reset();
    preset.ch[0].s.zone[0].machine = 6;
    bad = add_file("Bad.wav", SMP_BAD, 0, 0);
    lng = add_file("Long.wav", SMP_HEADER, 2000000, 0);
    miss = samples_ref_missing("Gone.wav");
    CHECK(wavelist_slots(0) == 32, "wave slots");
    for (int k = 0; k < n; k++) {
        l[k] = (uint16_t)((k % 3 == 0 ? miss : k % 3 == 1 ? bad : lng) + 1);
    }
    preset.ch[0].nwave_files = (uint8_t)n;
    for (int i = 0; i < 1000 && (i == 0 || wavelist_busy()); i++) {
        wavelist_poll();
    }
    CHECK(!wavelist_busy(), "conversion finished");
    for (int k = 0; k < n; k++) {
        int f, w, ws, s = wavelist_entry(0, k, &f, &w), ss = wavelist_status(0, k, &ws);

        CHECK(s == ss && w == ws, "entry %d: page says %d x%d, conversion made %d x%d", k, s, w, ss, ws);
        CHECK((k < 32) == (s != WL_NOSLOT), "entry %d: NO SLOT starts after slot 32 (state %d)", k, s);
    }
    preset.ch[0].nwave_files = 0;
    memset(l, 0, sizeof(preset.ch[0].wave_files));
}

static int fake_wav(const char *name, unsigned points, unsigned cycles)
{
    uint32_t size = 44 + points * 2;
    uint8_t *d = calloc(1, size);
    int i = fake_n++;

    memcpy(d, "RIFF", 4);
    *(uint32_t *)(d + 4) = size - 8;
    memcpy(d + 8, "WAVEfmt ", 8);
    *(uint32_t *)(d + 16) = 16;
    *(uint16_t *)(d + 20) = 1;
    *(uint16_t *)(d + 22) = 1;
    *(uint32_t *)(d + 24) = 48000;
    *(uint32_t *)(d + 28) = 96000;
    *(uint16_t *)(d + 32) = 2;
    *(uint16_t *)(d + 34) = 16;
    memcpy(d + 36, "data", 4);
    *(uint32_t *)(d + 40) = points * 2;
    for (unsigned k = 0; k < points; k++) {
        double ph = 6.283185307179586 * cycles * k / points;

        ((int16_t *)(d + 44))[k] = (int16_t)(12000 * (sin(ph) + 0.3 * sin(3 * ph) * (cycles & 1) + 0.2 * (double)(k % 7 == 0) * cycles / 8));
    }
    fake[i].name = name;
    fake[i].data = d;
    fake[i].size = size;
    return samples_add(name, size);
}

static void pump(void)
{
    for (int i = 0; i < 200000; i++) {
        wavelist_poll();
        if (i > 4 && !wavelist_busy()) {
            wavelist_poll();
            wavelist_poll();
            if (!wavelist_busy()) {
                return;
            }
        }
    }
    CHECK(0, "wavelist never settled");
}

static unsigned reads_of(int i)
{
    return fake[i].reads;
}

static void list_is(const int *f, int n)
{
    for (int k = 0; k < n; k++) {
        preset.ch[0].wave_files[k] = (uint16_t)(f[k] + 1);
    }
    preset.ch[0].nwave_files = (uint8_t)n;
}

static const int16_t *slot(const struct wave_set *ws, int k)
{
    return ws->wave + k * WAVE_POINTS;
}

static int silent_slot(const struct wave_set *ws, int k)
{
    for (int i = 0; i < WAVE_POINTS; i++) {
        if (slot(ws, k)[i]) {
            return 0;
        }
    }
    return 1;
}

/* An edit converts only the new files, a failure keeps the old set, the card's return retries. */
static void test_incremental(void)
{
    int f[6], list[8], key[8][WAVE_POINTS];
    const struct wave_set *a, *b;
    uint32_t gen;
    unsigned r0[6];

    samples_reset("x", 0);
    wavelist_pool_reset();
    memset(&preset.ch[0], 0, sizeof(preset.ch[0]));
    preset.ch[0].s.zone[0].machine = 6;
    card_up = 1;
    f[0] = fake_wav("A.wav", 1024, 1);
    f[1] = fake_wav("B.wav", 1024, 2);
    f[2] = fake_wav("C.wav", 1024, 3);
    f[3] = fake_wav("D.wav", 1024, 4);
    f[4] = fake_wav("E.wav", 1024, 5);
    f[5] = fake_wav("F.wav", 6144, 6);
    for (int k = 0; k < 4; k++) {
        list[k] = f[k];
    }
    list[4] = f[4];
    list_is(list, 5);
    pump();
    a = wavelist_set(0);
    CHECK(a && a->count == 5 && wavelist_status(0, 0, 0) == WL_OK, "first build: %d waves", a ? a->count : -1);
    for (int k = 0; k < 5; k++) {
        for (int i = 0; i < WAVE_POINTS; i++) {
            key[k][i] = slot(a, k)[i];
        }
        CHECK(!silent_slot(a, k), "slot %d has a wave", k);
    }
    for (int k = 0; k < 6; k++) {
        r0[k] = reads_of(f[k]);
    }

    card_up = 0;
    gen = wavelist_gen(0);
    list[0] = f[0]; list[1] = f[1]; list[2] = f[3]; list[3] = f[4];
    list_is(list, 4);
    pump();
    b = wavelist_set(0);
    CHECK(b && b != a && b->count == 4 && wavelist_gen(0) != gen, "remove with the card out: rebuilt from the old waves (%d)", b ? b->count : -1);
    CHECK(!wavelist_failed(0), "remove with the card out is not a failure");
    for (int k = 0; k < 4; k++) {
        int src = k < 2 ? k : k + 1, same = 1;

        for (int i = 0; i < WAVE_POINTS; i++) {
            same &= slot(b, k)[i] == key[src][i];
        }
        CHECK(same, "slot %d holds the old slot %d's wave", k, src);
        CHECK(wavelist_status(0, k, 0) == WL_OK, "row %d ok", k);
    }
    for (int k = 0; k < 6; k++) {
        CHECK(reads_of(f[k]) == r0[k], "file %d was not opened again (%u -> %u)", k, r0[k], reads_of(f[k]));
    }

    gen = wavelist_gen(0);
    list[4] = f[5];
    list_is(list, 5);
    pump();
    CHECK(wavelist_set(0) == b && wavelist_gen(0) == gen, "adding a file with the card out keeps the playing set");
    CHECK(wavelist_failed(0) && wavelist_waiting(), "the failure is recorded and the channel waits for the card");
    {
        int fi, w;

        CHECK(wavelist_entry(0, 4, &fi, &w) == WL_NOCARD, "the new row says NO CARD");
        CHECK(wavelist_entry(0, 0, &fi, &w) == WL_OK, "the others say OK");
    }

    card_up = 1;
    wavelist_card_back();
    pump();
    a = wavelist_set(0);
    CHECK(a && a->count == 7 && !wavelist_failed(0) && !wavelist_waiting(), "the card's return rebuilds: %d waves", a ? a->count : -1);
    CHECK(a && !silent_slot(a, 4) && wavelist_status(0, 4, 0) == WL_OK, "the new file has its wave");
    CHECK(reads_of(f[0]) == r0[0] && reads_of(f[1]) == r0[1], "unchanged files still not read");

    for (int k = 0; k < 5; k++) {
        r0[k] = reads_of(list[k]);
    }
    gen = wavelist_gen(0);
    b = a;
    wavelist_reload(0);
    pump();
    a = wavelist_set(0);
    CHECK(a && a != b && wavelist_gen(0) != gen && a->count == 7, "reload republishes");
    for (int k = 0; k < 5; k++) {
        CHECK(reads_of(list[k]) > r0[k], "reload read file %d again", k);
    }
    for (int k = 0; k < 4; k++) {
        int same = 1;

        for (int i = 0; i < WAVE_POINTS; i++) {
            same &= slot(a, k)[i] == slot(b, k)[i];
        }
        CHECK(same, "reload gives the same wave in slot %d", k);
    }

    b = a;
    gen = wavelist_gen(0);
    wavelist_reload(0);
    reads_left = 3;
    pump();
    reads_left = -1;
    CHECK(wavelist_set(0) == b && wavelist_gen(0) == gen && wavelist_failed(0), "a read fault during reload keeps the old waves");
    CHECK(wavelist_entry(0, 0, &(int){ 0 }, &(int){ 0 }) == WL_NOCARD || wavelist_entry(0, 1, &(int){ 0 }, &(int){ 0 }) == WL_NOCARD ||
          wavelist_entry(0, 2, &(int){ 0 }, &(int){ 0 }) == WL_NOCARD, "a row says NO CARD");
    wavelist_card_back();
    pump();
    CHECK(wavelist_set(0) && !wavelist_failed(0) && wavelist_set(0)->count == 7, "and rebuilds when the card is back");

    /* A file of several frames is copied whole when its slot shifts. */
    b = wavelist_set(0);
    {
        int multi[7], n = wavelist_set(0)->count, same = 1;

        card_up = 0;
        for (int k = 0; k < 4; k++) {
            multi[k] = list[k + 1];
        }
        list_is(multi, 4);
        pump();
        a = wavelist_set(0);
        CHECK(a && a != b && a->count == n - 1 && !wavelist_failed(0), "removing the first of five files with the card out: %d waves", a ? a->count : -1);
        for (int k = 0; a && k < 3; k++) {
            for (int i = 0; i < WAVE_POINTS; i++) {
                same &= slot(a, 3 + k)[i] == slot(b, 4 + k)[i];
            }
        }
        CHECK(same, "the three frames of F.wav moved up a slot intact");
        card_up = 1;
    }

    /* A first build with the card out: published (so never undefined), rows say why, retried. */
    wavelist_pool_reset();
    samples_reset("x", 0);
    for (int k = 0; k < 6; k++) {
        f[k] = samples_add(fake[k].name, fake[k].size);
    }
    list_is(f, 3);
    card_up = 0;
    pump();
    a = wavelist_set(0);
    CHECK(a && wavelist_failed(0) && wavelist_waiting(), "first build, no card: published and waiting");
    CHECK(a && silent_slot(a, 0), "its slots are silent");
    CHECK(wavelist_status(0, 0, 0) == WL_NOCARD, "status NO CARD");
    card_up = 1;
    wavelist_card_back();
    pump();
    a = wavelist_set(0);
    CHECK(a && !wavelist_failed(0) && !silent_slot(a, 0) && !silent_slot(a, 2) && wavelist_status(0, 2, 0) == WL_OK, "card back: built");

    memset(&preset.ch[0], 0, sizeof(preset.ch[0]));
    wavelist_poll();
    wavelist_pool_reset();
}

static void test_natural(void)
{
    CHECK(samples_name_natural("OSC-2.wav", "OSC-10.wav") < 0, "OSC-2 before OSC-10");
    CHECK(samples_name_natural("osc-9.wav", "OSC-10.wav") < 0, "case-insensitive");
    CHECK(samples_name_natural("OSC-1.wav", "OSC-1.wav") == 0, "equal");
    CHECK(samples_name_natural("a02.wav", "a1.wav") > 0 && samples_name_natural("a1.wav", "a1b.wav") < 0, "numbers by value");
    CHECK(samples_name_natural("OSC-1.wav", "OSC-1x.wav") < 0, "a prefix sorts first");
}

int main(void)
{
    samples_reset("x", 0);
    test_release();
    test_zone();
    test_natural();
    test_entries();
    test_entry_matches_conversion();
    test_incremental();
    samples_reset("x", 0);
    test_switch();
    test_missing();
    printf("%s\n", fails ? "FAILED" : "PASS");
    return fails != 0;
}
