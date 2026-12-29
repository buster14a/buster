#!/usr/bin/env python3
# order.py BIN OUTFILE PROFILE...: names of the functions that ran in any profile, those of the small processes (B1.*) first, each group by instructions a byte
import sys,collections,importlib.util,os
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
A,N=m.syms(sys.argv[1]); size={n:(A[i+1]-a if i+1<len(A) else 64) for i,(a,n) in enumerate(zip(A,N))}
small=collections.Counter(); big=collections.Counter()
for o in sys.argv[3:]:
    f,t=m.load(sys.argv[1],o); d=small if os.path.basename(o).startswith('B1.') else big
    for n,v in f.items(): d[n]+=v[0]/t[0]
key=lambda c:(lambda n:-c[n]/max(16,size.get(n,64)))
L=sorted(small,key=key(small)); L+=sorted([n for n in big if n not in small],key=key(big))
open(sys.argv[2],'w').write('\n'.join(L)+'\n'); s=sum(size.get(n,0) for n in small); b=sum(size.get(n,0) for n in big if n not in small)
print(len(small),'functions of small processes,',s>>10,'KiB;',len(L)-len(small),'more of large units,',b>>10,'KiB')
