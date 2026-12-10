"""The A/B kits: what plays on which channel (the presets are fw/tools/mach.c, slot = Kit.slot) and what each kit's
stems and checks are. Shared by abrender.py (the sequences) and abpost.py (names, stems, checks).

Pitch is CV A at 1 V/octave (0 V = C4); CV B is routed to the controls a kit's fixes need. Patterns are 16 steps a bar
at 120 BPM; the A/B file plays bars 1-2 and 3-4, so whatever a kit tests is in both pairs."""
import os

BPM = 120
STEP = 60 / BPM / 4
FRAMES = 48000
BAR = 16 * STEP
ACCENT = {'x': 0.0, 'a': 2.0, 'g': -2.0}
R = 1 / 12
ROOTS = (0, 5, 0, 7)


fixed_bars = None


def bars():
    return fixed_bars or int(os.environ.get('A8_BARS', '8'))


def hits(ch, rows, glen=0.4):
    """Drum rows: one 16-character string per bar (x hit, a accent +2 V on CV B, g ghost -2 V)."""
    out = []
    for b in range(bars()):
        for s, c in enumerate(rows[b % len(rows)]):
            if c in ACCENT:
                out.append((ch, (b * 16 + s) * STEP, glen * STEP, None, ACCENT[c], []))
    return out


def held(ch, rows):
    """Held voice: per bar [(step, length in steps, volts A, volts B, [(step, volts A, volts B)...])]."""
    out = []
    for b in range(bars()):
        for s, n, a, bv, moves in rows[b % len(rows)]:
            out.append((ch, (b * 16 + s) * STEP, n * STEP, a, bv,
                        [((b * 16 + ms) * STEP, ma, mb) for ms, ma, mb in moves]))
    return out


KICK = ['a.......x.......', 'x.......g.......', 'a.......x.......', 'x.......a.......']
SNARE = ['....x.......x...', '....a.......g...', '....g.......x...', '....x.......a...']
EIGHTHS = ['x.x.x.x.x.x.x.x.']
OFFBEAT = ['..x...x...x...x.', '..g...x...x...a.']
SIXT = ['xgxgxgxgxgxgxgxg', 'xgxgxgxaxgxgxgxg']
QUARTERS = ['x...x...x...x...', 'a...x...x...g...']
CYM = ['x...............', '................', 'a...............', '................']
PERC = ['.......x..a....g', '.......g..x....a', '..g....x..x..a..', '.......a..x....x']
COWBELL = ['..x.....x.....x.', '..x.......x.....', '..x.....x.......', '..x...x...x.....']
FILL = ['................', '............x.a.', '................', '.........x.x.xax']
CLICKS = ['.x...x...x...x..', '.x...x...x...g.a']


def line(base, rows, bv=None):
    """Notes in semitones above base: per bar [(step, length, semitones, [(step, CV B volts)...])]. Each gate ends a
    quarter step early so that a note starting on the next step finds the gate low. bv(bar, note) gives CV B at the
    note's start and replaces the moves."""
    out = []
    for i, bar in enumerate(rows):
        out.append([(s, n - 0.25, base + semi * R, bv(i, k) if bv else 0.0,
                     [] if bv else [(ms, base + semi * R, mb) for ms, mb in moves])
                    for k, (s, n, semi, moves) in enumerate(bar)])
    return out


def bass(base, bv=None):
    """C minor, Cm Fm Cm Gm: staccato roots with octave and fifth jumps; CV B moves inside some notes."""
    out = []
    for i, r in enumerate(ROOTS):
        if i % 2 == 0:
            out.append([(0, 3, r, []), (4, 3, r, [(5, 2.0)] if i == 0 else []), (8, 3, r + 7, []),
                        (12, 3, r + 10, [(13, -2.0)] if i == 2 else [])])
        else:
            out.append([(0, 3, r, []), (4, 2, r + 12, []), (6, 1, r + 12, []), (8, 3, r + 7, [(9, 2.0)]),
                        (12, 3, r + 3, [])])
    return line(base, out, bv)


def pad(base, bv=None):
    return line(base, [[(0, 15, r, [(8, -2.0)] if i == 3 else [])] for i, r in enumerate(ROOTS)], bv)


