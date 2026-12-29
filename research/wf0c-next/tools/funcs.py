#!/usr/bin/env python3
# funcs.py BIN REGEX OUT...: functions matching REGEX, for each profile the share of modelled cycles, calls, instructions and mispredicts a call
import sys,re,collections,importlib.util
sp=importlib.util.spec_from_file_location('spmu',__import__('os').path.dirname(__import__('os').path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
A,N=m.syms(sys.argv[1]); start=dict(zip(A,N)); R=re.compile(sys.argv[2]); P=[]
for o in sys.argv[3:]:
    f,t=m.load(sys.argv[1],o); E=collections.Counter()
    for l in open(o):
        p=l.split(); a=int(p[0],16)
        if a in start: E[start[a]]+=int(p[4])
    P.append((f,t,E))
names=set(n for f,_,_ in P for n in f if R.search(n)); 
share=lambda n:sum(m.cost(f[n])/m.cost(t) if n in f else 0 for f,t,_ in P)
print('%-36s '%''+' | '.join('%-24s'%o.split('/')[-1] for o in sys.argv[3:]))
tot=[0]*len(P)
for n in sorted(names,key=lambda n:-share(n))[:34]:
    s='%-36s '%n[:36]
    for f,t,E in P:
        v=f.get(n,[0]*8); s+='%5.2f%% %6d %6.0f %4.1f | '%(100*m.cost(v)/m.cost(t),E[n],v[0]/max(1,E[n]),v[4]/max(1,E[n]))
    print(s)
print('%-36s '%'all of these'+' | '.join('%5.2f%% %18s'%(100*sum(m.cost(f[n]) for n in names if n in f)/m.cost(t),'') for f,t,_ in P))
