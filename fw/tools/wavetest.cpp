// Host test of the WAVE family's wave conversion (src/wavecvt.c, src/wavefile.c) and of the
// DP-WAVE octave read (mnmd/src/dpro.cpp). usage: wavetest [--packs DIR_OXFORD DIR_IMMORTAL] [--samples DIR]
// Optional inputs (Elektron packs, wavetable files, Architecture/AKWF single cycles) are read-only;
// their tests are skipped, and said so, when a path is missing.
#include <dirent.h>
#include <sys/resource.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <time.h>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include "voices.h"
#include "wav.h"
#include "wavecvt.h"
#include "wavefile.h"
}

extern const wave_voice mnmd_voice_dp_wave, mnmd_voice_dp_ddrw, mnmd_voice_dp_dens;
unsigned mdkit_noise_salt;

static int fails, checks, skipped;
#define CHECK(c, ...)                              \
    do {                                           \
        checks++;                                  \
        if (!(c)) {                                \
            fails++;                               \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);              \
            std::printf("\n");                      \
        }                                          \
    } while (0)

// ---- a file read through the same interface the card reader gives ----

struct File {
    FILE* f = nullptr;
    wav_info w{};
    uint32_t pos = 0;
};

static uint32_t file_read(void* ctx, uint32_t off, void* buf, uint32_t n) {
    FILE* f = static_cast<File*>(ctx)->f;
    std::fseek(f, off, SEEK_SET);
    return static_cast<uint32_t>(std::fread(buf, 1, n, f));
}

static bool open_file(File& F, const std::string& path) {
    F.f = std::fopen(path.c_str(), "rb");
    if (!F.f) return false;
    std::fseek(F.f, 0, SEEK_END);
    long size = std::ftell(F.f);
    if (wav_parse(file_read, &F, static_cast<uint32_t>(size), &F.w)) {
        std::fclose(F.f);
        F.f = nullptr;
        return false;
    }
    return true;
}

static int f_seek(void* ctx, uint32_t p) {
    File& F = *static_cast<File*>(ctx);
    if (p >= F.w.frames) return 0;
    F.pos = p;
    return 1;
}

static uint32_t f_next(void* ctx, float* out, uint32_t n) {
    File& F = *static_cast<File*>(ctx);
    n = n < F.w.frames - F.pos ? n : F.w.frames - F.pos;
    std::vector<uint8_t> b(static_cast<size_t>(n) * F.w.block);
    std::fseek(F.f, F.w.data_off + F.pos * F.w.block, SEEK_SET);
    uint32_t got = static_cast<uint32_t>(std::fread(b.data(), F.w.block, n, F.f));
    for (uint32_t i = 0; i < got; ++i)
        out[i] = wave_point(b.data() + static_cast<size_t>(i) * F.w.block, F.w.channels, F.w.bits, F.w.is_float);
    F.pos += got;
    return got;
}

static wf_src src_of(File& F) { return wf_src{F.w.frames, F.w.frame_points, f_seek, f_next, &F}; }

static void run_frame(const wf_src& s, uint32_t start, uint32_t len, int bank, void* out, unsigned* steps = nullptr) {
    wf_frame fr;
    wf_begin(&fr, &s, start, len, bank);
    unsigned n = 1;
    while (!wf_step(&fr, out)) n++;
    if (steps) *steps = n;
}

// ---- 1. the nearest-point rule ----

static void test_pick() {
    static const unsigned sizes[] = {223, 256, 512, 600, 2048};
    for (unsigned n : sizes) {
        bool exact = true;
        for (unsigned i = 0; i < WAVE_POINTS; ++i)
            exact &= wave_pick(i, n) == static_cast<uint32_t>(std::floor(static_cast<double>(i) * n / WAVE_POINTS));
        CHECK(exact, "pick rule, %u points", n);
        // A ramp frame: the table is the picked ramp, mean removed, scaled to the peak, rounded.
        std::vector<float> frame(n);
        for (unsigned j = 0; j < n; ++j) frame[j] = static_cast<float>(j) / n - 0.3f;
        float picks[WAVE_POINTS];
        int16_t table[WAVE_POINTS];
        for (unsigned i = 0; i < WAVE_POINTS; ++i) picks[i] = frame[wave_pick(i, n)];
        wave_to_table(picks, table);
        double mean = 0, peak = 0;
        for (unsigned i = 0; i < WAVE_POINTS; ++i) mean += picks[i];
        mean /= WAVE_POINTS;
        for (unsigned i = 0; i < WAVE_POINTS; ++i) peak = std::fmax(peak, std::fabs(picks[i] - mean));
        int worst = 0;
        for (unsigned i = 0; i < WAVE_POINTS; ++i) {
            double e = (picks[i] - mean) / peak * WAVE_PEAK;
            worst = std::max(worst, static_cast<int>(std::fabs(table[i] - std::round(e))));
        }
        CHECK(worst <= 1, "table of a %u-point ramp is %d off", n, worst);
        // Shorter frames repeat points, longer ones drop them.
        unsigned dup = 0, drop = 0;
        for (unsigned i = 1; i < WAVE_POINTS; ++i) {
            uint32_t d = wave_pick(i, n) - wave_pick(i - 1, n);
            dup += d == 0;
            drop += d > 1;
        }
        CHECK((n < WAVE_POINTS) == (dup > 0) && (n > WAVE_POINTS) == (drop > 0) && (n != WAVE_POINTS || (!dup && !drop)),
              "repeat/drop pattern at %u points", n);
    }
}

