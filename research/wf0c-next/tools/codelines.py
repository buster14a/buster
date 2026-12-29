#!/usr/bin/env python3
# codelines.py CORPUS:N BUILD...: for N files of a corpus, a process each: the distinct 64-byte code lines, 4 KiB pages and 64 KiB parts that a process runs, on average; with two builds what differs by function (TOP=30)
import sys,os,subprocess,collections,bisect,glob
sys.dont_write_bytecode=True; W=os.environ['WF0C']; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import spmu
row,*B=sys.argv[1:]; c,n=row.split(':'); n=int(n); R={}
for b in B:
    p=f'{W}/bin/{b}/buster-cc'; fl,un,cwd=spmu.args(c); step=max(1,len(un)//n); d='/dev/shm/lines%d'%os.getpid(); os.makedirs(d,exist_ok=True); A,N=spmu.syms(p); T=[0]*4; F=collections.Counter()
    for u in un[::step][:n]:
        o=d+'/o'; 
        for x in glob.glob(d+'/*'): os.remove(x)
        r=subprocess.run([W+'/sde/pinkit/pin','-t',W+'/pin/obj-intel64/pmu.so','-model','1','-o',o,'--',p]+fl+[u],cwd=cwd or d,capture_output=True); assert r.returncode==0
        # a block's bytes aren't in the file: the next block's start bounds them, at 4.6 bytes an instruction
        L=set(); fn=collections.defaultdict(set)
        for l in open(o):
            q=l.split(); a=int(q[0],16); e=a+max(1,int(int(q[1])*4.6)-1); s=N[bisect.bisect_right(A,a)-1]
            for k in range(a>>6,(e>>6)+1): L.add(k); fn[s].add(k)
        T[0]+=len(L); T[1]+=len({k>>6 for k in L}); T[2]+=len({k>>10 for k in L}); T[3]+=len(fn)
        for s,v in fn.items(): F[s]+=len(v)
    m=len(un[::step][:n]); R[b]={s:v/m for s,v in F.items()}; print('%-6s %7.0f lines %6.1f pages %5.1f parts of 64 KiB %6.1f functions'%(b,*[t/m for t in T]))
if len(B)==2:
    a,b=[R[x] for x in B]; D=sorted(((b.get(s,0)-a.get(s,0),s) for s in set(a)|set(b)),key=lambda x:-abs(x[0]))[:int(os.environ.get('TOP','30'))]
    print('  '.join('%+.1f %s'%(v,s.replace('wf_','')) for v,s in D))
