#!/usr/bin/env python3
# bsum.py BIN OUT FUNC [N]: the function's blocks by instructions, with runs and mispredicts, and its totals
import sys,importlib.util,os
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
A,N=m.syms(sys.argv[1]); i=N.index(sys.argv[3]); a,b=A[i],A[i+1]; B=[]
for l in open(sys.argv[2]):
    p=l.split(); x=int(p[0],16)
    if a<=x<b: B.append((int(p[1])*int(p[4]),x,int(p[4]),int(p[1]),int(p[5]),int(p[6])))
T=sum(x[0] for x in B); print('%s: %.2fM instructions, %.1fK mispredicts, %.1fK l1i'%(sys.argv[3],T/1e6,sum(x[4] for x in B)/1e3,sum(x[5] for x in B)/1e3))
for t,x,r,n,mi,ic in sorted(B,reverse=True)[:int(sys.argv[4]) if len(sys.argv)>4 else 14]: print('  %5.1f%% %x %8d runs %4d ins %7d misp'%(100*t/T,x,r,n,mi))