// ---- 2. mean removal, 3. the stereo fold ----

static void test_mean_fold() {
    float picks[WAVE_POINTS];
    int16_t table[WAVE_POINTS];
    for (unsigned i = 0; i < WAVE_POINTS; ++i) picks[i] = 0.4f + 0.3f * std::sin(6.2831853f * i / WAVE_POINTS);
    wave_to_table(picks, table);
    double mean = 0;
    int peak = 0;
    for (unsigned i = 0; i < WAVE_POINTS; ++i) mean += table[i], peak = std::max(peak, std::abs(static_cast<int>(table[i])));
    CHECK(std::fabs(mean / WAVE_POINTS) < 0.5 && peak == 1023, "mean removed (%.3f), peak %d", mean / WAVE_POINTS, peak);
    for (unsigned i = 0; i < WAVE_POINTS; ++i) picks[i] = 0;
    wave_to_table(picks, table);
    int nz = 0;
    for (unsigned i = 0; i < WAVE_POINTS; ++i) nz += table[i] != 0;
    CHECK(!nz, "a silent frame stays silent");

    const uint8_t st16[4] = {0x00, 0x40, 0x00, 0xe0};   // L = +0.5, R = -0.25
    CHECK(std::fabs(wave_point(st16, 2, 16, 0) - 0.125f) < 1e-6f, "16-bit stereo fold");
    const uint8_t mono16[2] = {0x00, 0x40};
    CHECK(std::fabs(wave_point(mono16, 1, 16, 0) - 0.5f) < 1e-6f, "16-bit mono");
    const uint8_t dual[4] = {0x34, 0x12, 0x34, 0x12};
    CHECK(wave_point(dual, 2, 16, 0) == wave_point(dual, 1, 16, 0), "dual mono folds to itself");
    const uint8_t b24[6] = {0x00, 0x00, 0x40, 0x00, 0x00, 0xc0};   // +0.5, -0.5
    CHECK(std::fabs(wave_point(b24, 2, 24, 0)) < 1e-6f, "24-bit stereo fold");
    const uint8_t b8[2] = {0xc0, 0x40};                            // +0.5, -0.5
    CHECK(std::fabs(wave_point(b8, 2, 8, 0)) < 1e-6f, "8-bit stereo fold");
    float fl[2] = {0.75f, 0.25f};
    CHECK(std::fabs(wave_point(reinterpret_cast<const uint8_t*>(fl), 2, 32, 1) - 0.5f) < 1e-6f, "float stereo fold");
    const uint8_t i32[8] = {0, 0, 0, 0x40, 0, 0, 0, 0x20};         // 0.5, 0.25
    CHECK(std::fabs(wave_point(i32, 2, 32, 0) - 0.375f) < 1e-6f, "32-bit stereo fold");
}

// ---- 4. the octave read: the note's pitch within a cent ----

static double measure_hz(const std::vector<float>& y) {
    // Positive-going zero crossings, interpolated, over the whole run.
    double first = -1, last = 0;
    int n = 0;
    for (size_t i = 1; i < y.size(); ++i) {
        if (y[i - 1] < 0 && y[i] >= 0) {
            double t = i - 1 + -y[i - 1] / static_cast<double>(y[i] - y[i - 1]);
            if (first < 0) first = t;
            last = t;
            ++n;
        }
    }
    return n > 1 ? (n - 1) * 44100.0 / (last - first) : 0;
}

static double octave_error_cents(int note, int octave_flag, double expect_ratio) {
    static int16_t table[WAVE_TABLES * WAVE_POINTS];
    float pick[WAVE_POINTS];
    int16_t one[WAVE_POINTS];
    std::vector<float> cycle(2048);
    for (unsigned j = 0; j < 2048; ++j) cycle[j] = std::sin(6.283185307f * j / 2048);
    for (unsigned i = 0; i < WAVE_POINTS; ++i) pick[i] = cycle[wave_pick(i, 2048)];
    wave_to_table(pick, one);
    for (unsigned k = 0; k < WAVE_TABLES; ++k) std::memcpy(table + k * WAVE_POINTS, one, sizeof(one));
    wave_set ws = {WS_WAVE, WAVE_SLOTS, static_cast<uint8_t>(octave_flag), table, nullptr};
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    const wave_voice& v = mnmd_voice_dp_wave;
    v.p.v.init(state);
    v.set_waves(state, &ws);
    v.p.set_pitch(state, static_cast<int32_t>(std::lround((note - 60) * 65536.0 / 12)));
    std::vector<float> y(44100);
    v.p.v.render(state, y.data(), 44100);
    double hz = measure_hz(std::vector<float>(y.begin() + 2000, y.end()));
    double want = 440 * std::pow(2.0, (note - 69) / 12.0) * expect_ratio;
    return 1200 * std::log2(hz / want);
}

static void test_octave() {
    for (int note : {36, 48, 60, 72, 84}) {
        double c = octave_error_cents(note, 1, 1.0);
        CHECK(std::fabs(c) <= 1.0, "note %d with the octave read: %.3f cents off", note, c);
    }
    double half = octave_error_cents(60, 0, 0.5);
    CHECK(std::fabs(half) <= 1.0, "a table read at the MM's rate plays an octave down (%.3f cents)", half);
}

// ---- the voices at random controls (under ASan and UBSan): finite, bounded, no stray reads ----

