#!/usr/bin/env python3
# bbsim.py BUILD: how many 64 KiB windows of code a small process would touch if blocks lay by how many of the small processes run them
import os,subprocess,sys,collections,bisect,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; b=f'{W}/bin/{sys.argv[1]}/buster-cc'
jobs=[]
for c,n,o in (('musl1336',67,5),('ctest220',11,3),('lua33',3,1)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or None
    for i,u in enumerate(un[o::n]): jobs.append((c,i,fl,u,cwd))
def run(j):
    c,i,fl,u,cwd=j; o=f'{W}/out/bb/{sys.argv[1]}.{c}.{i}'
    if not os.path.exists(o): subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',b]+fl+[u,'-o',f'/dev/shm/bb.{c}.{i}.o'],capture_output=True,cwd=cwd)
    return c,o
with cf.ThreadPoolExecutor(4) as ex: R=list(ex.map(run,jobs))
I=[]
for l in subprocess.run(['llvm-objdump','-d','--no-show-raw-insn',b],capture_output=True,text=True).stdout.split('\n'):
    q=l.split(':',1)
    if len(q)==2 and l.startswith('  '):
        try: I.append(int(q[0],16))
        except ValueError: pass
I.sort(); P=[]; use=collections.Counter()
for c,o in R:
    s=set()
    for l in open(o):
        p=l.split(); a=int(p[0],16); n=int(p[1]); k=bisect.bisect_left(I,a); s.update(range(k,min(k+n,len(I)-1)))
    P.append((c,s)); use.update(s)
sz=lambda j:I[j+1]-I[j]
order=sorted(use,key=lambda j:(-use[j],j)); at={}; q=0
for j in order: at[j]=q; q+=sz(j)
print('%d processes; code that any runs %.0f KB, that half of them run %.0f KB, that nine in ten run %.0f KB'%(len(P),q/1024,sum(sz(j) for j in use if use[j]*2>=len(P))/1024,sum(sz(j) for j in use if use[j]*10>=9*len(P))/1024))
for c in ('musl1336','ctest220','lua33'):
    X=[s for d,s in P if d==c]; 
    print('%-9s %2d units: executed %.0f KB a process; windows of 64 KiB now %.1f, packed by use %.1f; 4 KiB pages now %.0f, packed %.0f'%(c,len(X),sum(sum(sz(j) for j in s) for s in X)/len(X)/1024,sum(len({I[j]>>16 for j in s}) for s in X)/len(X),sum(len({at[j]>>16 for j in s}) for s in X)/len(X),sum(len({I[j]>>12 for j in s}) for s in X)/len(X),sum(len({at[j]>>12 for j in s}) for s in X)/len(X)))
