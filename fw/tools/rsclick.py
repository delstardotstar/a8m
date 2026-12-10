"""Writes fw/mdkit/src/trx/rs/mdkit_trx_rs_click.h: TRX-RS's 768-sample strike
click, 24-bit words (full scale 8388608). A pitched series on 480.4 Hz
(harmonics to 4 kHz, noise above) plus a shaped inharmonic floor, each with a
per-frame level refined a few rounds against our own measurement
(fw/mdkit/LOCAL_CHANGES, "Behaviour changes"). No recorded data: the
targets are statistics only.

usage: uv run --with numpy python -I fw/tools/rsclick.py [--report] [--seed N]
"""
import os
import sys

import numpy as np

N, P, NF, RATE = 768, 92, 8, 44100.0
F0 = RATE / 91.8
SEED = 1
RMS_DB = -11.4
GROUPS = [(1, 1), (2, 2), (3, 3), (4, 5), (6, 8), (9, 12), (13, 17), (18, 25), (26, 35), (36, 46)]
GRID_DB = [
    [-16.9, -14.8, -14.4, -13.5, -14.0, -17.2, -22.1, -26.7],
    [-20.6, -14.1, -15.0, -17.4, -18.3, -23.5, -32.0, -37.7],
    [-12.7, -14.7, -19.0, -35.8, -29.2, -37.6, -48.8, -51.3],
    [-13.7, -14.2, -17.8, -20.5, -29.7, -44.8, -49.5, -53.0],
    [-18.4, -16.3, -17.6, -28.2, -38.0, -47.3, -52.8, -47.7],
    [-22.9, -20.9, -27.0, -30.2, -47.0, -48.8, -45.3, -47.9],
    [-27.6, -29.9, -28.9, -37.7, -51.6, -49.4, -47.3, -54.9],
    [-33.8, -34.6, -35.9, -41.9, -52.8, -48.9, -47.7, -50.4],
    [-41.9, -42.4, -40.0, -46.1, -55.7, -51.2, -48.4, -52.7],
    [-41.3, -49.7, -41.8, -53.0, -58.5, -53.1, -49.7, -56.1],
]
CENTRES = [157, 198, 250, 315, 397, 500, 630, 794, 1000, 1260, 1587, 2000, 2520, 3175, 4000, 5040, 6350, 8000, 10079, 12699, 16000, 20159]
BANDS_DB = [-44.5, -41.7, -36.2, -31.7, -16.6, -5.2, -18.9, -18.7, -7.1, -11.7, -11.1, -8.9, -11.8, -12.7, -14.1, -20.3, -23.1, -26.2, -29.7, -33.0, -36.2, -40.8]
FLOOR_HZ = [120, 240, 721, 1201, 1681, 2162, 2642, 3123, 3603, 4083]
FLOOR_DB = [-48.2, -37.1, -21.6, -16.8, -25.1, -16.3, -18.5, -24.8, -21.7, -19.2]
FLOOR_ENV_DB = [0, 0, -2, -6, -14, -20, -24, -24]
WINDOWS_DB = [-8.6, -8.0, -7.4, -8.2, -10.4, -11.7, -14.1, -14.9, -24.5, -27.4, -24.7, -29.8]
GRID_TWEAK_DB = [0, 0, 0, 0, 0, -3, -3, 0]
HARMONIC_TOP = 8
FADE = 32

NFFT = 8192
freqs = np.fft.rfftfreq(NFFT, 1 / RATE)
edges = [(c * 2 ** (-1 / 6), c * 2 ** (1 / 6)) for c in CENTRES]


def band_db(x):
    p = np.abs(np.fft.rfft(x, NFFT)) ** 2
    return np.array([10 * np.log10(p[(freqs >= lo) & (freqs < hi)].sum() / p.sum() + 1e-30) for lo, hi in edges])


def window_db(x):
    return np.array([10 * np.log10(np.mean(x[i:i + 64] ** 2) + 1e-30) for i in range(0, N, 64)])


