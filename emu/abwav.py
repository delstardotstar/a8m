"""usage: abwav.py OUTDIR: writes the control kit's samples (Kick, Snare, Hat, Click, Bass, Pluck .wav; 16-bit mono
48 kHz, generated here, nothing third-party). Bass is C2 and Pluck C4: the kit plays them at 0 V, so CV A is
semitones above their own pitch."""
import struct
import sys

import numpy as np

FS = 48000
rng = np.random.default_rng(8)


def t(sec):
    return np.arange(int(sec * FS)) / FS


def write(path, x):
    pcm = (np.clip(x, -1, 1) * 30000).astype('<i2').tobytes()
    hdr = (b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ' +
           struct.pack('<IHHIIHH', 16, 1, 1, FS, FS * 2, 2, 16) + b'data' + struct.pack('<I', len(pcm)))
    open(path, 'wb').write(hdr + pcm)


def noise(n, hz):
    """White noise through a one-pole high-pass at hz."""
    a = np.exp(-2 * np.pi * hz / FS)
    x = rng.uniform(-1, 1, n)
    y = np.zeros(n)
    for i in range(1, n):
        y[i] = a * (y[i - 1] + x[i] - x[i - 1])
    return y


def kick():
    s = t(0.45)
    f = 45 + 110 * np.exp(-s * 28)
    return np.sin(2 * np.pi * np.cumsum(f) / FS) * np.exp(-s * 9) + 0.4 * np.exp(-s * 400) * rng.uniform(-1, 1, len(s))


def snare():
    s = t(0.3)
    return 0.55 * np.sin(2 * np.pi * 190 * s) * np.exp(-s * 25) + 0.7 * noise(len(s), 1200) * np.exp(-s * 18)


def hat():
    s = t(0.09)
    return 0.8 * noise(len(s), 6000) * np.exp(-s * 55)


def click():
    s = t(0.05)
    return 0.8 * np.sin(2 * np.pi * 1700 * s) * np.exp(-s * 90) + 0.2 * rng.uniform(-1, 1, len(s)) * np.exp(-s * 200)


def pluck(hz, sec, decay):
    s = t(sec)
    x = sum(np.sin(2 * np.pi * hz * k * s) / k * np.exp(-s * decay * (1 + 0.4 * k)) for k in range(1, 9))
    return 0.6 * x / np.abs(x).max()


def main():
    out = sys.argv[1]
    for name, x in (('Kick', kick()), ('Snare', snare()), ('Hat', hat()), ('Click', click()),
                    ('Bass', pluck(65.406, 0.7, 4.5)), ('Pluck', pluck(261.626, 0.4, 7))):
        write(f'{out}/{name}.wav', x)


main()
