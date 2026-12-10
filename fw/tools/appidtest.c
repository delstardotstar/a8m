/* Host test of appid.c: A8M images (trailer format, 2026.4.0's), stock builds, junk.
 * usage: appidtest [FILE EXPECTED_NAME_OR_REJECT]...  (real images, checked as given) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "appid.h"

static int fails;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static struct appid ident(const uint8_t *f, uint32_t len, uint32_t chunk)
{
    struct appid a;

    appid_begin(&a, len);
    for (uint32_t o = 0; o < len; o += chunk) {
        appid_feed(&a, f + o, len - o < chunk ? len - o : chunk);
    }
    appid_end(&a);
    return a;
}

/* An image as mkapp.py makes it; legacy = 2026.4.0's check block (no trailer). */
static uint8_t *image(uint32_t payload, const char *version, int legacy, uint32_t *len)
{
    uint8_t *f = calloc(payload + 8, 1);
    uint8_t *p = f + 8;
    uint32_t body = payload - (legacy ? IMAGE_TAIL_BYTES : IMAGE_TAIL_BYTES + 4 * ((payload - 16908 + 511) / 512));
    uint32_t sectors = (body + 511) / 512;

    for (uint32_t i = 0; i < payload; i++) {
        p[i] = (uint8_t)(i * 2654435761u >> 13);
    }
    memset(p + 0x40, 0, 32);
    memcpy(p + 0x40, version, strlen(version));
    put32(f, payload);
    put32(f + 4, 0x80000000u);
    put32(p + payload - IMAGE_TAIL_BYTES, 0x4b434d41u);
    if (!legacy) {
        put32(p + payload - 16, IMAGE_TRAILER_MAGIC);
        put32(p + payload - 12, sectors);
        put32(p + payload - 8, 4 * sectors + IMAGE_TAIL_BYTES);
    }
    put32(p + payload - 4, appid_crc32(0, p, payload - 4));
    *len = payload + 8;
    return f;
}

static void file_case(const char *path, const char *want)
{
    FILE *fp = fopen(path, "rb");
    uint8_t *f;
    long n;
    struct appid a;

    if (!fp) {
        printf("FAIL %s: not found\n", path);
        fails++;
        return;
    }
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    rewind(fp);
    f = malloc((size_t)n);
    if (fread(f, 1, (size_t)n, fp) != (size_t)n) {
        printf("FAIL %s: read\n", path);
        fails++;
    }
    fclose(fp);
    a = ident(f, (uint32_t)n, 32768);
    printf("%s: %s%s%s\n", path, a.name, a.reject ? " / " : "", a.reject ? a.reject : "");
    CHECK(!strcmp(a.reject ? a.reject : a.name, want));
    free(f);
}

int main(int argc, char **argv)
{
    uint32_t len;
    uint8_t *f;
    struct appid a;
    static const uint32_t chunks[] = { 1, 7, 4096, 32768, 1u << 24 };

    for (unsigned c = 0; c < sizeof(chunks) / sizeof(chunks[0]); c++) {
        f = image(60000, "A8M 2026.4.2-dev+8799c16", 0, &len);
        a = ident(f, len, chunks[c]);
        CHECK(a.kind == APP_OURS && !a.reject && !strcmp(a.name, "A8M 2026.4.2-dev+8799c16"));
        f[len / 2] ^= 1;
        a = ident(f, len, chunks[c]);
        CHECK(a.kind == APP_OURS && a.reject && !strcmp(a.reject, "DAMAGED A8M APP"));
        free(f);

        f = image(60000, "A8M 2026.4.0", 1, &len);
        a = ident(f, len, chunks[c]);
        CHECK(a.kind == APP_OURS && !a.reject && !strcmp(a.name, "A8M 2026.4.0"));
        f[len / 2] ^= 1;
        a = ident(f, len, chunks[c]);
        CHECK(a.reject && !strcmp(a.reject, "DAMAGED A8M APP"));
        free(f);
    }

    /* An old-format image of another version is not recognised. */
    f = image(60000, "A8M 2026.4.1-dev", 1, &len);
    a = ident(f, len, 4096);
    CHECK(a.kind == APP_UNKNOWN && !a.reject && !strcmp(a.name, "UNKNOWN APP"));
    free(f);

    /* Stock builds go by length and whole-file CRC-32; the table's own entry is the
     * fingerprint of the reference app-v304 (file_case checks the real file). */
    f = image(60000, "x", 0, &len);
    a = ident(f, len, 4096);
    CHECK(a.kind == APP_OURS && !strcmp(a.name, "A8M (OLDER BUILD)"));
    free(f);

    /* Junk. */
    f = calloc(5000, 1);
    for (int i = 0; i < 5000; i++) {
        f[i] = (uint8_t)(i * 31 + 7);
    }
    a = ident(f, 5000, 4096);
    CHECK(a.kind == APP_UNKNOWN && !strcmp(a.name, "UNKNOWN APP") && a.reject && !strcmp(a.reject, "BAD HEADER"));
    put32(f, 5000);
    put32(f + 4, 0x80000000u);
    a = ident(f, 5000, 4096);
    CHECK(a.kind == APP_UNKNOWN && !strcmp(a.name, "UNKNOWN APP") && !a.reject);
    put32(f, 4992);
    a = ident(f, 5000, 33);
    CHECK(a.kind == APP_UNKNOWN && !a.reject);
    put32(f, 4991);
    a = ident(f, 5000, 33);
    CHECK(a.reject && !strcmp(a.reject, "BAD HEADER"));
    free(f);
    a = ident((const uint8_t *)"abc", 3, 3);
    CHECK(a.kind == APP_UNKNOWN && a.reject && !strcmp(a.reject, "APP TOO SHORT"));

    for (int i = 1; i + 1 < argc; i += 2) {
        file_case(argv[i], argv[i + 1]);
    }
    printf(fails ? "appidtest: %d FAILED\n" : "appidtest: ok\n", fails);
    return fails != 0;
}
