#!/usr/bin/env python3
# ibs.py BIN DIR ROW: where the mispredicted branches of ROW wait (samples of micro-ops from tools/ibs.sh)
import sys,numpy as np,bisect,collections,importlib.util,os,re
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
T=np.dtype([('ip','<u4'),('tag','<u2'),('comp','<u2'),('dh','<u4'),('d3','<u4'),('ml','<u2'),('tl','<u2'),('bt','<u4')])
b,d,r=sys.argv[1:4]; a=np.fromfile(f'{d}/op.{r}.bin',T); A,N=m.syms(b)
a=a[(a['ip']>=A[0])&(a['ip']<A[-1]+4096)]
ret=(a['dh']>>5)&1; misp=(a['dh']>>4)&1; brn=ret # op_brn_ret bit 37, misp 36, taken 35
tk=(a['dh']>>3)&1
lat=a['tag'].astype(int)-a['comp']; n=len(a)
print(r,'samples',n,'branches %.3f taken %.3f mispredicted %.4f of all micro-ops'%(brn.mean(),(tk*brn).mean(),(misp*brn).mean()))
M=(misp==1)&(brn==1); L=lat[M]; print('mispredicted branches',M.sum(),'dispatch to completion: mean %.1f median %d p25 %d p75 %d p90 %d p99 %d'%(L.mean(),*np.percentile(L,[50,25,75,90,99])))
K=(misp==0)&(brn==1); L2=lat[K]; print('predicted branches: mean %.1f median %d p75 %d p90 %d'%(L2.mean(),*np.percentile(L2,[50,75,90])))
h=np.histogram(L,[0,4,8,12,16,20,24,32,40,60,100,200,100000])[0]; print('histogram 0 4 8 12 16 20 24 32 40 60 100 200:',' '.join('%.1f%%'%(100*x/len(L)) for x in h)); 
print('cycles waited by mispredicts for each micro-op %.3f'%(L.sum()/n))
ld=(a['d3']&1)==1; miss=((a['d3']>>7)&1)==1; print('loads %.3f, L1D miss %.4f of them, mean miss latency %.1f; dtlb1 miss %.4f'%(ld.mean(),(miss&ld).sum()/ld.sum(),a['ml'][miss&ld].mean(),(((a['d3']>>2)&1)[ld]).mean()))
F=collections.Counter(); S=collections.Counter()
idx=np.searchsorted(np.array(A,dtype=np.uint32),a['ip'][M],side='right')-1
for i,l in zip(idx,L): F[N[i]]+=1; S[N[i]]+=l
print('%-44s %6s %8s %8s'%('function','misp %','wait %','mean'))
for f,s in S.most_common(int(sys.argv[4]) if len(sys.argv)>4 else 25): print('%-44s %5.1f%% %7.1f%% %7.1f'%(f,100*F[f]/M.sum(),100*s/L.sum(),s/F[f]))
