#include "wavelist.h"
#include "preset.h"
#include "samples.h"
#include "systime.h"
#include "wavecvt.h"
#include "wavefile.h"

#include <string.h>

struct rec {
    uint16_t smp;
    uint8_t first, waves;
    uint32_t id;
};

struct chan {
    struct wave_set set[2];
    uint8_t *mem[2];
    uint32_t cap;               /* bytes of each buffer */
    uint8_t cur;                /* set[cur] is the published one */
    uint8_t built, retry, noreuse;
    uint32_t key, failed;
    uint8_t status[WAVE_FILES_MAX], waves[WAVE_FILES_MAX], fail_st[WAVE_FILES_MAX];
    struct rec rec[WAVE_FILES_MAX];
    unsigned nfiles, count;
};

static struct chan chans[CHANNELS];
static const struct wave_set *volatile published[CHANNELS];
static volatile uint32_t pub_gen[CHANNELS];

static struct {
    int active, ch;
    uint8_t kind;
    uint32_t key;
    unsigned nfiles, file, slots, max;
    uint8_t *dst;
    int open;                   /* the current file's frames are being converted */
    uint32_t flen, starts[BANK_SLOTS];
    unsigned nframes, frame;
    struct wf_src src;
    struct wf_frame cur;
    uint8_t status[WAVE_FILES_MAX], waves[WAVE_FILES_MAX];
    struct rec rec[WAVE_FILES_MAX];
    uint8_t card_fail, noreuse;
} job;

#define WAVE_BUDGET_US 4000u

static unsigned rr;
static int (*card_hook)(void);

void wavelist_card_hook(int (*fn)(void))
{
    card_hook = fn;
}

uint32_t wavelist_gen(int ch)
{
    return pub_gen[ch];
}

const struct wave_set *wavelist_set(int ch)
{
    return published[ch];
}

int wavelist_busy(void)
{
    return job.active;
}

int wavelist_count(int ch)
{
    return (int)chans[ch].count;
}

int wavelist_status(int ch, int k, int *waves)
{
    if (k < 0 || (unsigned)k >= chans[ch].nfiles) {
        return WL_PENDING;
    }
    if (waves) {
        *waves = chans[ch].waves[k];
    }
    return chans[ch].status[k];
}

static void abort_job(void)
{
    if (job.active) {
        samples_points_end();
    }
    job.active = job.open = 0;
}

void wavelist_pool_reset(void)
{
    abort_job();
    for (int c = 0; c < CHANNELS; c++) {
        published[c] = 0;
        pub_gen[c]++;
        memset(&chans[c], 0, sizeof(chans[c]));
    }
}

/* The format of the first wave-machine zone of the channel, then of its Stereo/Right channels (their
 * own zones play its list); zones of the other format get no waves. */
static const struct wave_voice *kind_of(int ch)
{
    for (int c = ch; c < CHANNELS && (c == ch || preset.ch[c].mode == MODE_STEREO); c++) {
        for (int z = 0; z < ZONES; z++) {
            unsigned m = preset.ch[c].s.zone[z].machine;

            if (m && m < VOICE_COUNT && voices[m] && (voices[m]->flags & VF_WAVES)) {
                return (const struct wave_voice *)voices[m]->ops;
            }
        }
    }
    return 0;
}

static int status_of(unsigned smp)
{
    const struct sample *s;

    if (!smp || !samples_valid((int)smp - 1)) {
        return WL_MISSING;
    }
    s = &samples[smp - 1];
    if (s->state == SMP_FOUND) {
        samples_probe((int)smp - 1);
    }
    if (s->state == SMP_MISSING) {
        return WL_MISSING;
    }
    if (samples_open_failed((int)smp - 1)) {
        return WL_NOCARD;
    }
    if (s->state < SMP_HEADER || s->state > SMP_NOMEM || !s->frames) {
        return WL_BAD;
    }
    return s->frames > WAVE_FILE_MAX_POINTS ? WL_LONG : WL_OK;
}

static uint32_t hash(uint32_t h, uint32_t v)
{
    return (h ^ v) * 16777619u;
}

static uint32_t file_id(unsigned smp, uint8_t kind)
{
    const struct sample *s = &samples[smp - 1];
    uint32_t h = hash(2166136261u, kind);

    h = hash(h, s->frames);
    h = hash(h, s->file_size);
    h = hash(h, s->data_off);
    return hash(h, s->frame_points);
}