def grid_db(x):
    out = np.zeros((len(GROUPS), NF))
    for j in range(NF):
        X = np.fft.rfft(x[P * j:P * j + P])
        m = np.abs(X) ** 2 * 2 / P ** 2
        m[0] = 0
        m[P // 2] /= 2
        for g, (a, b) in enumerate(GROUPS):
            out[g, j] = 10 * np.log10(m[a:b + 1].sum() + 1e-30)
    return out


def floor_db(x):
    n = 32768
    p = np.abs(np.fft.rfft(x, n)) ** 2
    f = np.fft.rfftfreq(n, 1 / RATE)
    out = []
    for hz in FLOOR_HZ:
        k = round(hz / (F0 / 2))
        c = k * F0 / 2
        m = (f >= c - 60) & (f <= c + 60)
        out.append(10 * np.log10(p[m].mean() * (c * (2 ** (1 / 6) - 2 ** (-1 / 6))) / (n / RATE) / p.sum() * 1.0 + 1e-30))
    return np.array(out)


def bandpass(white, lo, hi):
    f = np.fft.rfftfreq(N, 1 / RATE)
    m = ((f >= lo) & (f < hi)).astype(float)
    return np.fft.irfft(np.fft.rfft(white) * m, N)


def build(seed):
    rng = np.random.default_rng(seed)
    t = np.arange(N)
    sig = []
    for a, b in GROUPS:
        if b <= HARMONIC_TOP:
            s = sum(np.sin(2 * np.pi * k * F0 * t / RATE + rng.uniform(0, 2 * np.pi)) for k in range(a, b + 1))
        else:
            s = bandpass(rng.standard_normal(N), (a - 0.5) * F0, (b + 0.5) * F0)
        sig.append(s / np.sqrt(np.mean(s ** 2)))
    white = rng.standard_normal(N)
    f = np.fft.rfftfreq(N, 1 / RATE)
    lf = np.interp(np.log(np.maximum(f, 1.0)), np.log(FLOOR_HZ), FLOOR_DB)
    lf[f > 4200] = -90
    fl = np.fft.irfft(np.fft.rfft(white) * 10 ** (lf / 20), N)
    return sig, fl / np.sqrt(np.mean(fl ** 2))


def gain_curve(db):
    c = np.arange(NF) * P + P / 2
    return 10 ** (np.interp(np.arange(N), c, db) / 20)


def render(sig, fl, gdb, fdb, wdb):
    x = sum(s * gain_curve(g) for s, g in zip(sig, gdb))
    c = np.arange(len(wdb)) * 64 + 32
    x = x + fl * gain_curve(FLOOR_ENV_DB) * 10 ** (fdb / 20)
    x = x * 10 ** (np.interp(np.arange(N), c, wdb) / 20)
    x[N - FADE:] *= 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, FADE, endpoint=False))
    x[:3] *= np.array([0.0, 0.4, 0.8])
    return x


def generate(seed):
    sig, fl = build(seed)
    tgt = np.array(GRID_DB) + np.array(GRID_TWEAK_DB)
    tgt[8:, :2] += 3.0
    gdb = tgt + 3.0
    fdb = -30.0
    zero = np.zeros(12)
    for _ in range(40):
        x = render(sig, fl, gdb, fdb, zero)
        gdb += (tgt - grid_db(x)) * 0.6
        fdb += np.mean((np.array(FLOOR_DB) - floor_db(x))[2:]) * 0.3
    x = render(sig, fl, gdb, fdb, zero)
    return x * 10 ** (RMS_DB / 20) / np.sqrt(np.mean(x ** 2))


def report(x):
    print('bands', ' '.join('%.1f' % v for v in band_db(x) - np.array(BANDS_DB)))
    print('windows', ' '.join('%.1f' % v for v in window_db(x) - np.array(WINDOWS_DB)))
    g = grid_db(x) - np.array(GRID_DB)
    np.set_printoptions(linewidth=200, precision=1, suppress=True)
    print(g)
    print('grid max abs err (cells within 35 dB of top): %.1f' % np.abs(g[np.array(GRID_DB) > -50]).max())
    print('floor', ' '.join('%.1f' % v for v in floor_db(x) - np.array(FLOOR_DB)))
    print('peak %.3f rms %.2f dBFS mean %.4f' % (np.max(np.abs(x)), 10 * np.log10(np.mean(x ** 2)), x.mean()))
    ac = np.correlate(x, x, 'full')[N - 1:] / np.sum(x ** 2)
    print('ac92 %.2f ac184 %.2f ac276 %.2f peak lag %d' % (ac[92], ac[184], ac[276], 80 + int(np.argmax(ac[80:106]))))


if __name__ == '__main__':
    if '--seed' in sys.argv:
        SEED = int(sys.argv[sys.argv.index('--seed') + 1])
    x = generate(SEED)
    peak = np.max(np.abs(x))
    if peak > 1.0:
        x = np.clip(x, -1, 1)
    words = np.clip(np.round(x * 8388608), -8388608, 8388607).astype(int)
    if '--report' in sys.argv:
        report(words / 8388608.0)
    rows = [', '.join(str(v) for v in words[i:i + 8]) for i in range(0, N, 8)]
    here = os.path.dirname(os.path.abspath(__file__))
    open(os.path.join(here, '..', 'mdkit', 'src', 'trx', 'rs', 'mdkit_trx_rs_click.h'), 'w', encoding='utf-8').write(
        '/* Generated by tools/rsclick.py; do not edit. */\n'
        'static const int32_t trx_rs_click[%d] = {\n    %s,\n};\n' % (N, ',\n    '.join(rows)))
