#!/usr/bin/env python3
# pipenames.py BUSTER_CC DIR [RUNS]: names in a unit compiled with --wf-pipe against the same unit without it. The lowering thread makes and looks up the names of
# library functions (`__divti3`) in the tables that the front end's thread is writing.
# 1: a division behind 1,800 functions; the name that the lowering makes goes where the front end has put one of the program's names since (new at f41addf6).
# 2: names behind the division; its number was given to one of them already (main, too).
# 3: names that share __divti3's set; its entry moves while the lowering reads it, and the call goes to another function (main, too, but rarely).
import itertools, os, subprocess, sys
CC, D, RUNS = os.path.abspath(sys.argv[1]), sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 5; os.makedirs(D, exist_ok=True); os.chdir(D)
f = lambda name, count: ['int %s%d(int a) { return a; }' % (name, i) for i in range(count)]
div = ['__int128 q(__int128 a, __int128 b) { return a / b; }']
home = lambda n: ((int.from_bytes(n.encode(), 'little') * 0x9e3779b97f4a7c15 & 2**64 - 1) >> 32) >> 16
same = ['__divti3'] + list(itertools.islice((n for n in ('n' + ''.join(t) for t in itertools.product('abcdefghijklmnopqrstuvwxyz', repeat=5)) if home(n) == home('__divti3')), 11))
race = ['struct %s { int a; };' % n for n in same]
for i in range(8000):
    race += ['__int128 d%d(__int128 a, __int128 b) { %s return a; }' % (i, 'a = b / a; ' * 9), '__attribute__((annotate(%s))) extern int gg;' % ', '.join(same[(i * 5 + k * 3) % 12] for k in range(120))]
def compiled(options, out):
    subprocess.run([CC] + options + ['-c', 't.c', '-o', out], check=True)
    names = sorted(l.split()[-1] for l in subprocess.run(['nm', out], capture_output=True, text=True).stdout.split('\n') if l)
    calls = [l.split()[4] for l in subprocess.run(['readelf', '-rW', out], capture_output=True, text=True).stdout.split('\n') if '_PLT32' in l]
    return names, len(calls), sum(c != '__divti3' for c in calls)
for what, text, runs in [('1', f('f', 1800) + div, 1), ('2', f('f', 2500) + div + f('g', 2500), 1), ('3', race, RUNS)]:
    open('t.c', 'w').write('\n'.join(text) + '\n'); names, calls, wrong = compiled([], 'a.o')
    for _ in range(runs):
        n, c, w = compiled(['--wf-pipe'], 'b.o'); print('%s: lost %s, instead %s; %d of %d calls to another function' % (what, [x for x in names if x not in n][:4], [x for x in n if x not in names][:4], w, c))