def arp(base, step=2, bv=None):
    tones = (0, 3, 7, 12, 7, 3, 7, 12)
    return line(base, [[(k * step, 1, r + tones[k % 8], []) for k in range(16 // step)] for r in ROOTS], bv)


def repeats(base, bv=None):
    """Eighths that repeat one pitch four times, then the fifth, octave and minor seventh."""
    return line(base, [[(0, 1, r, []), (2, 1, r, []), (4, 1, r, []), (6, 1, r, []), (8, 2, r + 7, []),
                        (10, 1, r + 7, []), (12, 1, r + 12, []), (14, 1, r + 10, [])] for r in ROOTS], bv)


LEAD = [[(0, 2, 12, []), (3, 1, 10, []), (4, 4, 7, [(6, 2.0)]), (10, 2, 3, []), (12, 3, 7, [])],
        [(0, 3, 5, []), (4, 2, 7, []), (6, 2, 10, [(7, -2.0)]), (8, 6, 12, [])],
        [(0, 2, 12, []), (3, 1, 15, []), (4, 2, 12, []), (6, 2, 10, []), (8, 4, 7, [(10, 2.0)]), (14, 1, 10, [])],
        [(0, 3, 7, []), (4, 4, 5, []), (8, 3, 3, [(9, -2.0)]), (12, 3, 0, [])]]


def lead(base, bv=None):
    return line(base, LEAD, bv)


def section(bar, note):
    """Bars 1-2 of each phrase plain, bars 3-4 with CV B at +2.5 V (the section a kit's feature is on in)."""
    return 2.5 if bar >= 2 else 0.0


def cycle(bar, note):
    return (0.0, 2.0, -2.0)[(bar * 4 + note) % 3]


def staircase(bar, note, n=6):
    return float((bar * 3 + note) % n)


def legato(base):
    """Bars 1-2 staccato bass; bars 3-4 one gate a bar, the pitch stepping inside it."""
    stac = bass(base)[:2]
    out = []
    for r in (0, 5):
        a = [base + (r + k) * R for k in (0, 7, 12, 10)]
        out.append([(0, 15.75, a[0], 0.0, [(4 * k, a[k], 0.0) for k in (1, 2, 3)])])
    return stac + out


class Kit:
    def __init__(self, slot, name, build, stems=(), bars=None, new_only=False, kind='synth'):
        self.slot, self.name, self.build, self.stems = slot, name, build, stems
        self.bars, self.new_only, self.kind = bars, new_only, kind


def trx():
    return (hits(1, KICK) + hits(2, SNARE) + hits(3, EIGHTHS, 0.3) + hits(4, CYM, 0.6) + hits(5, PERC) +
            hits(6, SNARE) + hits(7, COWBELL) + hits(8, KICK))


def efm():
    return (hits(1, KICK) + hits(2, SNARE) + hits(3, SIXT, 0.3) + hits(4, CYM, 0.6) + hits(5, FILL) +
            hits(6, COWBELL) + hits(7, SNARE))


def pi():
    return (hits(1, KICK) + hits(2, SNARE) + hits(3, SIXT, 0.3) + hits(4, QUARTERS, 0.6) + hits(5, CYM, 0.6) +
            hits(6, SIXT, 0.2))


def gnd():
    return (hits(1, KICK) + hits(2, SNARE) + hits(4, PERC, 0.3) + hits(5, CLICKS, 0.2) + hits(6, SIXT, 0.2))


def probe():
    e = held(1, [[(0, 15, 0.0, 0.0, [])], [(0, 15, 1.0, 0.0, [])]])
    e += held(2, [[(0, 15, 0.5, 0.0, [])]])
    e += held(3, [[(0, 15, -2.0, 0.0, [])]])
    e += held(7, [[(0, 15, 1.5, 0.0, [(2 * i, 1.5 + i * R, 0.0) for i in range(1, 8)])]])
    return e


def control():
    return (hits(1, KICK) + hits(2, SNARE) + hits(3, SIXT, 0.3) + hits(4, PERC, 0.3) +
            held(5, bass(0.0)) + held(6, arp(0.0)))


def solo(rows):
    return lambda: held(1, rows)


def sid():
    return held(1, lead(0.0)) + held(2, bass(-1.0, cycle))


def ddrw():
    return held(1, lead(-1.0, lambda i, k: float((i * 2 + k) % 6)))


KITS = [
    Kit(1, 'trx', trx, [('bd', (1,)), ('sd', (2,)), ('ch', (3,)), ('cy', (4,)), ('rs', (5,)), ('cp', (6,)),
                        ('cb', (7,)), ('b2', (8,))], kind='drums'),
    Kit(2, 'efm', efm, [('bd', (1,)), ('sd', (2,)), ('hh', (3,)), ('cy', (4,)), ('xt', (5,)), ('cb', (6,)),
                        ('cp', (7,))], kind='drums'),
    Kit(3, 'pi', pi, [('bd', (1,)), ('sd', (2,)), ('hh', (3,)), ('rc', (4,)), ('cc', (5,)), ('ma', (6,))],
        kind='drums'),
    Kit(4, 'gnd', gnd, [('sn', (1,)), ('ns', (2, 3)), ('im', (4,)), ('click', (5,)), ('nois', (6,))], kind='drums'),
    Kit(5, 'sw-saw', solo(bass(-1.0, section))),
    Kit(6, 'sw-pulse', solo(lead(0.0, section))),
    Kit(7, 'sw-ens', solo(lead(-1.0, section))),
    Kit(8, 'vo-6', solo(lead(0.0, cycle))),
    Kit(9, 'sid', sid),
    Kit(10, 'fm-stat', solo(repeats(0.0, section))),
    Kit(11, 'fm-par', solo(lead(0.0, section))),
    Kit(12, 'fm-dyn', solo(arp(0.0, 2, section))),
    Kit(13, 'gnd-sin', solo(legato(-1.0))),
    Kit(14, 'control', control, kind='control'),
    Kit(15, 'probe', probe, bars=2, kind='probe'),
    Kit(16, 'dp-wave', solo(lead(-1.0, lambda i, k: float((i * 2 + k) % 8))), new_only=True, kind='dp'),
    Kit(17, 'dp-ddrw', ddrw, new_only=True, kind='dp'),
    Kit(18, 'dp-dens', solo(lead(-1.0, lambda i, k: float((i * 2 + k) % 6))), new_only=True, kind='dp'),
]
for _i, _l in enumerate((0, 64, 127)):
    KITS.append(Kit(19 + _i, f'ens-chrl{_l}', solo(pad(-1.0)), new_only=True, kind='dp'))
    KITS.append(Kit(22 + _i, f'dens-chrl{_l}', solo(pad(-1.0)), new_only=True, kind='dp'))
BY_SLOT = {k.slot: k for k in KITS}
