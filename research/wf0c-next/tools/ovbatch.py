#!/usr/bin/env python3
# ovbatch.py NEW BASE SEED COUNT [JOBS]: overload sets in a header that the units of a batch share: NEW's batch against BASE's objects one by one
import os,sys,random,subprocess,tempfile,re,concurrent.futures as cf
W=os.environ['W']; src=open(W+'/tools/ovfuzz.py').read(); exec(src[:src.index('def one(k):')])
def one(k):
    d=tempfile.mkdtemp(prefix='ob',dir='/dev/shm'); r=random.Random(SEED*7000003+k); us=[]; hdr=None; tries=0
    while len(us)<4 and tries<400:
        tries+=1; s=unit(random.Random(SEED*900001+k*1000+tries)); i=s.find('\nint g0('); h,t=s[:i+1],s[i+1:]
        if hdr is None: hdr=h
        # the uses of another unit fit this header only sometimes: main says
        open(d+'/h.h','w').write(hdr); open(f'{d}/u{len(us)}.c','w').write(('#include "h.h"\n' if r.random()<.8 else '#define X\n#include "h.h"\n')+t)
        q=subprocess.run([B,'-w','-c',f'u{len(us)}.c','-o',f'm{len(us)}.o'],cwd=d,capture_output=True)
        if q.returncode==0: us.append(len(us))
        elif tries%12==0 and not us: hdr=None
    bad=''
    if len(us)==4:
        o=us+us[:0]; r.shuffle(o); q=subprocess.run([N,'-w','-c']+[f'u{i}.c' for i in o],cwd=d,capture_output=True,text=True)
        bad=q.stderr[:200] if q.returncode else ','.join(str(i) for i in us if open(f'{d}/u{i}.o','rb').read()!=open(f'{d}/m{i}.o','rb').read())
    if not bad: subprocess.run(['rm','-rf',d])
    return k,len(us)==4,bad,d
full=n=0
with cf.ThreadPoolExecutor(JOBS) as ex:
    for k,f,b,d in ex.map(one,range(COUNT)):
        full+=f; n+=bool(b)
        if b: print('DIFF',d,b)
print(f'{COUNT} tried, {full} batches of 4, {n} differ')
