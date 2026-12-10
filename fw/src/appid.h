#ifndef APPID_H_INCLUDED
#define APPID_H_INCLUDED

#include <stdint.h>

/*
 * What an app image is, from one pass over its bytes: A8M images by the
 * check block that ends them, 2026.4.0 (which predates the trailer) by its
 * version text and total CRC, stock builds by length and CRC-32 of the whole
 * file. Feed the file's bytes in order, then call appid_end.
 */
enum { APP_OURS, APP_STOCK, APP_UNKNOWN };

/* The check block ends every image with this trailer (link.ld); the block
 * before it is block_bytes long. Readers find it from the end of the file. */
#define IMAGE_TRAILER_MAGIC 0x31544d41u     /* "AMT1" */
#define IMAGE_TRAILER_BYTES 16u
/* After the CRC table: "AMCK", zeros, sector 0, trailer. 2026.4.0's Load
 * Software identifies an image by this magic at length - IMAGE_TAIL_BYTES. */
#define IMAGE_TAIL_BYTES    16908u
#define APP_LOAD_ADDRESS    0x80000000u
#define APP_VERSION_AT      (8u + 0x40u)    /* fw_version (main.c, link.ld) */
#define APP_LEGACY_MAGIC    0x4b434d41u     /* "AMCK", 2026.4.0's check block */
#define APP_LEGACY_VERSION  "A8M 2026.4.0"

struct appid {
    uint32_t len, done, crc_all, crc_body;
    uint8_t hdr[8], version[32], trailer[16], legacy[4];
    int kind;
    char name[32];          /* "A8M <version>", "STOCK 3.04", "UNKNOWN APP" */
    const char *reject;     /* why MLO or the boot check would refuse it, or 0 */
};

uint32_t appid_crc32(uint32_t crc, const uint8_t *p, uint32_t n);
void appid_begin(struct appid *a, uint32_t len);
void appid_feed(struct appid *a, const uint8_t *p, uint32_t n);
void appid_end(struct appid *a);

#endif
