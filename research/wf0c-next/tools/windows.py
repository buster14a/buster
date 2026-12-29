#!/usr/bin/env python3
# windows.py BUILD FILE_OR_ROW[:N]...: pages and 64 KiB windows of the image that single processes touch, by segment
import sys,os,subprocess,collections,re
W=os.environ['WF_SCRATCH']; b=sys.argv[1]; exe=f'{W}/bin/{b}/buster-cc'
S=[]
for l in subprocess.run(['llvm-readelf','-SW',exe],capture_output=True,text=True).stdout.split('\n'):
    m=re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]{16}) [0-9a-f]+ ([0-9a-f]+)',l)
    if m and int(m.group(2),16): S.append((int(m.group(2),16),int(m.group(3),16),m.group(1)))
def sec(a):
    r='?'
    for x,n,k in S:
        if x<=a<x+n or (x&~4095)<=a<x+n: r=k
    return r
def run(fl,u,cwd):
    o='/dev/shm/touch.out'; subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/touch.so','-o',o,'--',exe]+fl+[u,'-o','/dev/shm/touch.o'],capture_output=True,cwd=cwd)
    return [(int(l.split()[0],16),int(l.split()[1]),int(l.split()[2])) for l in open(o)]
for a in sys.argv[2:]:
    J=[]
    if os.path.exists(a): J=[(['-c'],a,'/')]
    else:
        c,_,n=a.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read(); fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; J=[(fl,u,rd('cwd').decode() or '/') for u in un[::int(n)]]
    WN=collections.Counter(); P=collections.Counter(); N=collections.Counter(); PW=collections.Counter()
    for fl,u,cwd in J:
        T=run(fl,u,cwd); w=set()
        for p,k,s in T: P[sec(p)]+=1; w.add((sec(p) if sec(p)!='?' else '?',p>>16)); PW[p]+=1
        for k,x in w: N[k]+=1; WN[x]+=1
    print(a,len(J),'processes; pages a process:',' '.join('%s %.1f'%(k,v/len(J)) for k,v in P.most_common(9)),'| windows a process:',' '.join('%s %.1f'%(k,v/len(J)) for k,v in N.most_common(9)))
    print('   windows by share of processes:',' '.join('%x:%.0f%%(%d)'%(x<<16,100*v/len(J),sum(1 for p in PW if p>>16==x)) for x,v in sorted(WN.items())))
