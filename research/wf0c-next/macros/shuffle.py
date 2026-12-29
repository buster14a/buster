#!/usr/bin/env python3
# shuffle.py NEW SEEDS: batches of the corpora in random orders and of several sizes: objects, messages and exit codes against B's.
# WF0C is the kit's directory.
import concurrent.futures as cf, filecmp, os, random, shutil, subprocess, sys
S=os.environ['WF0C']; rd=lambda p:[x for x in open(p,'rb').read().split(b'\0') if x]
def go(b,c,u,out,fl):
    shutil.rmtree(out,ignore_errors=True); os.makedirs(out); r=subprocess.run([f'{S}/bin/{b}/buster-cc'.encode()]+fl+u,cwd=out,capture_output=True); return r.returncode,r.stderr
def job(a):
    c,seed=a; fl,un=rd(f'{S}/args/{c}.flags'),rd(f'{S}/args/{c}.units'); R=random.Random(seed); u=un[:]; R.shuffle(u); u=u[:max(2,int(len(u)*R.choice([1,1,.5,.1])))]
    o=[f'/dev/shm/shuf.{os.getpid()}.{c}.{seed}.{b}' for b in 'bn']; r=[go(b,c,u,p,fl) for b,p in zip(('B',sys.argv[1]),o)]
    n=[sorted(os.listdir(p)) for p in o]; d=[x for x in n[0] if x not in n[1] or not filecmp.cmp(o[0]+'/'+x,o[1]+'/'+x,shallow=False)]
    for p in o: shutil.rmtree(p)
    return c,len(n[0]),len(d)+(n[0]!=n[1])+(r[0]!=r[1]),seed,d[:3]
J=[(c,s) for s in range(int(sys.argv[2])) for c in ('lua33','ctest220','musl1336')]
with cf.ThreadPoolExecutor(4) as p: R=list(p.map(job,J))
for c in ('lua33','ctest220','musl1336'): x=[r for r in R if r[0]==c]; print(c,len(x),'orders',sum(r[1] for r in x),'objects',sum(r[2] for r in x),'differ',[r[3:] for r in x if r[2]][:4])
