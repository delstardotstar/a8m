"""usage: abpost.py RUNDIR OUTDIR OLD NEW: turns each kit's renders into WAVs, A/B files and checks.

Per kit (abkits.py): the mix port (mix.raw, s32le L/R at 4 x 48 kHz, reduced to the firmware's own 48 kHz samples)
becomes <name>-OLD.wav, <name>-NEW.wav and <name>-ab.wav (bars 1-2 old, 1-2 new, 3-4 old, 3-4 new, 50 ms of silence
between); a kit that is new only (DP) gives <name>.wav. A kit with stems also gives <name>-<machine>-ab.wav from the
channel jacks (outs.raw: McASP0, per 48 kHz frame the 4 serializers of TDM slot 0 = channels 1 3 5 7, then of slot 1
= 2 4 6 8; jacks are not inverted as the mix port is). Prints, per render, peak, DC, clipping, stereo difference and
the firmware's glitch counters, and for the control kit and the probe their pass/fail checks."""
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import abkits

FS = 48000
BAR = int(abkits.BAR * FS)
M1 = 4
FULL = 8388607
DC_LIMIT = 0.01
CLIP = 0.999
SPECTROGRAMS = ('control', 'trx')


def decimate(raw):
    """The firmware interpolates each 48 kHz sample linearly up to the port's rate, ending each group of M1 words
    on the sample: those words are the 48 kHz stream. The group boundary is where the slope changes."""
    a = raw.astype(np.int64)
    dd = np.abs(a[2:] - 2 * a[1:-1] + a[:-2]).sum(axis=1)
    score = [dd[(r - 1) % M1::M1].sum() for r in range(M1)]
    r = int(np.argmax(score)) if max(score) else M1 - 1
    return raw[r::M1]


def mix24(raw):
    return (-(decimate(raw).astype(np.int64)) >> 8).astype(np.int32)


