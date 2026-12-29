#!/usr/bin/env python3
# t.py RESULTS... [--base=ARM]: a short table: a row for each corpus, the base's ms, and each arm's speedup over it with its 90% interval (medians of the rounds' ratios)
import sys,collections,math,statistics as s,random
a=[x for x in sys.argv[1:] if not x.startswith('--')]; base=[x.split('=')[1] for x in sys.argv[1:] if x.startswith('--base=')]
R=collections.OrderedDict(); arms=[]
for n,f in enumerate(a):
    for l in open(f):
        p=l.split()
        if len(p)!=11: continue
        R.setdefault(p[0],collections.OrderedDict()).setdefault((n,int(p[1])),{})[p[2]]=[float(x) for x in p[4:]]
        if p[2] not in arms: arms.append(p[2])
b=base[0] if base else sorted(arms)[0]; o=[b]+sorted(x for x in arms if x!=b)
print('%-12s %9s %7s  '%('row',b+' ms','faults')+'  '.join('%-24s'%x for x in o[1:])); G={x:[] for x in o}; random.seed(1)
for row,rs in R.items():
    line='%-12s %9.3f %7d  '%(row,s.median(x[b][0] for x in rs.values() if b in x)/1e6,s.median(x[b][6] for x in rs.values() if b in x)); n=0
    for x in o[1:]:
        q=[math.log(r[b][0]/r[x][0]) for r in rs.values() if b in r and x in r]
        if not q: line+='%-24s  '%'-'; continue
        n=len(q); m=s.median(q); B=sorted(s.median(random.choices(q,k=n)) for _ in range(400)); G[x].append(m); f=s.median(r[x][6] for r in rs.values() if x in r)
        line+='%.4f [%.3f %.3f] %-5d '%(math.exp(m),math.exp(B[20]),math.exp(B[379]),f)
    print(line+'n=%d'%n)
print('%-12s %9s %7s  '%('geomean','','')+'  '.join('%-24.4f'%math.exp(sum(G[x])/len(G[x])) for x in o[1:]))
