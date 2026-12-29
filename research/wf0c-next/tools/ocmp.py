#!/usr/bin/env python3
# ocmp.py [--units] BASE NEW CORPUS...: objects and messages of two compilers, a batch each, or with --units one process a file.
import sys, os, subprocess, shutil, filecmp, concurrent.futures as cf
S = os.environ['WF0C']
units = '--units' in sys.argv
args = [a for a in sys.argv[1:] if a != '--units']
base, new = args[0], args[1]
extra = os.environ.get('BIN_FLAGS', '').split()
def rd(p):
    return [x for x in open(p, 'rb').read().split(b'\0') if x]
def setup(c):
    fl = rd(f'{S}/args/{c}.flags'); un = rd(f'{S}/args/{c}.units'); cwd = None
    if os.path.exists(f'{S}/args/{c}.cwd'):
        cwd = open(f'{S}/args/{c}.cwd').read().strip() or None
    return fl, un, cwd
def batch(b, c, out, ex):
    fl, un, cwd = setup(c)
    shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    cmd = [b.encode()] + [e.encode() for e in ex] + fl + un
    wd = out
    if cwd:
        wd = cwd; cmd += [b'-o', (out + '/out.o').encode()]
    r = subprocess.run(cmd, cwd=wd, capture_output=True)
    return r.returncode, r.stdout, r.stderr
def one(t):
    b, c, i, u, out, ex, fl, cwd = t
    o = f'{out}/{i}.o'
    r = subprocess.run([b.encode()] + [e.encode() for e in ex] + fl + [u, b'-o', o.encode()], cwd=cwd or out, capture_output=True)
    return i, r.returncode, r.stderr
def per_unit(b, c, out, ex):
    fl, un, cwd = setup(c)
    shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    with cf.ThreadPoolExecutor(2) as p:
        rs = list(p.map(one, [(b, c, i, u, out, ex, fl, cwd) for i, u in enumerate(un)]))
    return max(r[1] for r in rs), b'', b''.join(r[2] for r in rs)
def job(c):
    b0 = f'/dev/shm/oc.{os.getpid()}.b.{c}'; b1 = f'/dev/shm/oc.{os.getpid()}.n.{c}'
    f = per_unit if units else batch
    r0 = f(base, c, b0, os.environ.get('BASE_FLAGS', '').split()); r1 = f(new, c, b1, extra)
    n0 = sorted(os.listdir(b0)); n1 = sorted(os.listdir(b1))
    diff = [x for x in n0 if x in n1 and not filecmp.cmp(b0 + '/' + x, b1 + '/' + x, shallow=False)]
    s = f'{c}: exit {r0[0]}/{r1[0]} objects {len(n0)}/{len(n1)} differ {len(diff)} {diff[:6]} missing {[x for x in n0 if x not in n1][:4]} messages {"same" if r0[2] == r1[2] else "DIFFER"}'
    if r1[0] or r0[2] != r1[2]:
        s += '\n   base: ' + r0[2].decode(errors='replace')[:300] + '\n   new: ' + r1[2].decode(errors='replace')[:300]
    if os.environ.get('KEEP') is None:
        shutil.rmtree(b0); shutil.rmtree(b1)
    return s
with cf.ThreadPoolExecutor(2) as p:
    for s in p.map(job, args[2:]):
        print(s, flush=True)
