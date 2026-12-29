#!/usr/bin/env python3
# cats3.py BUILD ROW...: instructions, mispredictions and L1I misses by kind of work, with cats.py's groups
import os,sys,re,importlib.util,collections
W=os.environ['WF_SCRATCH']; src=open(W+'/tools/cats.py').read(); i=src.index("P=[("); j=src.index("rows=[]"); exec("import re\n"+src[i:j])
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
for c in sys.argv[2:]:
    f,t=m.load(f'{W}/bin/{sys.argv[1]}/buster-cc',f'{W}/out/{sys.argv[1]}.{c}'); C=collections.defaultdict(lambda:[0,0,0]); F=collections.defaultdict(list); T=.235*t[0]+29.4*t[4]+10.5*t[5]
    for k,v in f.items():
        g=next((n for n,r in P if r.search(k)),'other'); C[g][0]+=v[0]; C[g][1]+=v[4]; C[g][2]+=v[5]; F[g].append((v[0],k))
    print('%s: %.1fM instructions, %.0fK mispredictions, %.0fK L1I misses, %.1fM cycles'%(c,t[0]/1e6,t[4]/1e3,t[5]/1e3,T/1e6))
    for g,(a,b,l) in sorted(C.items(),key=lambda x:-(.235*x[1][0]+29.4*x[1][1]+10.5*x[1][2])): print('  %-16s %5.1f%%  ins %6.2fM misp %6.1fK im %6.1fK  %s'%(g,100*(.235*a+29.4*b+10.5*l)/T,a/1e6,b/1e3,l/1e3,', '.join('%s %.1f'%(k.replace('wf_',''),v/1e6) for v,k in sorted(F[g])[::-1][:7])))