static void test_voices() {
    static int16_t table[WAVE_TABLES * WAVE_POINTS];
    static bank_slot bank[BANK_SLOTS];
    static float cycle[1024], pick[WAVE_POINTS];
    for (unsigned n = 0; n < WAVE_BUILTIN; ++n) {
        wave_builtin(n, cycle);
        for (unsigned i = 0; i < WAVE_POINTS; ++i) pick[i] = cycle[wave_pick(i, 1024)];
        wave_to_table(pick, table + n * WAVE_POINTS);
        wave_to_bank(cycle, 1024, &bank[n]);
    }
    for (unsigned n = WAVE_BUILTIN; n < WAVE_TABLES; ++n) std::memcpy(table + n * WAVE_POINTS, table + (WAVE_BUILTIN - 1) * WAVE_POINTS, sizeof(int16_t) * WAVE_POINTS);
    for (unsigned n = WAVE_BUILTIN; n < BANK_SLOTS; ++n) bank[n] = bank[WAVE_BUILTIN - 1];
    const wave_voice* vs[3] = {&mnmd_voice_dp_wave, &mnmd_voice_dp_ddrw, &mnmd_voice_dp_dens};
    const unsigned np[3] = {7, 8, 7};
    unsigned seed = 7;
    auto rnd = [&](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; };
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    std::vector<float> y(2048);
    bool finite = true;
    float peak = 0;
    for (int k = 0; k < 3; ++k) {
        const wave_voice& v = *vs[k];
        wave_set ws = {v.kind, k == 0 ? (uint8_t)WAVE_SLOTS : (uint8_t)BANK_SLOTS, 1, table, bank};
        for (int c = 0; c < 120; ++c) {
            v.p.v.init(state);
            v.set_waves(state, c % 7 == 6 ? nullptr : &ws);
            v.p.set_pitch(state, static_cast<int32_t>(static_cast<int>(rnd(8 * 65536)) - 4 * 65536));
            v.p.set_source(state, static_cast<int32_t>(static_cast<int>(rnd(65536 * 4)) - 65536 * 2));
            for (unsigned i = 0; i < np[k]; ++i) v.p.v.set_control(state, i, rnd(10) < 3 ? 0 : rnd(10) < 5 ? 127 : rnd(128));
            v.p.v.trigger(state);
            for (int r = 0; r < 6; ++r) {
                if (r == 3) {
                    for (unsigned i = 0; i < np[k]; ++i) v.p.v.set_control(state, i, rnd(128));
                    v.p.set_pitch(state, static_cast<int32_t>(static_cast<int>(rnd(8 * 65536)) - 4 * 65536));
                    v.p.v.trigger(state);
                }
                v.p.v.render(state, y.data(), static_cast<unsigned>(1 + rnd(2047)));
                for (float f : y) { finite &= std::isfinite(f); peak = std::fmax(peak, std::fabs(f)); }
            }
        }
    }
    CHECK(finite && peak < 100.0f, "voices at random controls: finite %d peak %.2f", finite, peak);
}

// ---- DDRW's TIME: tempo-linked crossfades, and fades that run while an oscillator is muted by MIX ----

// Level of the sines at f and 2f in a window of y at note 60 (Hann, correlation at the two frequencies).
static void tones(const float* y, unsigned n, double& a1, double& a2) {
    const double f = 261.6256 * (1 - 6.9e-5);
    double s[2][2] = {{0, 0}, {0, 0}};
    for (unsigned i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(6.283185307 * i / n);
        for (int h = 0; h < 2; ++h) {
            const double ph = 6.283185307 * f * (h + 1) * i / 44100.0;
            s[h][0] += w * y[i] * std::sin(ph);
            s[h][1] += w * y[i] * std::cos(ph);
        }
    }
    a1 = std::hypot(s[0][0], s[0][1]) * 4.0 / n;
    a2 = std::hypot(s[1][0], s[1][1]) * 4.0 / n;
}

static void ddrw_banks(bank_slot* bank) {
    static float cycle[1024];
    for (int h = 0; h < 2; ++h) {
        for (unsigned j = 0; j < 1024; ++j) cycle[j] = std::sin(6.283185307f * (h + 1) * j / 1024);
        wave_to_bank(cycle, 1024, &bank[h]);
    }
    for (unsigned n = 2; n < BANK_SLOTS; ++n) bank[n] = bank[0];
}

// Blocks a crossfade from the sine at f to the one at 2f takes (10% to 90% of the way, scaled to a whole fade).
static double fade_blocks(unsigned time, uint32_t bpm10) {
    static bank_slot bank[BANK_SLOTS];
    ddrw_banks(bank);
    wave_set ws = {WS_BANK, BANK_SLOTS, 0, nullptr, bank};
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    const wave_voice& v = mnmd_voice_dp_ddrw;
    v.p.v.init(state);
    v.set_waves(state, &ws);
    v.set_tempo(state, bpm10);
    v.p.set_pitch(state, 0);
    const unsigned ctl[8] = {0, 0, 0, time, 0, 0, 0, 64};   // MIX 0: oscillator 1 only
    for (unsigned i = 0; i < 8; ++i) v.p.v.set_control(state, i, ctl[i]);
    std::vector<float> y(4096);
    v.p.v.render(state, y.data(), 4096);
    v.p.v.set_control(state, 0, 2);   // WAV1: the slot with 2f
    std::vector<float> all;
    const unsigned windows = 600;
    for (unsigned k = 0; k < windows; ++k) {
        v.p.v.render(state, y.data(), 512);
        all.insert(all.end(), y.begin(), y.begin() + 512);
        if (k > 8) {
            double a1, a2;
            tones(&all[all.size() - 1024], 1024, a1, a2);
            if (a1 < 0.02 * a2) break;
        }
    }
    double t10 = -1, t90 = -1;
    for (size_t i = 0; i + 1024 <= all.size(); i += 64) {
        double a1, a2;
        tones(&all[i], 1024, a1, a2);
        const double x = a2 / (a1 + a2);
        if (t10 < 0 && x > 0.1) t10 = i + 512;
        if (t90 < 0 && x > 0.9) t90 = i + 512;
    }
    return (t90 - t10) / 0.8 / 16.0;
}