/* What a channel's waves depend on: the machine's format and the files. */
static uint32_t key_of(int ch, const struct wave_voice *wv)
{
    const struct channel_cfg *c = &preset.ch[ch];
    uint32_t h = hash(2166136261u, wv->kind);

    h = hash(h, c->nwave_files);
    for (unsigned k = 0; k < c->nwave_files; k++) {
        unsigned smp = c->wave_files[k];
        int st = status_of(smp);

        h = hash(h, smp);
        h = hash(h, (uint32_t)st);
        if (st == WL_OK || st == WL_LONG) {
            h = hash(h, file_id(smp, wv->kind));
        }
    }
    return h;
}

static unsigned max_slots(uint8_t kind)
{
    return kind == WS_WAVE ? WAVE_SLOTS : BANK_SLOTS;
}

unsigned wavelist_slots(int ch)
{
    const struct wave_voice *wv = kind_of(ch);

    return wv ? max_slots(wv->kind) : 0;
}

unsigned wavelist_waves(uint32_t points, uint32_t clm, unsigned room)
{
    uint32_t starts[BANK_SLOTS], len;

    if (points > WAVE_FILE_MAX_POINTS) {
        return 1;
    }
    return wave_cut(points, clm, room < BANK_SLOTS ? room : BANK_SLOTS, starts, &len);
}

int wavelist_file(unsigned smp, unsigned room, int *waves)
{
    int st = status_of(smp);
    unsigned w = 1;

    if (st == WL_OK) {
        w = wavelist_waves(samples[smp - 1].frames, samples[smp - 1].frame_points, room);
        if (!w) {
            st = WL_BAD;
            w = 1;
        }
    }
    if (waves) {
        *waves = (int)w;
    }
    return st;
}

int wavelist_entry(int ch, int k, int *first, int *waves)
{
    const struct wave_voice *wv = kind_of(ch);
    const struct channel_cfg *c = &preset.ch[ch];
    unsigned max = wv ? max_slots(wv->kind) : 0, used = 0;
    int st, w = 0;

    for (int j = 0; j <= k && j < c->nwave_files; j++) {
        int room = (int)(max - used);

        w = 0;
        if (used >= max) {
            st = WL_NOSLOT;
        } else {
            st = wavelist_file(c->wave_files[j], (unsigned)room, &w);
        }
        if (j == k) {
            *first = used < max ? (int)used : -1;
            *waves = st == WL_NOSLOT ? 0 : w;
            if (chans[ch].failed && chans[ch].fail_st[k] && chans[ch].failed == key_of(ch, wv)) {
                return chans[ch].fail_st[k];
            }
            return st;
        }
        used += (unsigned)w;
    }
    *first = -1;
    *waves = 0;
    return WL_PENDING;
}

static void start(int ch, const struct wave_voice *wv, uint32_t key)
{
    struct chan *c = &chans[ch];
    uint32_t need = wv->kind == WS_WAVE ? WAVE_TABLES * WAVE_POINTS * 2u : BANK_SLOTS * (uint32_t)sizeof(struct bank_slot);

    if (c->cap < need) {
        uint8_t *a = samples_aux(need), *b = a ? samples_aux(need) : 0;

        if (!b) {
            if (a) {
                samples_aux_release(a, need);
            }
            c->failed = key;
            for (unsigned k = 0; k < WAVE_FILES_MAX; k++) {
                c->fail_st[k] = WL_NOMEM;
            }
            if (!c->built) {
                c->nfiles = preset.ch[ch].nwave_files;
                for (unsigned k = 0; k < c->nfiles; k++) {
                    c->status[k] = WL_NOMEM;
                    c->waves[k] = 0;
                }
            }
            return;
        }
        c->mem[0] = a;
        c->mem[1] = b;
        c->cap = need;
        c->built = 0;
        published[ch] = 0;
        pub_gen[ch]++;
    }
    if (c->built && c->set[c->cur].kind != wv->kind) {
        c->built = 0;
        published[ch] = 0;
        pub_gen[ch]++;
    }
    memset(&job, 0, sizeof(job));
    job.noreuse = c->noreuse;
    job.active = 1;
    job.ch = ch;
    job.kind = wv->kind;
    job.key = key;
    job.nfiles = preset.ch[ch].nwave_files;
    job.max = max_slots(wv->kind);
    job.dst = c->mem[c->built ? !c->cur : 0];
    memset(job.dst, 0, need);
}

