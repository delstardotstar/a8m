#include "update.h"

#include <string.h>
#include "ff.h"
#include "hw.h"
#include "mmc.h"
#include "diag.h"
#include "appid.h"
#include "audio.h"
#include "storage.h"
#include "samples.h"
#include "rec.h"
#include "systime.h"
#include "gfx.h"
#include "oled.h"

#define DST_NEW     "0:app.new"
#define DST         "0:app"
#define DST_BAK     "0:app.bak"

#define MIN_BYTES       0x100u
#define MAX_BYTES       (16u << 20)
#define CHUNK           32768u
#define BUDGET_US       20000u
#define RESET_WAIT_US   1000000u
#define PRM_RSTCTRL     0x44e00f00u
#define RST_GLOBAL_COLD_SW 2u     /* what stock uses for its reboot (seen in the emulator) */
#define MAX_FILES       32
#define NAME_LEN        48

const char *update_error;
static int state = UPD_IDLE, nfiles, sel;
static uint32_t len, done, want_crc, copy_crc;
static char names[MAX_FILES][NAME_LEN], cur[NAME_LEN], src[3 + NAME_LEN];
static uint32_t sizes[MAX_FILES], stamps[MAX_FILES];

/* Each file's fingerprint, read once per page visit and kept by name, size
 * and date/time. */
static struct {
    char name[NAME_LEN];
    uint32_t size, stamp;
    int used;
    struct appid id;
} seen[MAX_FILES];
static int seen_next;
static FIL fi, fo;
static int fi_open, fo_open;
static FATFS som;
static uint8_t buf[CHUNK] __attribute__((aligned(64)));
static struct appid id;

/* Load Software's boot card writes, only for the three names above
 * (cal.c has the other ones). */
static void som_writes(int on)
{
    mmc_som_writable = on;
}

static int som_mount(void)
{
    f_mount(0, "0:", 0);
    return f_mount(&som, "0:", 1) == FR_OK;
}

static void close_files(void)
{
    if (fi_open) {
        f_close(&fi);
        fi_open = 0;
    }
    if (fo_open) {
        som_writes(1);
        f_close(&fo);
        som_writes(0);
        fo_open = 0;
    }
}

static void fail(const char *why)
{
    close_files();
    if (state == UPD_COPYING || state == UPD_VERIFYING) {
        som_writes(1);
        f_unlink(DST_NEW);
        som_writes(0);
    }
    update_error = why;
    state = state == UPD_SCANNING ? UPD_BAD : UPD_FAILED;
}

static const char *ferr(FRESULT r, const char *fallback)
{
    switch (r) {
    case FR_WRITE_PROTECTED: return "BOOT CARD LOCKED";
    case FR_NOT_READY: case FR_DISK_ERR: return "CARD ERROR";
    case FR_DENIED: return "BOOT CARD FULL";
    default: return fallback;
    }
}

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int is_app(const char *n)
{
    return lower(n[0]) == 'a' && lower(n[1]) == 'p' && lower(n[2]) == 'p' && (!n[3] || n[3] == '.');
}

static void list_files(void)
{
    DIR d;
    FILINFO fno;

    nfiles = 0;
    if (!storage_card() || f_opendir(&d, "1:") != FR_OK) {
        return;
    }
    while (nfiles < MAX_FILES && f_readdir(&d, &fno) == FR_OK && fno.fname[0]) {
        int i;

        if ((fno.fattrib & AM_DIR) || !is_app(fno.fname) || strlen(fno.fname) >= NAME_LEN) {
            continue;
        }
        for (i = nfiles; i > 0 && samples_name_natural(names[i - 1], fno.fname) > 0; i--) {
            memcpy(names[i], names[i - 1], NAME_LEN);
            sizes[i] = sizes[i - 1];
            stamps[i] = stamps[i - 1];
        }
        memcpy(names[i], fno.fname, strlen(fno.fname) + 1);
        sizes[i] = (uint32_t)fno.fsize;
        stamps[i] = (uint32_t)fno.fdate << 16 | fno.ftime;
        nfiles++;
    }
    f_closedir(&d);
}

static int seen_find(void)
{
    for (int i = 0; i < MAX_FILES; i++) {
        if (seen[i].used && seen[i].size == sizes[sel] && seen[i].stamp == stamps[sel] &&
            !samples_name_natural(seen[i].name, names[sel])) {
            return i;
        }
    }
    return -1;
}

static void seen_add(void)
{
    int i = 0;

    while (i < MAX_FILES && !(seen[i].used && !samples_name_natural(seen[i].name, names[sel]))) {
        i++;
    }
    if (i == MAX_FILES) {
        i = seen_next++ % MAX_FILES;
    }
    seen[i].used = 1;
    memcpy(seen[i].name, names[sel], NAME_LEN);
    seen[i].size = sizes[sel];
    seen[i].stamp = stamps[sel];
    seen[i].id = id;
}

