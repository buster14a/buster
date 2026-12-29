#!/usr/bin/env python3
# split.py BIN ALL HDR: by stage the whole unit, its headers alone, and the difference (the unit's own text); Minstr, Kmisp, Mcycles
import sys,os,importlib.util,collections
H=os.path.dirname(os.path.abspath(__file__))
def mod(n):
    sp=importlib.util.spec_from_file_location(n,f'{H}/{n}.py'); m=importlib.util.module_from_spec(sp); return sp,m
sp,m=mod('spmu'); sp.loader.exec_module(m)
src=open(f'{H}/stages.py').read(); i=src.index('def stage(n):'); j=src.index('A=collections'); import re
ns={'re':re}; exec(src[i:j],ns); stage=ns['stage']
def agg(o):
    f,t=m.load(sys.argv[1],o); A=collections.defaultdict(lambda:[0]*len(t))
    for n,v in f.items():
        a=A[stage(n)]
        for k,x in enumerate(v): a[k]+=x
    return A,t
a,ta=agg(sys.argv[2]); h,th=agg(sys.argv[3]); C=m.cost(ta)
def cell(v): return '%7.2f %6.0f %6.2f'%(v[0]/1e6,v[4]/1e3,m.cost(v)/1e6)
print('%-34s | %-21s | %-21s | %-21s | own share'%('stage','unit: Mi Kmis Mcyc','headers','own'))
z=[0]*len(ta)
for k in sorted(a,key=lambda k:-m.cost(a[k])):
    hv=h.get(k,z); o=[x-y for x,y in zip(a[k],hv)]
    print('%-34s | %s | %s | %s | %4.1f%%'%(k,cell(a[k]),cell(hv),cell(o),100*m.cost(o)/C))
print('%-34s | %s | %s | %s |'%('all',cell(ta),cell(th),cell([x-y for x,y in zip(ta,th)])))