static void finish(void)
{
    struct chan *c = &chans[job.ch];
    unsigned side = c->built ? !c->cur : 0;

    samples_points_end();
    if (job.card_fail) {
        memset(c->fail_st, 0, sizeof(c->fail_st));
        for (unsigned k = 0; k < job.file && k < job.nfiles; k++) {
            c->fail_st[k] = job.status[k] == WL_NOCARD ? WL_NOCARD : 0;
        }
        c->failed = job.key;
        c->retry = 1;
        if (c->built) {
            job.active = 0;
            return;
        }
    }
    if (job.kind == WS_WAVE) {
        int16_t *t = (int16_t *)job.dst;

        for (unsigned k = job.slots; k < WAVE_TABLES && job.slots; k++) {
            memcpy(t + k * WAVE_POINTS, t + (job.slots - 1) * WAVE_POINTS, WAVE_POINTS * sizeof(int16_t));
        }
    }
    c->set[side].kind = job.kind;
    c->set[side].count = (uint8_t)job.slots;
    c->set[side].octave = 1;
    c->set[side].wave = job.kind == WS_WAVE ? (const int16_t *)job.dst : 0;
    c->set[side].bank = job.kind == WS_BANK ? (const struct bank_slot *)job.dst : 0;
    for (unsigned k = job.file; k < job.nfiles; k++) {
        job.status[k] = WL_NOSLOT;
        job.waves[k] = 0;
    }
    memcpy(c->status, job.status, sizeof(c->status));
    memcpy(c->waves, job.waves, sizeof(c->waves));
    memcpy(c->rec, job.rec, sizeof(c->rec));
    c->nfiles = job.nfiles;
    c->count = job.slots;
    c->key = job.key;
    c->noreuse = 0;
    if (!job.card_fail) {
        c->failed = c->retry = 0;
        memset(c->fail_st, 0, sizeof(c->fail_st));
    }
    __asm__ volatile("dmb" ::: "memory");
    c->cur = (uint8_t)side;
    c->built = 1;
    published[job.ch] = &c->set[side];
    pub_gen[job.ch]++;
    job.active = 0;
}

static void next_file(int status, unsigned waves)
{
    if (status == WL_NOCARD || (status == WL_OK && samples_points_fault())) {
        status = WL_NOCARD;
        job.card_fail = 1;
    }
    if (status == WL_NOCARD) {
        memset(&job.rec[job.file], 0, sizeof(job.rec[0]));
    }
    job.status[job.file] = (uint8_t)status;
    job.waves[job.file] = (uint8_t)waves;
    job.file++;
    job.open = 0;
    samples_points_end();
}

/* A file that gave nothing playable is one silent wave, its slot kept. */
static void silent(int status)
{
    job.slots++;
    next_file(status, 1);
}

static unsigned slot_bytes(void)
{
    return job.kind == WS_WAVE ? WAVE_POINTS * 2u : (unsigned)sizeof(struct bank_slot);
}

/* The file's waves are already in the published set unchanged: copied, not read again. */
static int reuse(unsigned smp, unsigned nframes)
{
    const struct chan *c = &chans[job.ch];

    if (!c->built || job.noreuse || job.max - job.slots < nframes) {
        return 0;
    }
    for (unsigned k = 0; k < c->nfiles; k++) {
        const struct rec *r = &c->rec[k];

        if (r->smp == smp && r->waves == nframes && r->id == file_id(smp, job.kind) &&
            wavelist_waves(samples[smp - 1].frames, samples[smp - 1].frame_points, job.max) == nframes) {
            memcpy(job.dst + job.slots * slot_bytes(), c->mem[c->cur] + r->first * slot_bytes(), nframes * slot_bytes());
            job.rec[job.file] = (struct rec){ (uint16_t)smp, (uint8_t)job.slots, (uint8_t)nframes, r->id };
            job.slots += nframes;
            next_file(WL_OK, nframes);
            return 1;
        }
    }
    return 0;
}

static int reader_seek(void *ctx, uint32_t point)
{
    (void)ctx;
    return samples_points_seek(point);
}

static uint32_t reader_next(void *ctx, float *out, uint32_t n)
{
    (void)ctx;
    return samples_points_next(out, n);
}

static void builtin_step(void)
{
    static float cycle[1024];

    if (job.open) {
        if (bank_job_step()) {
            job.open = 0;
            job.slots++;
            job.file++;
        }
        return;
    }
    if (job.file >= WAVE_BUILTIN || job.slots >= job.max) {
        finish();
        return;
    }
    wave_builtin(job.file, cycle);
    if (job.kind == WS_WAVE) {
        float pick[WAVE_POINTS];

        for (unsigned i = 0; i < WAVE_POINTS; i++) {
            pick[i] = cycle[wave_pick(i, 1024)];
        }
        wave_to_table(pick, (int16_t *)job.dst + job.slots * WAVE_POINTS);
    } else {
        bank_job_begin(cycle, 1024, (struct bank_slot *)job.dst + job.slots);
        job.open = 1;
        return;
    }
    job.slots++;
    job.file++;
}