def jacks(raw, channels):
    cols = [(c - 1) % 2 * 4 + (c - 1) // 2 for c in channels]
    return (raw.reshape(-1, 8)[:, cols].astype(np.int64) >> 8).astype(np.int32)


def write(path, a):
    a = a if a.ndim == 2 else a[:, None]
    n = a.shape[1]
    raw = a.astype('<i4').tobytes()
    out = bytearray(len(raw) // 4 * 3)
    out[0::3], out[1::3], out[2::3] = raw[0::4], raw[1::4], raw[2::4]
    hdr = (b'RIFF' + struct.pack('<I', 36 + len(out)) + b'WAVEfmt ' +
           struct.pack('<IHHIIHH', 16, 1, n, FS, FS * 3 * n, 3 * n, 24) + b'data' + struct.pack('<I', len(out)))
    open(path, 'wb').write(hdr + out)


def alternate(old, new):
    """Bars 1-2 of the old render, bars 1-2 of the new, bars 3-4 of the old, bars 3-4 of the new."""
    fade = int(0.005 * FS)
    ramp = np.linspace(0, 1, fade)[:, None]
    gap = np.zeros((int(0.05 * FS), old.shape[1]), np.int32)
    parts = []
    for i in range(4):
        at = i // 2 * 2 * BAR
        a = (old if i % 2 == 0 else new)[at:at + 2 * BAR].copy()
        a[:fade] = (a[:fade] * ramp).astype(np.int32)
        a[-fade:] = (a[-fade:] * ramp[::-1]).astype(np.int32)
        parts.append(a)
        if i < 3:
            parts.append(gap)
    return np.concatenate(parts)


def bands(a):
    """Average power in third-octave bands from 100 Hz to 12.5 kHz over the whole render, in dB."""
    n = 8192
    win = np.hanning(n)
    frames = [a[i:i + n] * win for i in range(0, len(a) - n, n // 2)]
    spec = np.mean([np.abs(np.fft.rfft(x)) ** 2 for x in frames], axis=0)
    f = np.fft.rfftfreq(n, 1 / FS)
    edges = 100 * 2 ** (np.arange(0, 22) / 3)
    return np.array([10 * np.log10(spec[(f >= lo) & (f < hi)].sum() + 1e-9) for lo, hi in zip(edges[:-1], edges[1:])])


def match(a, b):
    """Third-octave band levels and 100 ms RMS envelopes of two renders (mono), differences in dB.
    Waveforms are not compared sample by sample: a gate lands on a different sample each run, so
    free-running oscillators start at different phases."""
    w = FS // 10
    ea = np.array([np.sqrt(np.mean(a[i:i + w] ** 2)) for i in range(0, len(a) - w, w)])
    eb = np.array([np.sqrt(np.mean(b[i:i + w] ** 2)) for i in range(0, len(b) - w, w)])
    env = 20 * np.log10((eb + 1) / (ea + 1))
    band = bands(b) - bands(a)
    return np.max(np.abs(band)), np.median(np.abs(env)), np.max(np.abs(env))


def health(path):
    """The glitch counters that moved during the render, and the worst figures; whether any moved."""
    if not os.path.exists(path):
        return 'no stats', False
    st = {k: (int(a), int(b)) for k, a, b in (line.split() for line in open(path))}
    moved = [f'{k} +{b - a}' for k, (a, b) in st.items()
             if k in ('repeats', 'underruns', 'missed', 'in_late', 'in_lost', 'm1_restarts', 'overloads', 'stolen') and b != a]
    return ((', '.join(moved) or 'no glitches') + f'; render_us_max {st["render_us_max"][1]}, '
            f'late_max {st["late_max"][1]} of 32'), bool(moved)


def tone(x, f, span=0.03):
    """Level (dB re full scale) and frequency (parabolic interpolation) of the strongest bin within span of f in the
    Hann-windowed segment (at most 2^16 samples), zero-padded to 2^17."""
    n = 1 << 17
    x = x[:1 << 16].astype(float) / FULL
    m = len(x)
    mag = np.abs(np.fft.rfft(x * np.hanning(m), n)) / (m / 4)
    k = np.fft.rfftfreq(n, 1 / FS)
    sel = np.where((k > f * (1 - span)) & (k < f * (1 + span)))[0]
    i = sel[np.argmax(mag[sel])]
    a, b, c = np.log(mag[i - 1] + 1e-12), np.log(mag[i] + 1e-12), np.log(mag[i + 1] + 1e-12)
    d = 0.5 * (a - c) / (a - 2 * b + c) if a - 2 * b + c else 0.0
    return 20 * np.log10(mag[i] + 1e-12), (i + d) * FS / n


def hz(v):
    return 261.6256 * 2 ** v


def cents(f, ref):
    return 1200 * np.log2(f / ref)


def probe_check(mix, outs):
    """The known tones (kit 15): every sine within 5 cents of its CV's pitch (a semitone staircase within 25), the hard
    left one only in the left, the hard right one only in the right, and each channel on its own jack with the
    unused jacks silent."""
    cut = lambda x, t0, t1: x[int(t0 * FS):int(t1 * FS)]
    stair = [(0.25 * i + 0.08, 0.25 * i + 0.29, 1.5 + i * abkits.R) for i in range(8)]
    bad = []
    for what, x, tones in (('mix L', mix[:, 0], [(1, 0.0), (3, -2.0)]), ('mix R', mix[:, 1], [(2, 0.5), (3, -2.0)])):
        for ch, v in tones:
            lv, f = tone(cut(x, 0.3, 1.7), hz(v))
            if abs(cents(f, hz(v))) > 5 or lv < -40:
                bad.append(f'{what}: channel {ch} {f:.2f} Hz ({cents(f, hz(v)):+.1f} cents), {lv:.1f} dB')
        for t0, t1, v in stair:
            lv, f = tone(cut(x, t0, t1), hz(v), 0.02)
            if abs(cents(f, hz(v))) > 25 or lv < -50:
                bad.append(f'{what}: staircase at {t0:.2f} s {f:.1f} Hz vs {hz(v):.1f}')
    for name, a, b, v in (('left tone in right', mix[:, 0], mix[:, 1], 0.0), ('right tone in left', mix[:, 1], mix[:, 0], 0.5)):
        la, _ = tone(cut(a, 0.3, 1.7), hz(v))
        lb, _ = tone(cut(b, 0.3, 1.7), hz(v))
        if la - lb < 40:
            bad.append(f'{name}: only {la - lb:.1f} dB down')
    jack = {c: outs[:, c - 1] for c in range(1, 9)}
    for ch, v, t in ((1, 0.0, 0.0), (1, 1.0, 2.0), (2, 0.5, 0.0), (3, -2.0, 0.0)):
        lv, f = tone(cut(jack[ch], t + 0.3, t + 1.7), hz(v))
        if abs(cents(f, hz(v))) > 5 or lv < -20:
            bad.append(f'jack {ch}: {f:.2f} Hz ({cents(f, hz(v)):+.1f} cents), {lv:.1f} dB at {t} s')
        for other in (1, 2, 3):
            if other != ch:
                lo, _ = tone(cut(jack[other], t + 0.3, t + 1.7), hz(v), 0.01)
                if lv - lo < 40:
                    bad.append(f'jack {ch}: tone also on jack {other} ({lv - lo:.1f} dB down)')
    for t0, t1, v in stair:
        lv, f = tone(cut(jack[7], t0, t1), hz(v), 0.02)
        if abs(cents(f, hz(v))) > 25 or lv < -20:
            bad.append(f'jack 7: staircase at {t0:.2f} s {f:.1f} Hz vs {hz(v):.1f}')
    for c in (4, 5, 6, 8):
        if np.abs(jack[c]).max() / FULL > 0.002:
            bad.append(f'jack {c} not silent: {np.abs(jack[c]).max() / FULL:.4f}')
    return bad


def spectrogram(path, a, title):
    try:
        import matplotlib
        matplotlib.use('Agg')
        import matplotlib.pyplot as plt
    except ImportError:
        print(f'  no matplotlib: {path} not written')
        return
    fig, ax = plt.subplots(figsize=(14, 5))
    ax.specgram(a.astype(float).mean(1) / FULL, NFFT=2048, Fs=FS, noverlap=1536, cmap='magma', vmin=-130, vmax=-30)
    ax.set_ylim(0, 16000)
    ax.set_xlabel('s: old, new, old, new (2 bars each)')
    ax.set_ylabel('Hz')
    ax.set_title(title)
    fig.tight_layout()
    fig.savefig(path, dpi=90)
    plt.close(fig)


def report(label, a, run, clip_ok):
    """clip_ok: this render may reach full scale (the release's, whose clipping is what a fix is about; the probe)."""
    x = a.astype(float) / FULL
    peak, dc = np.abs(x).max(), x.mean(0)
    h, glitched = health(f'{run}/stats.txt')
    flags = [f for f, on in (('DC', np.abs(dc).max() > DC_LIMIT), ('CLIP', peak >= CLIP and not clip_ok),
                             ('GLITCH', glitched)) if on]
    if peak >= CLIP and clip_ok:
        h += '; reaches full scale'

    print(f'  {label}: peak {peak:.3f} FS, DC {np.round(dc, 4)}, L-R rms {np.sqrt(np.mean((x[:, 0] - x[:, 1]) ** 2)):.4f}, '
          f'{h}' + (f'  ** {" ".join(flags)}' if flags else ''))
    return bool(flags)


def main():
    run, out, old, new = sys.argv[1:5]
    flagged = []
    for kit in abkits.KITS:
        name = kit.name
        labels = (new,) if kit.new_only else (old, new)
        dirs = {v: f'{run}/kit{kit.slot}-{v}' for v in labels}
        if not all(os.path.exists(f'{d}/mix.raw') for d in dirs.values()):
            if any(os.path.isdir(d) for d in dirs.values()):
                print(f'{name}: render missing')
                flagged.append(f'{name} missing')
            continue
        mix = {v: mix24(np.fromfile(f'{d}/mix.raw', dtype='<i4').reshape(-1, 2)) for v, d in dirs.items()}
        print(f'{name}:')
        if kit.new_only:
            write(f'{out}/{name}.wav', mix[new])
            if report(new, mix[new], dirs[new], False):
                flagged.append(name)
            continue
        for v in labels:
            write(f'{out}/{name}-{v}.wav', mix[v])
            if report(v, mix[v], dirs[v], kit.kind == 'probe' or v == old):
                flagged.append(f'{name} {v}')
        if kit.kind == 'synth':
            for v in labels:
                print(f'  {v}: peak of bars 1-4 (bars 3-4 are the section with the feature on) ' +
                      ' '.join(f'{np.abs(mix[v][b * BAR:(b + 1) * BAR]).max() / FULL:.3f}' for b in range(4)))
        if kit.kind == 'probe':
            for v in labels:
                outs = jacks(np.fromfile(f'{dirs[v]}/outs.raw', dtype='<i4'), range(1, 9))
                bad = probe_check(mix[v], outs)
                print(f'  probe {v}: ' + ('PASS (pitch, pan, jack mapping)' if not bad else 'FAIL'))
                for b in bad:
                    print('    ' + b)
                if bad:
                    flagged.append(f'probe {v}')
            continue
        n = min(len(mix[old]), len(mix[new]), 8 * BAR)
        ab = alternate(mix[old][:n], mix[new][:n])
        write(f'{out}/{name}-ab.wav', ab)
        mb, em, ex = match(mix[old][:n, 0].astype(float), mix[new][:n, 0].astype(float))
        print(f'  old vs new, left: third-octave bands differ by at most {mb:.1f} dB; 100 ms RMS envelope by {em:.1f} dB '
              f'median, {ex:.1f} dB at most')
        if kit.kind == 'control':
            ok = mb < 1.0 and em < 0.5
            print(f'  control {"PASS" if ok else "FAIL"} (bands within 1.0 dB, median envelope within 0.5 dB)')
            if not ok:
                flagged.append('control')
        if name in SPECTROGRAMS:
            spectrogram(f'{out}/{name}-ab-spectrogram.png', ab, f'{name}-ab: {old}, {new}, {old}, {new}')
        if kit.stems:
            raw = {v: np.fromfile(f'{dirs[v]}/outs.raw', dtype='<i4') for v in labels}
            for stem, channels in kit.stems:
                s = {v: jacks(raw[v], channels) for v in labels}
                m = min(len(s[old]), len(s[new]), 8 * BAR)
                write(f'{out}/{name}-{stem}-ab.wav', alternate(s[old][:m], s[new][:m]))
                dc = {v: np.abs(s[v][:m].astype(float).mean(0)).max() / FULL for v in labels}
                pk = {v: np.abs(s[v][:m]).max() / FULL for v in labels}
                sb = match(s[old][:m, 0].astype(float), s[new][:m, 0].astype(float))
                bad = [t for t, on in (('DC', dc[new] > DC_LIMIT), ('CLIP', pk[new] >= CLIP)) if on]
                print(f'  stem {name}-{stem} (channel {"+".join(map(str, channels))}): peak old {pk[old]:.3f} new {pk[new]:.3f} '
                      f'FS, DC old {dc[old]:.4f} new {dc[new]:.4f}, old vs new bands {sb[0]:.1f} dB, envelope {sb[1]:.1f} dB median' +
                      ('  (old reaches full scale)' if pk[old] >= CLIP else '') + (f'  ** {" ".join(bad)}' if bad else ''))
                if bad:
                    flagged.append(f'stem {name}-{stem}')
    print('flagged: ' + (', '.join(flagged) if flagged else 'none'))


main()
