#!/usr/bin/env python3
# bignames.py NAME [SEED] [COUNT] [JOBS]: random batches of files with up to 30,000 names each, of all lengths and partly the same ones, so that the tables of
# names grow, fill up and start again between the files: exit code 0 and every object that of the file compiled alone (by the same build)
import hashlib, os, random, shutil, subprocess, sys, concurrent.futures as cf
W = os.environ['WF_SCRATCH']; cc = f'{W}/bin/{sys.argv[1]}/buster-cc'
seed, count, jobs = [int(x) for x in (sys.argv[2:] + ['1', '40', '4'][len(sys.argv) - 2:])[:3]]
H = lambda p: hashlib.sha256(open(p, 'rb').read()).hexdigest() if os.path.exists(p) else None
LETTERS = 'abcdefghijklmnopqrstuvwxyz_ABCDEFGHIJKLMNOPQRSTUVWXYZ'
def name(r, k):
    n = 'q' + LETTERS[k % 53] + LETTERS[k // 53 % 53] + LETTERS[k // 2809 % 53]
    return n + r.choice(['', '', '', 'x', 'yz', '0123', '_of_a_medium', '_of_a_medium_length', '_of_a_name_that_is_much_longer_than_others', '_of_a_name_that_is_longer_than_the_sixty_four_bytes_of_a_vector_'])
def text(r, base):
    n = r.choice([400, 2000, 4000, 4400, 4700, 5000, 5400, 6000, 30000]); at = r.randrange(0, 140000); names = list(dict.fromkeys(name(random.Random(base + k), k) for k in range(at, at + n)))
    o = []
    for i, x in enumerate(names):
        k = r.random()
        if k < .75: o.append(f'static int {x} = {i};')
        elif k < .85: o.append(f'enum {{ {x} = {i} }};')
        elif k < .9: o.append(f'#define {x} {i}')
        elif k < .95: o.append(f'#define {x}(a) (a + {i})')
        else: o.append(f'int {x}(int a, char* b);')
    o.append('long f(void)\n{\n    long s = 0;')
    for i in r.sample(range(len(names)), min(len(names), 1500)):
        kind = o[i]; x = names[i]; o.append(f'    s += {x}(1);' if '(a)' in kind else f'    s += {x}(1, 0);' if '(int a' in kind else f'    s += {x};')
    return '\n'.join(o) + '\n    return s;\n}\n'
def one(s):
    r = random.Random(s); d = f'/dev/shm/bn/{s}'; shutil.rmtree(d, ignore_errors=True); os.makedirs(d + '/a'); fs = [f'{i}.c' for i in range(r.randint(4, 20))]; base = r.randrange(3) * 1000003
    for f in fs: open(f'{d}/{f}', 'w').write(text(r, base))
    p = subprocess.run([cc, '-w', '-c'] + fs, cwd=d, capture_output=True, text=True); bad = ['exit %d %s' % (p.returncode, p.stderr[-200:])] if p.returncode else []
    for f in fs:
        a = subprocess.run([cc, '-w', '-c', f, '-o', f'a/{f}.o'], cwd=d, capture_output=True, text=True)
        if a.returncode or H(f'{d}/a/{f}.o') != H(f'{d}/{f[:-2]}.o'): bad.append(f'{f}: alone {a.returncode} {a.stderr[-100:]}')
    if not bad: shutil.rmtree(d)
    return s, bad, len(fs)
with cf.ThreadPoolExecutor(jobs) as ex: R = list(ex.map(one, range(seed, seed + count)))
for s, bad, n in R:
    if bad: print(f'/dev/shm/bn/{s}', bad[:3])
print(sys.argv[1], count, 'batches of', sum(n for _, _, n in R), 'files,', sum(bool(b) for _, b, _ in R), 'differ')