static void step(void)
{
    if (job.nfiles == 0) {
        builtin_step();
        return;
    }
    if (!job.open) {
        unsigned smp;
        int st;

        if (job.file >= job.nfiles || job.slots >= job.max) {
            finish();
            return;
        }
        smp = preset.ch[job.ch].wave_files[job.file];
        st = status_of(smp);
        if (st != WL_OK) {
            silent(st);
            return;
        }
        job.src = (struct wf_src){ samples[smp - 1].frames, samples[smp - 1].frame_points, reader_seek, reader_next, 0 };
        job.nframes = wave_cut(job.src.points, job.src.frame_points, job.max - job.slots, job.starts, &job.flen);
        if (job.nframes && reuse(smp, job.nframes)) {
            return;
        }
        if (!job.nframes || !samples_points_begin((int)smp - 1)) {
            silent(job.nframes && samples_points_fault() ? WL_NOCARD : WL_BAD);
            return;
        }
        job.rec[job.file] = (struct rec){ (uint16_t)smp, (uint8_t)job.slots, (uint8_t)job.nframes, file_id(smp, job.kind) };
        job.open = 1;
        job.frame = 0;
        wf_begin(&job.cur, &job.src, job.starts[0], job.flen, job.kind == WS_BANK);
        return;
    }
    void *out = job.kind == WS_WAVE ? (void *)((int16_t *)job.dst + job.slots * WAVE_POINTS)
                                    : (void *)((struct bank_slot *)job.dst + job.slots);

    if (!wf_step(&job.cur, out)) {
        return;
    }
    job.slots++;
    if (++job.frame >= job.nframes) {
        next_file(WL_OK, job.nframes);
    } else {
        wf_begin(&job.cur, &job.src, job.starts[job.frame], job.flen, job.kind == WS_BANK);
    }
}

int wavelist_failed(int ch)
{
    return chans[ch].failed != 0;
}

int wavelist_waiting(void)
{
    for (int c = 0; c < CHANNELS; c++) {
        if (chans[c].retry) {
            return 1;
        }
    }
    return 0;
}

void wavelist_card_back(void)
{
    for (int ch = 0; ch < CHANNELS; ch++) {
        struct chan *c = &chans[ch];

        if (!c->retry) {
            continue;
        }
        for (unsigned k = 0; k < preset.ch[ch].nwave_files; k++) {
            unsigned smp = preset.ch[ch].wave_files[k];

            if (smp && samples_open_failed((int)smp - 1)) {
                samples_reprobe((int)smp - 1);
            }
        }
        c->failed = c->retry = 0;
        c->key = 0;
        memset(c->fail_st, 0, sizeof(c->fail_st));
    }
}

void wavelist_reload(int ch)
{
    struct chan *c = &chans[ch];

    for (unsigned k = 0; k < preset.ch[ch].nwave_files; k++) {
        unsigned smp = preset.ch[ch].wave_files[k];

        if (smp) {
            samples_reprobe((int)smp - 1);
        }
    }
    if (job.active && job.ch == ch) {
        abort_job();
    }
    c->failed = c->retry = 0;
    c->key = 0;
    c->noreuse = 1;
    memset(c->fail_st, 0, sizeof(c->fail_st));
}

void wavelist_poll(void)
{
    uint32_t t0 = time_us();

    if (!job.active) {
        for (int k = 0; k < CHANNELS; k++) {
            int ch = (int)((rr + (unsigned)k) % CHANNELS);
            const struct wave_voice *wv = preset.ch[ch].mode == MODE_STEREO ? 0 : kind_of(ch);
            uint32_t key;

            if (!wv) {
                continue;
            }
            key = key_of(ch, wv);
            if ((chans[ch].built && chans[ch].key == key) || chans[ch].failed == key) {
                continue;
            }
            if (card_hook) {
                card_hook();
                key = key_of(ch, wv);
                if ((chans[ch].built && chans[ch].key == key) || chans[ch].failed == key) {
                    continue;
                }
            }
            rr = (unsigned)ch + 1;
            start(ch, wv, key);
            break;
        }
    }
    if (job.active) {
        const struct wave_voice *wv = kind_of(job.ch);

        if (!wv || wv->kind != job.kind || key_of(job.ch, wv) != job.key) {
            abort_job();
            return;
        }
        do {
            step();
        } while (job.active && time_us() - t0 < WAVE_BUDGET_US);
    }
}
