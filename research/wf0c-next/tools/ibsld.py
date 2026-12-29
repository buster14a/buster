#!/usr/bin/env python3
# ibsld.py BIN DIR ROW [N]: which functions' loads miss, and for how long
import sys,numpy as np,collections,importlib.util,os
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
T=np.dtype([('ip','<u4'),('tag','<u2'),('comp','<u2'),('dh','<u4'),('d3','<u4'),('ml','<u2'),('tl','<u2'),('bt','<u4')])
b,d,r=sys.argv[1:4]; a=np.fromfile(f'{d}/op.{r}.bin',T); A,N=m.syms(b); a=a[(a['ip']>=A[0])&(a['ip']<A[-1]+4096)]
ld=(a['d3']&1)==1; st=(a['d3']&2)!=0; miss=((a['d3']>>7)&1)==1; l2=((a['d3']>>20)&1)==1; n=len(a)
print(r,'samples',n,'loads',ld.sum(),'L1 misses',(ld&miss).sum(),'also L2',(ld&miss&l2).sum(),'stores',st.sum(),'missing',(st&miss).sum())
x=a[ld&miss]; print('latency percentiles 10 25 50 75 90 99:',np.percentile(x['ml'],[10,25,50,75,90,99]))
wait=(a['tag'].astype(int)-a['comp']); print('mean dispatch to completion of all micro-ops %.1f; tag to retire %.1f'%(wait.mean(),a['tag'].mean()))
idx=np.searchsorted(np.array(A,dtype=np.uint32),x['ip'],side='right')-1; F=collections.Counter(); S=collections.Counter(); P=collections.Counter()
for i,l,ip in zip(idx,x['ml'],x['ip']): F[N[i]]+=1; S[N[i]]+=int(l); P[(N[i],int(ip))]+=int(l)
tot=sum(S.values()); k=int(sys.argv[4]) if len(sys.argv)>4 else 16
print('%-40s %7s %8s %6s'%('function','misses','latency','mean'))
for f,s in S.most_common(k): print('%-40s %6.1f%% %7.1f%% %6.0f'%(f,100*F[f]/len(x),100*s/tot,s/F[f]))
print('single loads:'); 
for (f,ip),s in P.most_common(10): print('  %5.1f%% %x %s'%(100*s/tot,ip,f))