static void find(void)
{
    FRESULT r;
    int hit;

    close_files();
    update_error = 0;
    appid_begin(&id, 0);
    len = done = 0;
    if (!nfiles) {
        update_error = storage_card() ? "NO APP ON CARD" : "NO CARD";
        state = UPD_NONE;
        return;
    }
    memcpy(cur, names[sel], NAME_LEN);
    memcpy(src, "1:/", 3);
    memcpy(src + 3, cur, NAME_LEN);
    hit = seen_find();
    if (hit >= 0) {
        id = seen[hit].id;
        len = id.len;
        want_crc = id.crc_all;
        if (id.reject) {
            update_error = id.reject;
            state = UPD_BAD;
        } else {
            state = UPD_FOUND;
        }
        return;
    }
    state = UPD_SCANNING;
    r = f_open(&fi, src, FA_READ);
    if (r != FR_OK) {
        fail(ferr(r, "CAN'T READ APP"));
        return;
    }
    fi_open = 1;
    len = (uint32_t)f_size(&fi);
    if (len < MIN_BYTES || len > MAX_BYTES) {
        appid_begin(&id, len);
        memcpy(id.name, "UNKNOWN APP", 12);
        id.kind = APP_UNKNOWN;
        fail(len < MIN_BYTES ? "APP TOO SHORT" : "APP TOO BIG");
        return;
    }
    appid_begin(&id, len);
}

static void refresh(void)
{
    list_files();
    sel = 0;
    for (int i = 0; i < nfiles; i++) {
        if (!samples_name_natural(names[i], cur)) {
            sel = i;
        }
    }
    find();
}

void update_clear(void)
{
    if (!update_busy() && state != UPD_DONE) {
        close_files();
        state = UPD_IDLE;
        update_error = 0;
    }
}

void update_open(void)
{
    update_clear();
    if (state == UPD_IDLE) {
        memset(seen, 0, sizeof(seen));
        cur[0] = 0;
        refresh();
    }
}

void update_refresh(void)
{
    if (!update_busy() && state != UPD_DONE) {
        refresh();
    }
}

void update_select(int i)
{
    if (nfiles && state != UPD_COPYING && state != UPD_VERIFYING && state != UPD_DONE) {
        i = i < 0 ? 0 : i >= nfiles ? nfiles - 1 : i;
        if (i != sel || state == UPD_FAILED) {
            sel = i;
            find();
        }
    }
}

int update_files(void) { return nfiles; }
int update_selected(void) { return sel; }
const char *update_file(int i) { return names[i]; }

static void identify(void)
{
    appid_end(&id);
    want_crc = id.crc_all;
    seen_add();
    if (id.reject) {
        fail(id.reject);
        return;
    }
    close_files();
    state = UPD_FOUND;
}

static void scan_step(void)
{
    UINT got = 0;
    FRESULT r = f_read(&fi, buf, CHUNK, &got);

    if (r != FR_OK || (got < CHUNK && done + got != len)) {
        fail(ferr(r, "CAN'T READ APP"));
        return;
    }
    appid_feed(&id, buf, got);
    done += got;
    if (done >= len) {
        identify();
    }
}

int update_install(void)
{
    FRESULT r;

    update_error = 0;
    if (state != UPD_FOUND) {
        return 0;
    }
    if (storage_job_active() || samples_take_open() || rec_state() >= REC_RECORDING) {
        update_error = "BUSY";
        return 0;
    }
    if (!som_mount()) {
        update_error = "NO BOOT CARD";
        return 0;
    }
    if ((r = f_open(&fi, src, FA_READ)) != FR_OK) {
        update_error = ferr(r, "CAN'T READ APP");
        return 0;
    }
    fi_open = 1;
    som_writes(1);
    r = f_open(&fo, DST_NEW, FA_WRITE | FA_CREATE_ALWAYS);
    som_writes(0);
    state = UPD_COPYING;
    if (r != FR_OK) {
        fail(ferr(r, "CAN'T WRITE BOOT CARD"));
        return 0;
    }
    fo_open = 1;
    done = 0;
    copy_crc = 0;
    return 1;
}

static void verify_begin(void)
{
    FRESULT r;

    som_writes(1);
    r = f_close(&fo);
    som_writes(0);
    fo_open = 0;
    f_close(&fi);
    fi_open = 0;
    if (r != FR_OK) {
        fail(ferr(r, "WRITE FAILED"));
        return;
    }
    state = UPD_VERIFYING;
    /* The boot card is remounted so the read-back comes from the card, not
     * FatFs's buffers. */
    if (!som_mount() || (r = f_open(&fi, DST_NEW, FA_READ)) != FR_OK) {
        fail("VERIFY FAILED");
        return;
    }
    fi_open = 1;
    if ((uint32_t)f_size(&fi) != len) {
        fail("VERIFY FAILED");
        return;
    }
    done = 0;
    copy_crc = 0;
}

