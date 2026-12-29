#!/usr/bin/env python3
# footprint.py OUT...: executed code by 64-byte line, 4 KiB page and 64 KiB window: how many are touched, and how many hold 90% and 99% of the instructions
import sys,collections
for o in sys.argv[1:]:
    L=collections.Counter(); 
    for l in open(o):
        p=l.split(); a=int(p[0],16); n=int(p[1]); c=int(p[4]); L[a>>6]+=n*c
    def q(sh):
        C=collections.Counter()
        for k,v in L.items(): C[k>>sh]+=v
        t=sum(C.values()); s=0; r={}
        for i,(k,v) in enumerate(C.most_common()):
            s+=v
            for x in (90,99):
                if x not in r and s*100>=t*x: r[x]=i+1
        return len(C),r[90],r[99]
    print('%-16s lines %5d (90%%: %4d = %3d KiB, 99%%: %5d)  4K pages %4d (90%%: %3d)  64K windows %2d'%(o.split('/')[-1],*(lambda a:(a[0],a[1],a[1]*64//1024,a[2]))(q(0)),q(6)[0],q(6)[1],q(10)[0]))
