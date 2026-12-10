#include "appid.h"

#include <string.h>

/* Stock builds by length and CRC-32 of the whole file. */
static const struct { uint32_t len, crc; const char *name; } stock_builds[] = {
    { 637648u, 0x1f76d6bdu, "STOCK 3.04" },
    { 637520u, 0xc2be1e3cu, "STOCK 3.02" },
    { 637296u, 0xc0422d65u, "STOCK 3.00" },
};

static uint32_t crc_table[256];

uint32_t appid_crc32(uint32_t c, const uint8_t *p, uint32_t n)
{
    if (!crc_table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) {
                v = (v >> 1) ^ (0xedb88320u & -(v & 1u));
            }
            crc_table[i] = v;
        }
    }
    c = ~c;
    while (n--) {
        c = crc_table[(c ^ *p++) & 0xff] ^ (c >> 8);
    }
    return ~c;
}

void appid_begin(struct appid *a, uint32_t len)
{
    memset(a, 0, sizeof(*a));
    a->len = len;
}

/* The bytes of [at, at + n) that lie in the chunk read at offset off. */
static void capture(void *dst, uint32_t at, uint32_t n, uint32_t off, const uint8_t *p, uint32_t got)
{
    for (uint32_t i = 0; i < n; i++) {
        if (at + i >= off && at + i < off + got) {
            ((uint8_t *)dst)[i] = p[at + i - off];
        }
    }
}

void appid_feed(struct appid *a, const uint8_t *p, uint32_t n)
{
    uint32_t off = a->done, len = a->len;

    a->crc_all = appid_crc32(a->crc_all, p, n);
    {
        uint32_t lo = off < 8 ? 8 : off, hi = off + n < len - 4 ? off + n : len - 4;
        if (len > 12 && hi > lo) {
            a->crc_body = appid_crc32(a->crc_body, p + (lo - off), hi - lo);
        }
    }
    capture(a->hdr, 0, 8, off, p, n);
    capture(a->version, APP_VERSION_AT, sizeof(a->version), off, p, n);
    if (len >= IMAGE_TAIL_BYTES) {
        capture(a->legacy, len - IMAGE_TAIL_BYTES, 4, off, p, n);
    }
    if (len >= IMAGE_TRAILER_BYTES) {
        capture(a->trailer, len - IMAGE_TRAILER_BYTES, IMAGE_TRAILER_BYTES, off, p, n);
    }
    a->done += n;
}

static uint32_t word(const uint8_t *p, int i)
{
    return (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 |
           (uint32_t)p[4 * i + 3] << 24;
}

static void set_name(struct appid *a, const char *s)
{
    size_t n = strlen(s);

    memcpy(a->name, s, n + 1);
}

static void name_version(struct appid *a)
{
    char v[sizeof(a->version) + 1];
    int i;

    memcpy(v, a->version, sizeof(a->version));
    v[sizeof(a->version)] = 0;
    if (memcmp(v, "A8M ", 4) || !v[4]) {
        set_name(a, "A8M (OLDER BUILD)");
        return;
    }
    for (i = 0; v[i]; i++) {
        if (v[i] < ' ' || v[i] > '~') {
            v[i] = 0;
            break;
        }
    }
    memcpy(a->name, v, sizeof(a->name) - 1);
    a->name[sizeof(a->name) - 1] = 0;
}

void appid_end(struct appid *a)
{
    uint32_t len = a->len, payload = len - 8;
    uint32_t t[4];

    a->kind = APP_UNKNOWN;
    a->reject = 0;
    set_name(a, "UNKNOWN APP");
    if (len < 0x100u) {
        a->reject = "APP TOO SHORT";
        return;
    }
    for (int i = 0; i < 4; i++) {
        t[i] = word(a->trailer, i);
    }
    if (word(a->hdr, 1) != APP_LOAD_ADDRESS || (word(a->hdr, 0) != len && word(a->hdr, 0) != payload)) {
        a->reject = "BAD HEADER";
        return;
    }
    if (payload >= IMAGE_TAIL_BYTES && t[0] == IMAGE_TRAILER_MAGIC &&
        t[2] == 4 * t[1] + IMAGE_TAIL_BYTES && t[2] <= payload && t[1] == (payload - t[2] + 511) / 512) {
        a->kind = APP_OURS;
        name_version(a);
        if (a->crc_body != t[3]) {
            a->reject = "DAMAGED A8M APP";
        }
        return;
    }
    if (payload >= IMAGE_TAIL_BYTES && word(a->legacy, 0) == APP_LEGACY_MAGIC &&
        !memcmp(a->version, APP_LEGACY_VERSION, sizeof(APP_LEGACY_VERSION))) {
        a->kind = APP_OURS;
        name_version(a);
        if (a->crc_body != t[3]) {
            a->reject = "DAMAGED A8M APP";
        }
        return;
    }
    for (unsigned i = 0; i < sizeof(stock_builds) / sizeof(stock_builds[0]); i++) {
        if (stock_builds[i].len == len && stock_builds[i].crc == a->crc_all) {
            a->kind = APP_STOCK;
            set_name(a, stock_builds[i].name);
        }
    }
}
