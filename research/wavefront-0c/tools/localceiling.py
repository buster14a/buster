#!/usr/bin/env python3
# localceiling.py: the page of ceilings that needs no Zen 5: exact instructions (Pin), a modelled mispredict count, and cold times on the cloud machine
import re,sys,os,importlib.util
S=os.environ['WF_SCRATCH']; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import spmu,roles_of as ro
def times(f):
    d={}
    for l in open(f):
        p=l.split(); d.setdefault(p[0],{})[p[-1].split('/')[-1]]=(float(p[3]),float(p[5]),p[6].strip('[,'),p[7].strip('],'))
    return d
B=S+'/base/buster-cc'; N=S+'/out/cc18'; tb=times(S+'/out/local.ceiling'); ts=times(S+'/out/local.single')
mg=re.compile(r'^wf_(dm_|hdr_|cond_|pre_|vfs_|pp_handle_include|pp_push_cached|pp_pop_include|pp_batch_|pp_save_|pp_replay_flat|find_include|inc_|include)')
print('''# How fast could it be? From the cloud machine alone

Nothing here needs the 9700X. Times: whole cold processes on one CPU of the VM, all variants of a corpus interleaved in one run, medians of paired ratios with 95% intervals
(`research/wavefront-0c/tools/xcold.c`). Instructions: exact, under Pin. Mispredicts: a modelled TAGE predictor at 26 cycles each, in modelled cycles. `main` is pinned `main`, the
prototype `0d3fa5eb9`. The terms are those of `research/wavefront-0c/results/9700x/ceilings.md`.

## Batches, in time

| batch, files that the oracle covers | `main` | unused headers free | each header read once | first bound | prototype |
|---|---:|---:|---:|---:|---:|''')
for c,n in (('musl1336','musl, 1,275'),('lua33','Lua, 29'),('ctest220','c-testsuite, 220')):
    d=tb[c+'A']; b=d['buster-cc@%sB'%c]; h=d['buster-cc@%sH'%c]; e=d['buster-cc@%sE'%c]; p=d['cc18@%sA'%c]; m=d['buster-cc@%sA'%c]; L=b[1]+h[1]-e[1]
    print('| %s | %.2f ms | %.3f [%s, %s] = %.2fx | %.3f | %.3f = **%.2fx** | %.3f [%s, %s] = %.2fx |'%(n,m[0],b[1],b[2],b[3],1/b[1],h[1]-e[1],L,1/L,p[1],p[2],p[3],1/p[1]))
print('''
## Batches, in exact instructions

| batch, all files | `main`, M | prototype | of it, header bookkeeping | second bound: bookkeeping free | and no header ever read (not legal) |
|---|---:|---:|---:|---:|---:|''')
for c,n in (('musl1336','musl'),('lua33','Lua'),('ctest220','c-testsuite')):
    f,t=spmu.load(B,f'{S}/out/base.{c}'); g,u=spmu.load(N,f'{S}/out/w18.{c}'); _,h=spmu.load(B,f'{S}/out/first.{c}'); _,e=spmu.load(B,f'{S}/out/empty.{c}')
    k=sum(v[0] for x,v in g.items() if mg.match(x)); a=u[0]-k; z=a-(h[0]-e[0])
    print('| %s | %.1f | %.1f (%.2fx) | %.1f | %.1f (**%.2fx**) | %.1f (%.2fx) |'%(n,t[0]/1e6,u[0]/1e6,t[0]/u[0],k/1e6,a/1e6,t[0]/a,z/1e6,t[0]/z))
print('''
**No batch reaches 2x by either bound in time, nor with no header ever read.**

## Single files: the speedup if a class of work cost nothing at all

| file | lowering all function bodies (with the encoding of their code) | lexing, interning, directives and expansion together | every mispredict (modelled) | unused headers (oracle, time) |
|---|---:|---:|---:|---:|''')
for c,n in (('sqlite3','`sqlite3.c`'),('shell','`shell.c`'),('radbin','`radbin_main.c`'),('lnk','`lnk.c`'),('raddbg','`raddbg_main.c`')):
    f,t=spmu.load(B,f'{S}/out/base.{c}'); T,i,_,_=map(int,open(f'{S}/out/in.{c}.wf_lower_function').read().split()); enc=int(open(f'{S}/out/in.{c}.enc').read().split()[1])
    fe=sum(v[0] for x,v in f.items() if ro.stage(x) in ('lex','intern','directives','expansion')); C=spmu.cost(t); q=ts.get(c+'F',{}).get('buster-cc@%senv'%c)
    print('| %s | %.2fx (%.2fx) | %.2fx | %.2fx | %s |'%(n,T/(T-i+enc),T/(T-i),t[0]/(t[0]-fe),C/(C-26*t[4]),'%.3f = %.2fx'%(q[1],1/q[1]) if q else 'not made'))
print('''
The first two columns are in exact instructions, the third in modelled cycles, the last in time.''')
