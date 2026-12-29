#!/usr/bin/env python3
# calls.py BIN OUT [NAME-SUBSTRING...]: how often each function is entered (the executions of its first block), its instructions a call, mispredicts a call
import sys,bisect,collections,importlib.util,os
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
A,N=m.syms(sys.argv[1]); f,t=m.load(sys.argv[1],sys.argv[2]); E=collections.Counter(); start=dict(zip(A,N))
for l in open(sys.argv[2]):
    p=l.split(); a=int(p[0],16)
    if a in start: E[start[a]]+=int(p[4])
want=sys.argv[3:]
for n,v in sorted(f.items(),key=lambda x:-m.cost(x[1])):
    if (want and any(w in n for w in want)) or (not want and v[0]*200>t[0]): print('%9d calls %8.0f ins/call %6.2f misp/call %5.2f%% cy  %s'%(E[n],v[0]/max(1,E[n]),v[4]/max(1,E[n]),100*m.cost(v)/m.cost(t),n))
