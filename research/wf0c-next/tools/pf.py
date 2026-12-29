#!/usr/bin/env python3
# pf.py BIN CORPUS[:STEP]...: every page fault of some units of each corpus, a process each, by region and by the function that caused it, a compile
import sys,subprocess,collections,os
D='/dev/shm/claude-wf0c-next'; B=sys.argv[1]
rd=lambda c,e:[x.decode() for x in open(f'{D}/args/{c}.{e}','rb').read().split(b'\0')[:-1]]
nm=[]
for l in subprocess.run(['nm','-n','--defined-only',B],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3: nm.append((int(p[0],16),p[2]))
end=dict((n,a) for a,n in nm).get('_end',0); import bisect; A=[a for a,n in nm]
def reg(a):
    if a>=0x7ff000000000: return 'stack'
    if a<end:
        s=nm[bisect.bisect_right(A,a)-1][1]; return 'image' if a<0x800000 else ('front +%dM'%((a-0x800000)>>21<<1))
    return 'low mmap' if a<0x100000000 else 'mmap'
for c in sys.argv[2:]:
    c,_,st=c.partition(':'); st=int(st or 1); U=rd(c,'units')[st//2::st]; cwd=open(f'{D}/args/{c}.cwd').read().strip() or D+'/out'; R=collections.Counter(); F=collections.defaultdict(collections.Counter); n=0
    for u in U:
        d=f'/dev/shm/claude-wf0c-next/pf.data'
        subprocess.run(['perf','record','-q','-e','page-faults','-c','1','-d','-o',d,'taskset','-c','2',B]+rd(c,'flags')+[u],cwd=cwd,capture_output=True); n+=1
        for l in subprocess.run(['perf','script','-i',d,'-F','comm,addr,ip,sym'],capture_output=True,text=True).stdout.split('\n'):
            p=l.split()
            if len(p)<3 or p[0] in ('taskset','perf-exec','perf'): continue
            r=reg(int(p[1],16)); R[r]+=1; F[r][p[-1]]+=1
    print(f'== {c}: {n} units, {sum(R.values())/n:.1f} faults a unit')
    for r,v in R.most_common(): print('   %-12s %6.1f  %s'%(r,v/n,' '.join('%s:%.1f'%(a,b/n) for a,b in F[r].most_common(12))))
