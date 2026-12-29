#!/usr/bin/env python3
# kinds.py BUILD ROW [KIND,... [N]]: cycles by kind of directive line, and for the kinds named by function
import os,sys,bisect,importlib.util,collections
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,r=sys.argv[1:3]; A,N=m.syms(f'{W}/bin/{b}/buster-cc'); K={}; T=0
for l in open(f'{W}/out/kinds.{r}'):
    p=l.split()
    if p[0]=='K': k=p[1]; K[k]=[int(p[2]),collections.defaultdict(lambda:[0,0,0])]; continue
    f=N[bisect.bisect_right(A,int(p[0],16))-1]; v=K[k][1][f]
    for i in range(3): v[i]+=int(p[i+1])
P=lambda v:.235*v[0]+29.4*v[1]+10.5*v[2]; S={k:[sum(v[i] for v in d.values()) for i in range(3)] for k,(n,d) in K.items()}; T=sum(map(P,S.values()))
print('%s: %.1fM cycles'%(r,T/1e6))
for k in sorted(K,key=lambda k:-P(S[k])): n=K[k][0]; print('  %-13s %5.1f%% %6d times: %6.0f cycles, %6.0f instructions, %5.2f mispredictions, %5.2f L1I misses'%(k,100*P(S[k])/T,n,P(S[k])/max(n,1),S[k][0]/max(n,1),S[k][1]/max(n,1),S[k][2]/max(n,1)))
for k in (sys.argv[3].split(',') if len(sys.argv)>3 else []):
    n,d=K[k]; print('--',k,'a line:')
    for f,v in sorted(d.items(),key=lambda x:-P(x[1]))[:int(sys.argv[4]) if len(sys.argv)>4 else 24]: print('  %6.1f cycles, %6.1f instructions, %5.3f mispredictions, %5.3f L1I  %s'%(P(v)/n,v[0]/n,v[1]/n,v[2]/n,f))
