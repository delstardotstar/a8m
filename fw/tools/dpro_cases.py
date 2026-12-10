"""Runs every case of the harness's cases.json through our driver: dpro_cases.py HARNESS DRIVER OUT."""
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

h, drv, out = sys.argv[1:4]
refs = os.path.join(h, 'out/refs')
d = json.load(open(os.path.join(refs, 'cases.json')))


def run(c):
    w = os.path.join(refs, c['waves'] + '.%s.bin' % ('wave' if c['machine'] == 'wave' else 'bank'))
    cmd = [drv, c['machine'], str(c['note']), str(c['blocks'])] + [str(p) for p in c['params']]
    cmd += ['--wave' if c['machine'] == 'wave' else '--bank', w] + c['events']
    with open(os.path.join(out, c['label'] + '.f32'), 'wb') as f:
        subprocess.run(cmd, stdout=f, check=True)


os.makedirs(out, exist_ok=True)
with ThreadPoolExecutor(8) as ex:
    list(ex.map(run, d['cases']))
print(len(d['cases']), 'cases rendered')
