#!/usr/bin/env python3
# price.py BUILD ROW FILES [REGEX]: calls a file, cycles each and share of the functions that match
import sys,re,importlib.util,collections,os
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,r,files=sys.argv[1],sys.argv[2],int(sys.argv[3]); rx=re.compile(sys.argv[4] if len(sys.argv)>4 else '.')
A,N=m.syms('bin/%s/buster-cc'%b); S=dict(zip(A,N)); o='out/%s.%s'%(b,r); f,t=m.load('bin/%s/buster-cc'%b,o); E=collections.Counter()
for l in open(o):
    p=l.split(); a=int(p[0],16)
    if a in S: E[S[a]]+=int(p[4])
L=[(m.cost(v),n) for n,v in f.items() if rx.search(n)]; T=m.cost(t); print(b,r,'user %.0fK cycles a file, these %.1fK = %.2f%%'%(T/files/1e3,sum(x for x,_ in L)/files/1e3,100*sum(x for x,_ in L)/T))
for x,n in sorted(L,reverse=True)[:int(sys.argv[5]) if len(sys.argv)>5 else 30]:
    v=f[n]; e=E[n]/files; print('   %-34s %7.1f calls %7.0f cycles each %6.1f misp/call %7.1fK %5.2f%%'%(n,e,x/files/max(e,.01),v[4]/files/max(e,.01),x/files/1e3,100*x/T))
