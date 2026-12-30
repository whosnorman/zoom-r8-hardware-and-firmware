#!/usr/bin/env python3
"""Checks the AGAR simulation on this computer: builds life_host, then
  1. runs plates for 10 simulated minutes at extreme and random fader settings: none may stay empty, full or frozen;
  2. moves each control on 32 typical plates and compares features of the picture 5 s later with the same plates left
     alone. Any nudge makes two plates drift apart, so an effect counts only if it is clear of that noise (|t| > 4), and in
     something the LCD shows, so not in food or burst cells alone.
Usage: python3 life_check.py [random settings, default 40]"""
import os, random, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
H = os.path.dirname(os.path.abspath(__file__)); exe = os.path.join(tempfile.mkdtemp(), 'life_host')
subprocess.run(['cc', '-O2', '-Wall', '-Wextra', '-o', exe, H + '/life_host.c'], check=True)
NAMES = 'FEED AGAR WARM DRUG MUTATE PHAGE WAR SWARM'.split()
def run(*a): return subprocess.run([exe, *map(str, a)], capture_output=True, text=True, check=True).stdout.strip()
pool = ThreadPoolExecutor(4); bad = 0; rnd = random.Random(1)
sets = [('all down', [0] * 8), ('all up', [1] * 8), ('all middle', [.5] * 8)]
for i, n in enumerate(NAMES): sets += [(n + ' down', [.5] * i + [0] + [.5] * (7 - i)), (n + ' up', [.5] * i + [1] + [.5] * (7 - i))]
sets += [('random %d' % k, [round(rnd.random(), 2) for _ in range(8)]) for k in range(int(sys.argv[1]) if len(sys.argv) > 1 else 40)]
for (name, p), out in zip(sets, pool.map(lambda s: run('live', 5, 6000, *s[1]), sets)):
    w = out.replace('%', '').split(); mean, still, empty = float(w[1]), int(w[9]), int(w[12]); ok = mean < 85 and still <= 30 and empty <= 30
    bad += not ok
    if not ok or not name.startswith('random'): print('ok  ' if ok else 'FAIL', f'{name:12}', out, '' if ok else p)
print('--- 5 s after a control moves: the features that change most, without -> with, and t over 32 plates')
base = [.5] * 8; F = ['cells', 'edges', 'strains touching', 'cells in middle', 'cells at pad spot after 1 s', 'pixels changed', 'cells burst', 'food']
tests = [('nothing', 'none')] + [(f'{n} {w}', f'p{i+1}:{v}') for i, n in enumerate(NAMES) for w, v in (('up', 1), ('down', 0))] + [('wheel, half a turn', 'spin:1')]
tests += [(n, f'{k}:64:32:0.6') for k, n in enumerate(['pad A', 'pad B', 'pad C', 'pad food', 'pad drug', 'pad phage', 'pad UV', 'pad scrape'])]
SEEDS = range(1, 33); jobs = [(t, s) for t in tests for s in SEEDS]
res = dict(zip(jobs, pool.map(lambda j: list(map(int, run('react', j[1], *base, j[0][1]).split())), jobs)))
for t in tests[1:]:
    rows = []
    for k, f in enumerate(F):
        a = [res[tests[0], s][k] for s in SEEDS]; d = [res[t, s][k] - x for s, x in zip(SEEDS, a)]; m = sum(d) / 32
        sd = (sum((x - m) ** 2 for x in d) / 31) ** .5; rows.append((abs(m) / (sd / 32 ** .5 + 1e-9), f, sum(a) / 32, sum(a) / 32 + m))
    rows.sort(reverse=True); ok = max(r[0] for r in rows if r[1] not in ('food', 'cells burst')) > 4; bad += not ok
    print('ok  ' if ok else 'FAIL', f'{t[0]:20}', '; '.join(f'{f} {a:.0f} -> {b:.0f} (t {q:.0f})' for q, f, a, b in rows[:3]))
print('edge speed of a lone colony, no drug or mutation: middle', run('front', .5, .5, .5, 0, 0, .5, .5, .5), ' WARM up', run('front', .5, .5, 1, 0, 0, .5, .5, .5))
print('FAILURES:', bad or 'none'); sys.exit(bad > 0)
