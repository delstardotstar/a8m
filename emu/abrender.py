"""Renders a machine kit (tools/mach.c, preset KIT) on one firmware image in the emulator.

usage: abrender.py KIT APP SD1_IMG OUTDIR      KIT = the preset slot (abkits.py)
Boots APP with SD1_IMG, waits for the audio to run, then plays the kit's sequence: gates through
gpio0 and CV A / CV B through mcspi0/1, scheduled on the mix output's frame count so every run
gets the same sequence to within a few frames. The mix port (McASP1) runs at M1 times the 48 kHz
frame rate with the firmware's linear interpolation between blocks' samples; the capture is reduced
to the firmware's own 48 kHz samples. Leaves, from the sequence start, OUTDIR/mix.raw (s32le L/R at M1 x 48 kHz; abpost.py reduces it),
OUTDIR/outs.raw (s32le, McASP0: per 48 kHz frame the 4 serializers of slot 0 (channels 1, 3, 5, 7) then of slot 1
(2, 4, 6, 8); with KEEP_OUTS=1 or a kit that has stems), OUTDIR/events.log
and OUTDIR/stats.txt (the firmware's audio_stats, when APP.elf is next to APP).
Runs on QEMU's instruction counter (A8_ICOUNT, default shift=3,sleep=off; empty = the host clock).
Needs A8_QEMU (a QEMU tree with the assimil8or machine built).
"""
import os
import subprocess
import sys
import time

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
from monitor import Monitor
import abkits
from abkits import BY_SLOT, FRAMES, STEP, bars

M1 = 4
BOOT = 4
TAIL = 2.5
GATE_PIN = (14, 15, 16, 12, 13, 22, 23, 26)
CAL_OFF, CAL_GAIN = -16384, -17920


def cv_where(ch, letter):
    i = 'ABC'.index(letter)
    return f'mcspi{(ch - 1) // 4}', i * 4 + (ch - 1) % 4


def cv_code(ch, letter, v):
    """The ADC code the firmware turns back into v volts with its default calibration (no cal.bin on the card)."""
    return round((v * 6553.6 / 4 * 32768 / CAL_GAIN - CAL_OFF) / 8)


def schedule(events, t0):
    """(frame, kind, channel, letter or None, value) sorted; CV 25 ms before a gate, gates as on/off."""
    ev = []
    lead = 0.025
    for ch, t, n, a, bv, moves in events:
        f = round(t0 + t * FRAMES)
        if a is not None:
            ev.append((f - round(lead * FRAMES), 0, 'cv', ch, 'A', a))
        ev.append((f - round(lead * FRAMES), 0, 'cv', ch, 'B', bv))
        ev.append((f, 1, 'gate', ch, None, 1))
        ev.append((f + round(n * FRAMES), 2, 'gate', ch, None, 0))
        for mt, ma, mb in moves:
            mf = round(t0 + mt * FRAMES)
            ev.append((mf, 0, 'cv', ch, 'A', ma))
            ev.append((mf, 0, 'cv', ch, 'B', mb))
    ev.sort(key=lambda x: (x[0], x[1]))
    return ev


AUDIO = ('late_max', 'repeats', 'underruns', 'missed', 'isr_us_max', 'in_late', 'in_lost', 'm1_blocks',
         'm1_xstat', 'm1_rstat', 'm1_gblctl', 'm1_restarts', 'm1_restart_fail')
ENGINE = {13: 'render_us_max', 15: 'overloads'}
COUNTERS = ('repeats', 'underruns', 'missed', 'in_late', 'in_lost', 'm1_restarts', 'overloads', 'stolen')


def read_words(m, addr, n):
    out = m.cmd(f'xp /{n}wx 0x{addr}').decode(errors='ignore')
    return [int(w, 16) for line in out.splitlines() if ':' in line for w in line.split(':', 1)[1].split()]


def read_stats(m, syms):
    """audio_stats and the engine's overload counters (fw/src/audio.h, engine.h), by symbol address."""
    st = dict(zip(AUDIO, read_words(m, syms['audio_stats'], len(AUDIO))))
    en = read_words(m, syms['engine_status'], 17)
    st.update({name: en[i] for i, name in ENGINE.items()})
    if 'stolen' in syms:
        st['stolen'] = en[16]
    return st


