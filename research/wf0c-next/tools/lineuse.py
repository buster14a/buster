#!/usr/bin/env python3
# lineuse.py BUILD ROW: how full the code lines are that miss L1I in the model: executed bytes a line, weighted by its misses; and how many lines hold the misses
import sys,os,re,subprocess,collections,bisect
W=os.environ['WF_SCRATCH']; b,row=sys.argv[1:3]; exe=f'{W}/bin/{b}/buster-cc'
dis=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn',exe],capture_output=True,text=True).stdout
A=[]; F={}; cur=''
for l in dis.split('\n'):
    if l and l[0]!=' ' and l.endswith('>:'): cur=l.split('<')[1][:-2]; continue
    m=re.match(r'\s*([0-9a-f]+):',l)
    if m: a=int(m.group(1),16); A.append(a); F[a]=cur
A.sort(); I={a:i for i,a in enumerate(A)}
used=collections.defaultdict(set); miss=collections.Counter(); execs=collections.Counter(); fun={}
for l in open(f'{W}/out/{b}.{row}'):
    a,k,nl,ns,cc,bm,im,dm,l2=l.split(); a=int(a,16); k=int(k); cc=int(cc); im=int(im)
    i=I.get(a)
    if i is None or cc==0: continue
    e=A[i+k] if i+k<len(A) else A[i]+4
    if e-a>4096: e=a+4*k
    for x in range(a,e): used[x>>6].add(x&63)
    n=(e-1>>6)-(a>>6)+1
    for q in range(a>>6,(e-1>>6)+1): miss[q]+=im/n; execs[q]+=cc; fun[q]=F[a]
T=sum(miss.values()); print(b,row,'misses %.1fK, lines run %d = %.0f KB'%(T/1e3,len(used),len(used)/16),'bytes run %.0f KB'%(sum(len(v) for v in used.values())/1e3))
print('  executed bytes of a line, by its misses: %.1f of 64'%(sum(miss[q]*len(used[q]) for q in used)/T))
H=collections.Counter()
for q in used: H[min(7,len(used[q])//8)]+=miss[q]
print('  misses by executed bytes (0-7,8-15,...):',' '.join('%d%%'%(100*H[i]/T) for i in range(8)))
c=0; S=sorted(miss.values(),reverse=True)
for p in (.25,.5,.75,.9):
    c=0
    for n,v in enumerate(S,1):
        c+=v
        if c>=p*T: break
    print('  %d%% of the misses in %d lines = %.0f KB'%(100*p,n,n/16),end=';')
print()
R=collections.Counter()
for q in used:
    v=miss[q]/max(1,execs[q]); R[0 if execs[q]<=2*max(miss[q],1) else 1 if execs[q]<=8*max(1,miss[q]) else 2 if execs[q]<=64*max(1,miss[q]) else 3]+=miss[q]
print('  misses of lines that run <=2 times a miss %d%%, <=8 %d%%, <=64 %d%%, more %d%%'%tuple(100*R[i]/T for i in range(4)))
