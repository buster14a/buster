#!/usr/bin/env python3
# sweeptable.py RUN.LOG: the times behind a `wf_bench --sweep` table, from its log: by corpus, the mean over all placements of each build's two arms.
# The ratio is the sweep's own: (head + head-again) / (main + main-again), each the mean of its copies' medians.
import re,sys,math,statistics as st
T={}; cell=None
for l in open(sys.argv[1]):
    m=re.match(r'sweep: (p\d+)-(\w+)',l)
    if m: cell=(m[2],int(m[1][1:])); continue
    m=re.match(r'\s+(\S+)\s+after itself mean=\s*([\d.]+) ms.*?\| after other mean=\s*([\d.]+) ms',l)
    if m and cell: T.setdefault(cell,{})[m[1]]=(float(m[2]),float(m[3]))
geo=lambda v: math.exp(st.mean(math.log(x) for x in v))
print('| corpus | placements | `main`, ms | prototype, ms | time ratio | lowest to highest | after another program |'); print('|---|---:|---:|---:|---:|---:|---:|')
for c in dict.fromkeys(k for k,_ in T):
    P=sorted(p for k,p in T if k==c)
    s=lambda p,arms,i: sum(T[(c,p)][a][i] for a in arms)/2
    M=[s(p,('main','main-again'),0) for p in P]; H=[s(p,('head','head-again'),0) for p in P]; r=[h/m for h,m in zip(H,M)]
    o=[s(p,('head','head-again'),1)/s(p,('main','main-again'),1) for p in P]
    print('| %s | %d | %.3f | %.3f | %.4f | %.4f to %.4f | %.4f |'%(c,len(P),st.mean(M),st.mean(H),geo(r),min(r),max(r),geo(o)))