static void test_time() {
    const unsigned n120[3] = {173, 259, 345};   // TIME 1, 2, 3 at 120 BPM, in 16-frame blocks
    for (unsigned t = 1; t <= 3; ++t) {
        const double b = fade_blocks(t, 1200);
        CHECK(std::fabs(b / n120[t - 1] - 1) < 0.12, "TIME %u at 120 BPM: a fade of %.0f blocks, expected %u", t, b, n120[t - 1]);
        if (t < 3) continue;
        const double h = fade_blocks(t, 600), d = fade_blocks(t, 2400);
        CHECK(std::fabs(h / b - 2) < 0.15 && std::fabs(d / b - 0.5) < 0.1, "TIME %u follows the tempo: 60 BPM %.0f, 120 %.0f, 240 %.0f blocks", t, h, b, d);
    }
    const double z = fade_blocks(0, 1200);
    CHECK(z < 3, "TIME 0 fades in one block (%.1f)", z);

    // MIX at an extreme leaves oscillator 1 unheard; its fade must still run.
    static bank_slot bank[BANK_SLOTS];
    ddrw_banks(bank);
    wave_set ws = {WS_BANK, BANK_SLOTS, 0, nullptr, bank};
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    const wave_voice& v = mnmd_voice_dp_ddrw;
    v.p.v.init(state);
    v.set_waves(state, &ws);
    v.p.set_pitch(state, 0);
    const unsigned ctl[8] = {0, 127, 0, 1, 0, 0, 0, 64};   // MIX 127: oscillator 2 only; WAV2 = the sine at f
    for (unsigned i = 0; i < 8; ++i) v.p.v.set_control(state, i, ctl[i]);
    std::vector<float> y(4096);
    v.p.v.render(state, y.data(), 4096);
    v.p.v.set_control(state, 0, 2);   // WAV1 changes while it is muted; TIME 1 is 173 blocks
    v.p.v.render(state, y.data(), 4096);
    v.p.v.set_control(state, 1, 0);   // MIX to oscillator 1
    v.p.v.render(state, y.data(), 256);
    v.p.v.render(state, y.data(), 1024);
    double a1, a2;
    tones(y.data(), 1024, a1, a2);
    CHECK(a2 > 0.2 && a1 < 0.02 * a2, "a fade that ran while MIX muted the oscillator is done: %.4f at f, %.4f at 2f", a1, a2);
}


// ---- a list that shrinks, a clock at an absurd tempo, a voice that sleeps, SYNC at a channel with no pitch ----

static void test_edges() {
    static bank_slot bank[BANK_SLOTS];
    ddrw_banks(bank);
    for (unsigned n = 2; n < BANK_SLOTS; ++n) bank[n] = bank[0];   // slot 40 plays the sine at f; slot 1 the one at 2f
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    const wave_voice& v = mnmd_voice_dp_ddrw;
    std::vector<float> y(4096);
    double a1, a2;

    // The absurd tempos play as the clamped ones.
    CHECK(fade_blocks(1, 0xffffffffu) == fade_blocks(1, 9990) && fade_blocks(1, 1) == fade_blocks(1, 10),
          "TIME at an audio-rate clock or a stopped one plays as the nearest sane tempo");

    // The list shrinks while a slot past its new end plays: the oscillator takes the new slot at once.
    wave_set big = {WS_BANK, BANK_SLOTS, 0, nullptr, bank}, small = {WS_BANK, 2, 0, nullptr, bank};
    v.p.v.init(state);
    v.set_waves(state, &big);
    v.p.set_pitch(state, 0);
    const unsigned ctl[8] = {80, 0, 0, 3, 0, 0, 0, 64};   // WAV1 = slot 40, TIME 3
    for (unsigned i = 0; i < 8; ++i) v.p.v.set_control(state, i, ctl[i]);
    v.p.v.render(state, y.data(), 4096);
    v.set_waves(state, &small);
    v.p.v.render(state, y.data(), 2048);
    v.p.v.render(state, y.data(), 1024);
    tones(y.data(), 1024, a1, a2);
    CHECK(a2 > 0.2 && a1 < 0.05 * a2, "after the list shrank to 2 the slot clamps and plays at once: %.3f at f, %.3f at 2f", a1, a2);

    // A sleeping voice's fade runs on: idle blocks (32 frames each) advance it.
    wave_set ws = {WS_BANK, BANK_SLOTS, 0, nullptr, bank};
    CHECK(v.p.v.idle && mnmd_voice_dp_wave.p.v.idle && mnmd_voice_dp_dens.p.v.idle, "the DP voices have an idle op");
    for (int sleeper = 0; sleeper < 2; ++sleeper) {
        v.p.v.init(state);
        v.set_waves(state, &ws);
        v.p.set_pitch(state, 0);
        const unsigned c2[8] = {0, 0, 0, 3, 0, 0, 0, 64};
        for (unsigned i = 0; i < 8; ++i) v.p.v.set_control(state, i, c2[i]);
        v.p.v.render(state, y.data(), 4096);
        v.p.v.set_control(state, 0, 2);   // WAV1 changes while the voice sleeps; TIME 3 is 345 blocks of 16 frames
        if (sleeper) v.p.v.idle(state, 260);
        v.p.v.render(state, y.data(), 1024);
        tones(y.data(), 1024, a1, a2);
        if (sleeper) CHECK(a2 > 0.2 && a1 < 0.05 * a2, "a fade that ran while asleep is done: %.3f at f, %.3f at 2f", a1, a2);
        else CHECK(a1 > 3 * a2, "(control) an awake voice is only at the start of the fade: %.3f at f, %.3f at 2f", a1, a2);
    }

    // SYNC at a channel with no pitch runs from SFRQ, as SID's MSRC falls back to its own frequency.
    static int16_t table[WAVE_TABLES * WAVE_POINTS];
    static float cycle[1024], pick[WAVE_POINTS];
    for (unsigned n = 0; n < WAVE_TABLES; ++n) {
        wave_builtin(n % WAVE_BUILTIN, cycle);
        for (unsigned i = 0; i < WAVE_POINTS; ++i) pick[i] = cycle[wave_pick(i, 1024)];
        wave_to_table(pick, table + n * WAVE_POINTS);
    }
    wave_set wt = {WS_WAVE, WAVE_SLOTS, 1, table, nullptr};
    const wave_voice& w = mnmd_voice_dp_wave;
    std::vector<float> r[3];
    for (int k = 0; k < 3; ++k) {
        w.p.v.init(state);
        w.set_waves(state, &wt);
        w.p.set_pitch(state, 0);
        w.p.set_source(state, k == 2 ? 65536 : static_cast<int32_t>(0x80000000u));
        const unsigned c3[7] = {20, 0, 0, 0, k == 0 ? 60u : 100u, 70, 64};
        for (unsigned i = 0; i < 7; ++i) w.p.v.set_control(state, i, c3[i]);
        r[k].resize(2048);
        w.p.v.render(state, r[k].data(), 2048);
    }
    CHECK(r[0] == r[1], "SYNC at a channel with no pitch = SYNC from SFRQ");
    CHECK(r[2] != r[1], "SYNC at a channel with a pitch follows it");
}

