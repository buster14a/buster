#!/usr/bin/env python3
# table.py RESULTS... [--base ARM]: medians a row and arm; ratios of the base arm's time over the arm's, paired by round (geometric mean of rounds' ratios).
import sys,collections,math,statistics as s
a=[x for x in sys.argv[1:] if not x.startswith('--')]; base=[x.split('=')[1] for x in sys.argv[1:] if x.startswith('--base=')]
R=collections.OrderedDict(); arms=[]
for n,f in enumerate(a):
    for l in open(f):
        p=l.split()
        if len(p)!=11: continue
        k=(p[0],p[2]); R.setdefault(p[0],collections.OrderedDict()).setdefault((n,int(p[1])),{})[p[2]]=[float(x) for x in p[4:]]
        if p[2] not in arms: arms.append(p[2])
b=base[0] if base else arms[0]
print('%-12s %-10s %9s %8s %8s %8s %8s %8s %7s | %s'%('row','arm','ms','Mcy:u','Mcy:k','Mins:u','Kbm:u','Kl1i:u','faults','time/%s  cyc/%s'%(b,b)))
G=collections.defaultdict(list)
for row,rs in R.items():
    for arm in arms:
        v=[x[arm] for x in rs.values() if arm in x]
        if not v: continue
        m=[s.median(c) for c in zip(*v)]
        q=[math.log(x[b][0]/x[arm][0]) for x in rs.values() if arm in x and b in x]; c=[math.log((x[b][1]+x[b][2])/(x[arm][1]+x[arm][2])) for x in rs.values() if arm in x and b in x and x[arm][1]]
        qm=s.median(q) if q else 0; se=(statistics_se(q) if False else (s.pstdev(q)/math.sqrt(len(q)) if len(q)>1 else 0))
        G[arm].append(qm)
        print('%-12s %-10s %9.3f %8.2f %8.2f %8.2f %8.1f %8.1f %7d | %.4fx ±%.4f  %.4fx  n=%d'%(row,arm,m[0]/1e6,m[1]/1e6,m[2]/1e6,m[3]/1e6,m[4]/1e3,m[5]/1e3,m[6],math.exp(qm),1.65*se,math.exp(s.median(c)) if c else 0,len(v)))
for arm in arms: print('geomean %-10s %.4fx over %d rows'%(arm,math.exp(sum(G[arm])/len(G[arm])),len(G[arm])))
