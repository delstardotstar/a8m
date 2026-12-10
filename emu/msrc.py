"""SID-6581's MSRC channel choice on the emulator: builds fw with PROFILE_MSRC (see
fw/src/main.c), runs it and reads channel 2's output from the UART. Channel 2
rings the triangle of its modulator, which must sit at the chosen channel's pitch
(a GND-SIN that moves up 7 semitones at frame 22400; the line measure reads about
0.09 cent flat throughout, so the absolute bound is 0.15 and the step's is 0.1): CH1, CH3 and CH8 (silent
channels' pitch is still read when they are pitched machines). CH2 (its own
channel), a sampler's channel and OWN must give the same, bit-identical output:
the modulator from MFRQ. Zones (MSRC_ZONE): the SID and channel 1's GND-SIN sit
in zone 2 behind a detuned zone 1; CH1 must still read the sounding zone 2, and
CH2 (the zone's own channel) must equal OWN.

usage: uv run python -I emu/msrc.py   (from a short path, as emu/voicecost.py)
"""
import os
import subprocess
import sys
import tempfile
import time

import numpy as np

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fw = os.path.join(root, 'fw')
qemu = os.path.join(root, 'ref/qemu/build/qemu-system-arm')


def run(ctl, src, s0, zone=False):
    build = f'build-msrc-{ctl}-{src}' + ('-z' if zone else '')
    extra = f'-DPROFILE_MSRC -DMSRC_CTL={ctl} -DMSRC_SRC={src} -DMSRC_S0={s0}' + (' -DMSRC_ZONE' if zone else '')
    subprocess.run(['make', '-s', '-C', fw, f'BUILD={build}', 'PROFILE_VOICE=35', f'EXTRA={extra}', '-j4'],
                   check=True, capture_output=True)
    work = tempfile.mkdtemp(dir=os.path.join(root, 'tmp'))
    with open(os.path.join(fw, build, 'app'), 'rb') as f:
        data = bytearray(f.read()[8:])
    data[0x34:0x38] = (1).to_bytes(4, 'little')
    app = os.path.join(work, 'app.bin')
    open(app, 'wb').write(data)
    uart = os.path.join(work, 'uart.log')
    p = subprocess.Popen([qemu, '-M', 'assimil8or', '-display', 'none', '-serial', f'file:{uart}',
                          '-device', f'loader,file={app},addr=0x80000000,force-raw=on',
                          '-device', 'loader,addr=0x80000000,cpu-num=0'],
                         env=dict(os.environ, A8_TIMESCALE='1'), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(1200):
            time.sleep(0.5)
            if os.path.exists(uart) and b'DONE' in open(uart, 'rb').read():
                break
        else:
            raise RuntimeError('no DONE')
    finally:
        p.kill()
    body = open(uart).read().split('MSRC0', 1)[1].split('WORST', 1)[0]
    return np.array([int(h, 16) - (1 << 32) * (int(h, 16) >> 31) for h in body.split()], float)


def line(x, lo, hi, rate=48000):
    """The strongest line between lo and hi Hz (Hann window, parabolic peak)."""
    n = len(x)
    pad = 1 << (int(np.log2(n)) + 5)
    s = np.abs(np.fft.rfft((x - x.mean()) * np.hanning(n), pad))
    f = np.arange(len(s)) * rate / pad
    k = np.flatnonzero((f > lo) & (f < hi))
    i = k[np.argmax(s[k])]
    a, b, c = np.log(s[i - 1:i + 2])
    return (i + 0.5 * (a - c) / (a - 2 * b + c)) * rate / pad


def chctl(k):
    return 64 + 8 * (k - 1) + 4


def main():
    ok = True
    for name, ctl, src, s0, zone in (('CH1', chctl(1), 0, -1200, False), ('CH3', chctl(3), 2, -600, False),
                                     ('CH8', chctl(8), 7, 300, False), ('zones CH1', chctl(1), 0, -1200, True)):
        x = run(ctl, src, s0, zone)
        got = []
        for seg, lo, hi, c in (('start', 4800, 22400, s0), ('moved', 22400 + 960, 48000, s0 + 700)):
            want = 261.6256 * 2 ** (c / 1200)
            got.append(line(x[lo:hi], want * 0.97, want * 1.03))
            cents = 1200 * np.log2(got[-1] / want)
            ok &= abs(cents) <= 0.15
            print(f'{name} {seg}: modulator {got[-1]:8.3f} Hz, want {want:8.3f} ({cents:+.3f} cents)')
        step = 1200 * np.log2(got[1] / got[0]) - 700
        ok &= abs(step) <= 0.1
        print(f'{name}: the 7 semitone step is off by {step:+.3f} cents')
    own = run(0, -1, 0)
    for name, ctl in (('CH2 (own channel)', chctl(2)), ('CH4 (a sampler)', chctl(4))):
        same = np.array_equal(run(ctl, -1, 0), own)
        ok &= same
        print(f'{name}: {"same as OWN" if same else "DIFFERS from OWN"}')
    same = np.array_equal(run(chctl(2), -1, 0, True), run(0, -1, 0, True))
    ok &= same
    print(f'zones CH2 (own channel): {"same as OWN" if same else "DIFFERS from OWN"}')
    print('PASS' if ok else 'FAIL')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