// ---- cutting ----

static void test_cut() {
    uint32_t st[64], len;
    CHECK(wave_cut(223, 0, 32, st, &len) == 1 && len == 223 && st[0] == 0, "223 points: one frame");
    CHECK(wave_cut(2048, 0, 32, st, &len) == 1 && len == 2048, "2048 points: one frame (the Architecture files)");
    CHECK(wave_cut(2049, 0, 32, st, &len) == 1 && len == FRAME_POINTS && st[0] == 0, "2049 points: one naive frame");
    CHECK(wave_cut(600, 0, 32, st, &len) == 1 && len == 600, "600 points (AKWF): one frame");
    CHECK(wave_cut(4 * 2048, 0, 32, st, &len) == 4 && st[3] == 3 * 2048, "four naive frames in order");
    // Evenly spaced when more frames than slots: first and last included.
    unsigned n = wave_cut(10000, 0, 3, st, &len);   // 4 frames of 2048 into 3 slots
    CHECK(n == 3 && st[0] == 0 && st[1] == 1 * 2048 && st[2] == 3 * 2048, "10000 points, 3 slots: %u frames at %u %u %u", n, st[0], st[1], st[2]);
    n = wave_cut(2048 * 300 + 17, 0, 32, st, &len);
    bool even = n == 32 && st[0] == 0 && st[31] == 299u * 2048;
    for (unsigned k = 1; k < n; ++k) even &= st[k] > st[k - 1] && st[k] % 2048 == 0;
    double ideal = 299.0 / 31;
    for (unsigned k = 0; k < n; ++k) even &= std::fabs(st[k] / 2048.0 - k * ideal) < 1.0;
    CHECK(even, "a long recording: 32 evenly spaced frames");
    n = wave_cut(2048 * 300, 0, 64, st, &len);
    CHECK(n == 64 && st[63] == 299u * 2048, "64 slots take 64 evenly spaced frames");
    // A 'clm' table: frames of its size, in order; more than fit are evenly spaced like the naive frames.
    n = wave_cut(256 * 2048, 2048, 32, st, &len);
    even = n == 32 && len == 2048 && st[0] == 0 && st[31] == 255u * 2048;
    for (unsigned k = 1; k < n; ++k) even &= st[k] > st[k - 1] && st[k] % 2048 == 0;
    ideal = 255.0 / 31;
    for (unsigned k = 0; k < n; ++k) even &= std::fabs(st[k] / 2048.0 - k * ideal) < 1.0;
    CHECK(even, "clm 2048, 256 frames: 32 evenly spaced");
    n = wave_cut(5 * 1024, 1024, 3, st, &len);
    CHECK(n == 3 && st[0] == 0 && st[1] == 2u * 1024 && st[2] == 4u * 1024, "clm 1024, 5 frames, 3 slots: first, middle, last");
    n = wave_cut(10 * 1024, 1024, 64, st, &len);
    CHECK(n == 10 && len == 1024, "clm 1024, 10 frames");
    CHECK(wave_cut(1000, 4096, 32, st, &len) == 1 && len == 1000, "a clm larger than the file: one frame");
    CHECK(wave_cut(1, 0, 32, st, &len) == 0, "one point: nothing");
}

static std::vector<std::string> wavs(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 4 && n[0] != '.' && (n.substr(n.size() - 4) == ".wav" || n.substr(n.size() - 4) == ".WAV"))
                out.push_back(dir + "/" + n);
        }
        closedir(d);
    }
    return out;
}