static void copy_step(void)
{
    UINT got = 0, put = 0;
    FRESULT r = f_read(&fi, buf, CHUNK, &got);

    if (r != FR_OK || (got < CHUNK && done + got != len)) {
        fail(ferr(r, "CAN'T READ APP"));
        return;
    }
    copy_crc = appid_crc32(copy_crc, buf, got);
    som_writes(1);
    r = f_write(&fo, buf, got, &put);
    som_writes(0);
    if (r != FR_OK || put != got) {
        fail(r == FR_OK ? ("BOOT CARD FULL") : ferr(r, "WRITE FAILED"));
        return;
    }
    done += got;
    if (done >= len) {
        if (copy_crc != want_crc) {
            fail("APP CHANGED ON CARD");
            return;
        }
        verify_begin();
    }
}

static void swap(void)
{
    FRESULT r;
    FILINFO st;
    int had_app;

    close_files();
    som_writes(1);
    r = f_unlink(DST_BAK);
    if (r != FR_OK && r != FR_NO_FILE) {
        fail(ferr(r, "CAN'T REMOVE APP.BAK"));
        return;
    }
    r = f_rename(DST, DST_BAK);
    had_app = r == FR_OK;
    if (r != FR_OK && r != FR_NO_FILE) {
        fail(ferr(r, "CAN'T RENAME APP"));
        return;
    }
    r = f_rename(DST_NEW, DST);
    if (r != FR_OK) {
        if (had_app && f_rename(DST_BAK, DST) != FR_OK) {
            som_writes(0);
            update_error = "CHECK THE BOOT CARD";
            state = UPD_FAILED;
            return;
        }
        fail(ferr(r, "CAN'T RENAME APP.NEW"));
        return;
    }
    som_writes(0);
    if (!som_mount() || f_stat(DST, &st) != FR_OK || (uint32_t)st.fsize != len) {
        update_error = "CHECK THE BOOT CARD";
        state = UPD_FAILED;
        return;
    }
    state = UPD_DONE;
}

static void verify_step(void)
{
    UINT got = 0;
    FRESULT r = f_read(&fi, buf, CHUNK, &got);

    if (r != FR_OK || (got < CHUNK && done + got != len)) {
        fail("VERIFY FAILED");
        return;
    }
    copy_crc = appid_crc32(copy_crc, buf, got);
    done += got;
    if (done >= len) {
        if (copy_crc != want_crc) {
            fail("VERIFY FAILED");
            return;
        }
        swap();
    }
}

void update_poll(void)
{
    uint32_t t0 = time_us();

    while (update_busy() && time_us() - t0 < BUDGET_US) {
        switch (state) {
        case UPD_SCANNING: scan_step(); break;
        case UPD_COPYING: copy_step(); break;
        case UPD_VERIFYING: verify_step(); break;
        }
    }
}

void update_cancel(void)
{
    if (update_busy()) {
        fail("CANCELLED");
        state = UPD_IDLE;
    }
}

int update_state(void) { return state; }
int update_kind(void) { return id.kind; }
uint32_t update_size(void) { return len; }
const char *update_found(void) { return id.name; }

int update_busy(void)
{
    return state == UPD_SCANNING || state == UPD_COPYING || state == UPD_VERIFYING;
}

int update_percent(void)
{
    uint32_t p = len ? (uint32_t)((uint64_t)done * 100u / len) : 0;

    return state == UPD_COPYING ? (int)(p * 3u / 4u) : state == UPD_VERIFYING ? (int)(75u + p / 4u) :
           state == UPD_DONE ? 100 : (int)p;
}

static void spin_us(uint32_t us)
{
    uint32_t t0 = time_ticks();

    while (time_ticks() - t0 < us * 24u) {
    }
}

void update_reset(void)
{
    storage_flush();
    f_mount(0, "0:", 0);
    audio_mute();
    spin_us(50000);
    /* Caches and MMU stay on: the reset doesn't need them off, and turning
     * the D-cache off with dirty lines in it corrupted the stack on
     * hardware. The card writes are done (mmc.c cleans its DMA buffers). */
    __asm__ volatile("cpsid if" ::: "memory");
    REG(PRM_RSTCTRL) = RST_GLOBAL_COLD_SW;
    __asm__ volatile("dsb\n isb" ::: "memory");
    spin_us(RESET_WAIT_US);
    gfx_clear();
    gfx_title(0, 2, "LOAD SOFTWARE", C_TITLE);
    gfx_text(4, 30, "INSTALLED", C_GREEN);
    gfx_text(4, 50, "RESET DIDN'T HAPPEN:", C_WHITE);
    gfx_title(4, 66, "POWER CYCLE", C_YELLOW);
    gfx_text(4, 90, "TURN THE MODULE OFF", C_DIM);
    gfx_text(4, 100, "AND ON AGAIN", C_DIM);
    oled_flush();
    for (;;) {
    }
}
