// Renders one DPRO acceptance case through our voices, feeding the harness's wave data
// straight into the voice core (no file conversion). Same arguments as the harness's drv:
//   dprodrv MACHINE NOTE BLOCKS P0..P7 [--wave f] [--bank f] [BLOCK:pI=V | BLOCK:t ...]
// MACHINE is wave, ddrw or dens; P0..P7 and pI are the Monomachine's eight slots (blanks included).
// Output: mono float32 at 44.1 kHz, 16 frames a block.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include "voices.h"
#include "wavecvt.h"
}

extern const wave_voice mnmd_voice_dp_wave, mnmd_voice_dp_ddrw, mnmd_voice_dp_dens;
unsigned mdkit_noise_salt;

static std::vector<uint32_t> words(const char* path) {
    std::vector<uint32_t> w;
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::fprintf(stderr, "open %s\n", path); std::exit(1); }
    uint32_t v;
    while (std::fread(&v, 4, 1, f) == 1) w.push_back(v);
    std::fclose(f);
    return w;
}

int main(int argc, char** argv) {
    if (argc < 12) return 1;
    const std::string m = argv[1];
    const int note = std::atoi(argv[2]);
    const int blocks = std::atoi(argv[3]);
    int p[8];
    for (int i = 0; i < 8; ++i) p[i] = std::atoi(argv[4 + i]);
    const char *wavef = 0, *bankf = 0;
    struct Ev { int block; int param; int value; };
    std::vector<Ev> ev;
    for (int i = 12; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--wave") wavef = argv[++i];
        else if (a == "--bank") bankf = argv[++i];
        else {
            int b = std::atoi(a.c_str());
            std::string r = a.substr(a.find(':') + 1);
            if (r == "t") ev.push_back({b, -1, 0});
            else ev.push_back({b, std::atoi(r.c_str() + 1), std::atoi(r.c_str() + r.find('=') + 1)});
        }
    }
    const wave_voice* vo = m == "wave" ? &mnmd_voice_dp_wave : m == "ddrw" ? &mnmd_voice_dp_ddrw : &mnmd_voice_dp_dens;
    std::vector<int16_t> table;
    std::vector<bank_slot> bank;
    wave_set ws = {};
    if (m == "wave") {
        std::vector<uint32_t> w = words(wavef);
        for (uint32_t v : w) {
            for (int s : {static_cast<int>((v >> 12) & 0xfff), static_cast<int>(v & 0xfff)})
                table.push_back(static_cast<int16_t>(s >= 2048 ? s - 4096 : s));
        }
        ws.kind = WS_WAVE; ws.count = WAVE_SLOTS; ws.wave = table.data(); ws.octave = 0;
    } else {
        std::vector<uint32_t> w = words(bankf);
        bank.resize(w.size() / BANK_WORDS);
        for (size_t k = 0; k < bank.size(); ++k)
            for (int i = 0; i < BANK_WORDS; ++i) {
                uint32_t v = w[k * BANK_WORDS + i];
                bank[k].pt[i] = static_cast<int16_t>((v >> 8) & 0xffff);
                bank[k].fade[i] = static_cast<uint8_t>(v & 0xff);
            }
        ws.kind = WS_BANK; ws.count = BANK_SLOTS; ws.bank = bank.data();
    }
    static uint8_t state[1 << 14] __attribute__((aligned(16)));
    const mdkit_voice& v = vo->p.v;
    v.init(state);
    vo->set_waves(state, &ws);
    vo->set_tempo(state, 1200);
    vo->p.set_pitch(state, static_cast<int32_t>((note - 60) * 65536 / 12.0 + (note >= 60 ? 0.5 : -0.5)));
    // The harness's slots, blanks included, to our controls.
    auto idx = [&](int slot) { return m == "wave" ? (slot == 6 ? -1 : slot > 6 ? 6 : slot)
                                    : m == "dens" ? (slot == 4 ? -1 : slot > 4 ? slot - 1 : slot) : slot; };
    for (int i = 0; i < 8; ++i)
        if (idx(i) >= 0) v.set_control(state, idx(i), p[i]);
    // The Monomachine smooths each parameter per block, w = (p * 65536 + 3 w) / 4, and its wave pickers read
    // the smoothed word: a knob moved up passes through the slots between and settles just under its target.
    // Ours takes plain values, so the driver does the smoothing for the pickers (the first harness
    // case that crosses slots, ddrw-xfade-t20, depends on it).
    const int picker[3] = {m == "ddrw" ? 0 : m == "dens" ? 3 : 0, m == "ddrw" ? 2 : -1, -1};
    long smooth[8], target[8];
    for (int i = 0; i < 8; ++i) smooth[i] = target[i] = static_cast<long>(p[i]) << 16;
    std::vector<float> out(16);
    for (int b = 0; b < blocks; ++b) {
        for (const Ev& e : ev) {
            if (e.block != b) continue;
            if (e.param < 0) v.trigger(state);
            else {
                target[e.param] = static_cast<long>(e.value) << 16;
                bool pick = false;
                for (int k : picker) pick |= k == e.param;
                if (!pick && idx(e.param) >= 0) v.set_control(state, idx(e.param), e.value);
            }
        }
        for (int k : picker) {
            if (k < 0) continue;
            smooth[k] = (target[k] + 3 * smooth[k]) / 4;
            if (idx(k) >= 0) v.set_control(state, idx(k), static_cast<unsigned>(smooth[k] >> 16));
        }
        v.render(state, out.data(), 16);
        std::fwrite(out.data(), 4, 16, stdout);
    }
    return 0;
}