static void wavs_rec(const std::string& dir, int depth, size_t cap, std::vector<std::string>& out) {
    for (auto& f : wavs(dir)) {
        if (out.size() < cap) out.push_back(f);
    }
    if (depth <= 0) return;
    if (DIR* d = opendir(dir.c_str())) {
        std::vector<std::string> subs;
        while (dirent* e = readdir(d))
            if (e->d_type == DT_DIR && e->d_name[0] != '.') subs.push_back(dir + "/" + e->d_name);
        closedir(d);
        for (auto& s : subs) {
            if (out.size() >= cap) break;
            wavs_rec(s, depth - 1, cap, out);
        }
    }
}

static void test_real_cuts(const std::string& home) {
    // Architecture: 2048-point single cycles, one frame each.
    std::vector<std::string> arch;
    wavs_rec(home + "/Downloads/Architecture Waveforms 2010 Wav24", 3, 400, arch);
    if (arch.empty()) { std::printf("skip: no Architecture files\n"); skipped++; }
    unsigned seen = 0;
    for (auto& p : arch) {
        File F;
        if (!open_file(F, p)) continue;
        uint32_t st[64], len;
        unsigned n = wave_cut(F.w.frames, F.w.frame_points, 32, st, &len);
        if (F.w.frames == 2048 && !F.w.frame_points) {
            CHECK(n == 1 && len == 2048, "Architecture %s", p.c_str());
            ++seen;
        }
        std::fclose(F.f);
        if (seen >= 5) break;
    }
    // AKWF: 600-point cycles.
    unsigned akwf = 0;
    std::vector<std::string> ak, all;
    wavs_rec(home + "/Local/My Samples", 3, 100000, all);
    for (auto& p : all)
        if (p.substr(p.rfind('/') + 1).rfind("AKWF", 0) == 0) ak.push_back(p);
    for (auto& p : ak) {
        File F;
        if (!open_file(F, p)) continue;
        uint32_t st[64], len;
        unsigned n = wave_cut(F.w.frames, F.w.frame_points, 32, st, &len);
        if (F.w.frames == 600 && !F.w.frame_points) { CHECK(n == 1 && len == 600, "AKWF 600 %s", p.c_str()); ++akwf; }
        std::fclose(F.f);
        if (akwf >= 3) break;
    }
    if (!akwf) { std::printf("skip: no 600-point AKWF file\n"); skipped++; }
    // Wavetable files: a 'clm' chunk gives the frame size; every frame converts.
    auto tables = wavs(home + "/Local/My Samples/Wavetables");
    unsigned clm = 0;
    for (auto& p : tables) {
        File F;
        if (!open_file(F, p)) continue;
        if (F.w.frame_points) {
            uint32_t st[64], len;
            unsigned n = wave_cut(F.w.frames, F.w.frame_points, 32, st, &len);
            unsigned expect = F.w.frames / F.w.frame_points < 32 ? F.w.frames / F.w.frame_points : 32;
            CHECK(n == expect && len == F.w.frame_points && st[0] == 0, "clm table %s: %u frames of %u", p.c_str(), n, len);
            static int16_t wv[WAVE_POINTS];
            static bank_slot bank;
            wf_src s = src_of(F);
            run_frame(s, st[n - 1], len, 0, wv);
            run_frame(s, st[n - 1], len, 1, &bank);
            int peak = 0, bpeak = 0;
            for (int i = 0; i < WAVE_POINTS; ++i) peak = std::max(peak, std::abs((int)wv[i]));
            for (int i = 0; i < BANK_WORDS; ++i) bpeak = std::max(bpeak, std::abs((int)bank.pt[i]));
            CHECK(peak >= 1000 && peak <= 1023 && bpeak >= 3000 && bpeak <= 4000, "clm %s: last frame peaks %d / %d", p.c_str(), peak, bpeak);
            ++clm;
        }
        std::fclose(F.f);
        if (clm >= 4) break;
    }
    if (!clm) { std::printf("skip: no clm table found\n"); skipped++; }
    // A long recording: frames evenly spaced over the whole file.
    unsigned rec = 0;
    std::vector<std::string> longs;
    wavs_rec(home + "/Local/My Samples", 2, 600, longs);
    for (auto& p : longs) {
        File F;
        if (!open_file(F, p)) continue;
        if (!F.w.frame_points && F.w.frames > 20 * 2048) {
            uint32_t st[64], len;
            unsigned n = wave_cut(F.w.frames, 0, 32, st, &len);
            unsigned total = F.w.frames / 2048;
            CHECK(len == 2048 && n == (total < 32 ? total : 32) && st[0] == 0, "long file %s", p.c_str());
            CHECK(n < 32 || st[n - 1] == (total - 1) * 2048, "long file %s ends on its last frame", p.c_str());
            ++rec;
        }
        std::fclose(F.f);
        if (rec >= 2) break;
    }
    if (!rec) { std::printf("skip: no long recording\n"); skipped++; }
}

// ---- the banks: both Elektron packs ----

static double harmonic(const int16_t* x, unsigned n, unsigned k) {
    double a = 0, b = 0;
    for (unsigned i = 0; i < n; ++i) {
        double ph = 6.283185307179586 * k * i / n;
        a += x[i] * std::cos(ph);
        b += x[i] * std::sin(ph);
    }
    return 2 * std::hypot(a, b) / n;
}