def main():
    n, app, sd1, out = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
    kit = BY_SLOT[n]
    abkits.fixed_bars = kit.bars
    os.makedirs(out, exist_ok=True)
    scale = float(os.environ.get('A8_TIMESCALE', '16'))
    blob = bytearray(open(app, 'rb').read()[8:])
    blob[52:56] = b'\1\0\0\0'
    open(f'{out}/app.bin', 'wb').write(blob)
    sock = min(f'{out}/mon.sock', os.path.relpath(f'{out}/mon.sock'), key=len)
    if os.path.exists(sock):
        os.unlink(sock)
    env = dict(os.environ, A8_AUDIO_DIR=out, A8_TIMESCALE=str(scale), A8_WDT='0')
    qemu = os.path.join(os.environ['A8_QEMU'], 'build', 'qemu-system-arm')
    clock = os.environ.get('A8_ICOUNT', 'shift=3,sleep=off')
    icount = ['-icount', clock] if clock else []
    p = subprocess.Popen([qemu, '-M', 'assimil8or', '-display', 'none', *icount, '-monitor', f'unix:{sock},server,nowait',
                          '-serial', f'file:{out}/uart0.log',
                          '-device', f'loader,file={out}/app.bin,addr=0x80000000,force-raw=on',
                          '-device', 'loader,addr=0x80000000,cpu-num=0',
                          '-drive', f'if=sd,index=1,format=raw,file={sd1}'], env=env, stderr=subprocess.DEVNULL)
    glitch = []
    log = open(f'{out}/events.log', 'w')
    mix = f'{out}/mcasp1.raw'
    try:
        m = Monitor(sock)

        def frames():
            try:
                return os.path.getsize(mix) // (8 * M1)
            except OSError:
                return 0

        while frames() < (BOOT - 1) * FRAMES:
            time.sleep(0.5)
        r = m.cmd('qom-get /machine/gpio0 in').decode(errors='ignore')
        cur = int([w for w in r.split() if w.isdigit()][-1])
        idle = cur
        t0 = BOOT * FRAMES
        for ch in range(1, 9):
            for letter in 'AB':
                dev, c = cv_where(ch, letter)
                m.cmd(f'qom-set /machine/{dev} ch{c} {cv_code(ch, letter, 0.0)}')
        stats = f'{app}.stats'
        syms = dict(l.split() for l in open(stats)) if os.path.exists(stats) else None
        first = read_stats(m, syms) if syms else None
        end = t0 + round((bars() * 16 * STEP + TAIL) * FRAMES)
        for f, _, kind, ch, letter, v in schedule(kit.build(), t0):
            while frames() < f:
                time.sleep(0.001)
            if kind == 'cv':
                dev, c = cv_where(ch, letter)
                m.cmd(f'qom-set /machine/{dev} ch{c} {cv_code(ch, letter, v)}')
            else:
                bit = 1 << GATE_PIN[ch - 1]
                cur = cur & ~bit if v else cur | bit
                m.cmd(f'qom-set /machine/gpio0 in {cur}')
            print(f, frames(), kind, ch, letter, v, file=log, flush=True)
        while frames() < end:
            time.sleep(0.05)
        m.cmd(f'qom-set /machine/gpio0 in {idle}')
        if syms:
            last = read_stats(m, syms)
            with open(f'{out}/stats.txt', 'w') as f:
                for k in first:
                    print(f'{k} {first[k]} {last[k]}', file=f)
            glitch = [k for k in COUNTERS if k in first and last[k] != first[k]]
    finally:
        p.terminate()
        p.wait()
    keep = (end - t0) * M1 * 8
    data = open(mix, 'rb').read()
    open(f'{out}/mix.raw', 'wb').write(data[t0 * M1 * 8:t0 * M1 * 8 + keep])
    if os.environ.get('KEEP_OUTS') or kit.stems or kit.kind == 'probe':
        data = open(f'{out}/mcasp0.raw', 'rb').read()
        open(f'{out}/outs.raw', 'wb').write(data[t0 * 32:end * 32])
    os.unlink(f'{out}/mcasp0.raw')
    os.unlink(mix)
    print(f'kit {n} {os.path.basename(app)}: t0 {t0} frames, {end - t0} kept')
    if glitch:
        print('glitches:', ' '.join(f'{k} +{last[k] - first[k]}' for k in glitch))


main()
