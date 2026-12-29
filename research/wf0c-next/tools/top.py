#!/usr/bin/env python3
# top.py BIN OUT [N] [REGEX]: the N functions with the most modelled cycles
import sys,re,importlib.util
sp=importlib.util.spec_from_file_location('spmu',__import__('os').path.dirname(__import__('os').path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
f,t=m.load(sys.argv[1],sys.argv[2]); N=int(sys.argv[3]) if len(sys.argv)>3 else 40; R=re.compile(sys.argv[4]) if len(sys.argv)>4 else None
C=m.cost(t); s=0; print('all: %.3f Mi %.1f Kmis %.3f Mcyc'%(t[0]/1e6,t[4]/1e3,C/1e6))
k=0
for n,v in sorted(f.items(),key=lambda x:-m.cost(x[1])):
    if R and not R.search(n): continue
    k+=1; s+=m.cost(v)
    if k<=N: print('%-50s %8.3f Mi %7.1f Kmis %7.3f Mcyc %5.1f%% %5.1f%%'%(n[:50],v[0]/1e6,v[4]/1e3,m.cost(v)/1e6,100*m.cost(v)/C,100*s/C))