static void check_bank(const bank_slot& s, const std::string& what, double* worst_gap) {
    int peak = 0;
    for (unsigned l = 0; l < BANK_LEVELS; ++l) {
        unsigned n = bank_level_len[l], off = bank_level_off[l];
        double mean = 0;
        for (unsigned i = 0; i < n; ++i) {
            mean += s.pt[off + i];
            peak = std::max(peak, std::abs(static_cast<int>(s.pt[off + i])));
        }
        CHECK(std::fabs(mean / n) < 1.5, "%s level %u mean %.2f", what.c_str(), l, mean / n);
        // The levels are band-limited to the harmonics below N/2 of level 0; the fade samples to below N/4.
        if (l) {
            unsigned off0 = bank_level_off[l - 1];
            std::vector<int16_t> fade(n);
            for (unsigned i = 0; i < n; ++i)
                fade[i] = static_cast<int16_t>((s.fade[off0 + 2 * i] << 8) | s.fade[off0 + 2 * i + 1]);
            for (unsigned k = 1; k < n / 2; ++k) {
                double lv = harmonic(&s.pt[off], n, k), l0 = harmonic(&s.pt[0], 1024, k), fd = harmonic(fade.data(), n, k);
                *worst_gap = std::fmax(*worst_gap, std::fabs(lv - l0));
                if (k < n / 4) *worst_gap = std::fmax(*worst_gap, std::fabs(fd - l0));
                else CHECK(fd < 2.0, "%s fade %u keeps harmonic %u (%.2f)", what.c_str(), l, k, fd);
            }
            for (unsigned i = 0; i < n; ++i) peak = std::max(peak, std::abs(static_cast<int>(fade[i])));
        }
    }
    CHECK(peak >= 3999 && peak <= 4001, "%s peak %d", what.c_str(), peak);
}

static void test_packs(const std::vector<std::string>& dirs) {
    unsigned files = 0;
    double worst = 0;
    for (auto& dir : dirs) {
        for (auto& p : wavs(dir)) {
            File F;
            if (!open_file(F, p)) continue;
            uint32_t st[64], len;
            unsigned n = wave_cut(F.w.frames, F.w.frame_points, BANK_SLOTS, st, &len);
            CHECK(n == 1, "%s is one frame (%u points)", p.c_str(), F.w.frames);
            static bank_slot bank;
            static int16_t wv[WAVE_POINTS];
            wf_src s = src_of(F);
            run_frame(s, st[0], len, 1, &bank);
            check_bank(bank, p, &worst);
            // The DP-WAVE table of the same frame: 512 nearest points, peak at WAVE_PEAK, no DC.
            run_frame(s, st[0], len, 0, wv);
            int pk = 0;
            double mean = 0;
            for (int i = 0; i < WAVE_POINTS; ++i) pk = std::max(pk, std::abs((int)wv[i])), mean += wv[i];
            CHECK(pk == 1023 && std::fabs(mean / WAVE_POINTS) < 1.0, "%s WAVE table peak %d mean %.2f", p.c_str(), pk, mean / WAVE_POINTS);
            std::fclose(F.f);
            ++files;
        }
    }
    std::printf("packs: %u files, worst level/fade harmonic %.2f of 4000\n", files, worst);
    CHECK(files == 0 || worst < 3.0, "bank harmonics follow level 0 within rounding (%.2f)", worst);
    if (!files) { std::printf("skip: no pack files\n"); skipped++; }
}

// ---- big files: bounded steps and memory; the cap ----

struct Synth {
    uint32_t pos = 0, max_read = 0, reads = 0;
    uint64_t total = 0;
};
static int s_seek(void* c, uint32_t p) { static_cast<Synth*>(c)->pos = p; return 1; }
static uint32_t s_next(void* c, float* out, uint32_t n) {
    Synth& S = *static_cast<Synth*>(c);
    S.max_read = std::max(S.max_read, n);
    S.total += n;
    S.reads++;
    for (uint32_t i = 0; i < n; ++i) out[i] = std::sin(6.2831853f * static_cast<float>((S.pos + i) % 4096) / 4096) * 0.5f + 0.2f;
    S.pos += n;
    return n;
}

static long rss_kb() {
    rusage u;
    getrusage(RUSAGE_SELF, &u);
    return u.ru_maxrss / 1024;   // bytes on macOS
}

static void test_big() {
    Synth s;
    wf_src src = {WAVE_FILE_MAX_POINTS, 0, s_seek, s_next, &s};
    CHECK(wf_check(&src) == WF_OK, "1M points are accepted");
    src.points = WAVE_FILE_MAX_POINTS + 1;
    CHECK(wf_check(&src) == WF_TOO_LONG, "1M + 1 points are rejected");
    src.points = WAVE_FILE_MAX_POINTS;
    static bank_slot bank;
    static int16_t table[WAVE_POINTS];
    long before = rss_kb();
    // The whole file as one frame (a 'clm' of 1M points): the worst case for both formats.
    unsigned steps = 0;
    run_frame(src, 0, WAVE_FILE_MAX_POINTS, 1, &bank, &steps);
    CHECK(s.max_read <= WF_READ_ALL && steps >= WAVE_FILE_MAX_POINTS / WF_STEP_POINTS,
          "bank of a 1M frame: %u steps, largest read %u", steps, s.max_read);
    CHECK(s.total == WAVE_FILE_MAX_POINTS, "every point read once (%llu)", static_cast<unsigned long long>(s.total));
    int peak = 0;
    for (int i = 0; i < BANK_WORDS; ++i) peak = std::max(peak, std::abs((int)bank.pt[i]));
    CHECK(peak >= 3999 && peak <= 4001, "1M frame bank peak %d", peak);
    // The bank's level 0 is the box-averaged file resampled: its fundamental is the signal's 256th harmonic.
    double h256 = harmonic(&bank.pt[0], 1024, 256);
    CHECK(h256 > 3000, "the 4096-point sine in a 1M frame lands on harmonic 256 of level 0 (%.0f)", h256);
    Synth w;
    src.ctx = &w;
    unsigned wsteps = 0;
    run_frame(src, 0, WAVE_FILE_MAX_POINTS, 0, table, &wsteps);
    CHECK(w.total == WAVE_POINTS && w.max_read == 1 && wsteps <= WAVE_POINTS / WF_STEP_PICKS + 1,
          "WAVE of a 1M frame reads only its 512 picks (%llu points in %u steps)", static_cast<unsigned long long>(w.total), wsteps);
    long grown = rss_kb() - before;
    CHECK(grown < 4096, "bounded memory: resident set grew %ld KB", grown);
    // The same through a file of 1M points converted by the cutting rule: 32 naive frames, never the whole file.
    Synth lf;
    src.ctx = &lf;
    uint32_t st[64], len;
    unsigned n = wave_cut(src.points, 0, 32, st, &len);
    for (unsigned k = 0; k < n; ++k) run_frame(src, st[k], len, 1, &bank);
    CHECK(n == 32 && lf.total == 32u * 2048, "a 1M-point recording: %u frames, %llu points read of %u", n, static_cast<unsigned long long>(lf.total), src.points);
}


// The bank build runs as bounded steps and gives the exact DFT's bank, for any frame length.
// Step times are this thread's CPU time (preemption and other load don't count), the best of several runs.
static double now_us() {
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) / 1e3;
}

static void test_bank_job() {
    static bank_slot bank;
    static float frame[BANK_MID_POINTS];
    const unsigned lens[] = {3, 4, 5, 100, 600, 1000, 1023, 1024, 1025, 2048, 3000, 4096, 5000, 8191, 8192};
    double worst_step = 0, worst_total = 0;
    unsigned max_steps = 0;
    for (unsigned m : lens) {
        // harmonics 1, 3 and 17 (or those that fit) with a DC offset
        double ref[1024];
        unsigned h[3] = {1, 3, 17};
        double amp[3] = {1.0, 0.5, 0.25};
        for (unsigned i = 0; i < m; ++i) {
            double v = 0.3;
            for (int j = 0; j < 3; ++j)
                if (h[j] < (m + 1) / 2) v += amp[j] * std::sin(2 * M_PI * h[j] * i / m + j);
            frame[i] = static_cast<float>(v);
        }
        for (unsigned i = 0; i < 1024; ++i) {
            double v = 0;
            for (int j = 0; j < 3; ++j)
                if (h[j] < (m + 1) / 2 && 2 * h[j] < m) v += amp[j] * std::sin(2 * M_PI * h[j] * i / 1024 + j);
            ref[i] = v;
        }
        double best_ws = 1e18, best_total = 1e18;
        unsigned steps = 1;
        for (int run = 0; run < 5; ++run) {
            double t0 = now_us(), step0 = t0, ws = 0;
            steps = 1;
            bank_job_begin(frame, m, &bank);
            while (!bank_job_step()) {
                double t = now_us();
                ws = std::max(ws, t - step0);
                step0 = t;
                steps++;
            }
            best_total = std::min(best_total, now_us() - t0);
            ws = std::max(ws, now_us() - step0);
            best_ws = std::min(best_ws, ws);
        }
        worst_step = std::max(worst_step, best_ws);
        worst_total = std::max(worst_total, best_total);
        max_steps = std::max(max_steps, steps);
        if (m < 8) continue;
        double num = 0, den = 0;
        for (unsigned i = 0; i < 1024; ++i) {
            num += bank.pt[i] * ref[i];
            den += ref[i] * ref[i];
        }
        double g = den > 0 ? num / den : 0, err = 0;
        for (unsigned i = 0; i < 1024; ++i) err = std::max(err, std::fabs(bank.pt[i] - g * ref[i]));
        CHECK(err <= 2.0 && g > 100, "a %u-point frame builds the exact level 0 (gain %.1f, worst error %.2f)", m, g, err);
        int peak = 0;
        for (int i = 0; i < BANK_WORDS; ++i) peak = std::max(peak, std::abs((int)bank.pt[i]));
        CHECK(peak >= 3999 && peak <= 4001, "a %u-point frame: peak %d", m, peak);
    }
    std::printf("bank build: at most %u steps, step <= %.0f us, whole <= %.2f ms (host)\n", max_steps, worst_step, worst_total / 1000);
    CHECK(worst_step < 1000, "a bank build step takes %.0f us", worst_step);
}

int main(int argc, char** argv) {
    std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    std::vector<std::string> packs = {home + "/Downloads/Oxford-Overdrive/Wavetables", home + "/Downloads/Immortal-Waves/Wavetables"};
    for (int i = 1; i + 2 < argc + 0 && std::string(argv[i]) == "--packs"; i += 3) packs = {argv[i + 1], argv[i + 2]};
    test_pick();
    test_mean_fold();
    test_octave();
    test_voices();
    test_time();
    test_edges();
    test_cut();
    test_real_cuts(home);
    test_packs(packs);
    test_big();
    test_bank_job();
    std::printf("%d checks, %d failed, %d skipped\n", checks, fails, skipped);
    return fails != 0;
}
