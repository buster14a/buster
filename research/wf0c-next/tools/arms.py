#!/usr/bin/env python3
# arms.py RES ARM...: medians of each row for the arms: ms, user and kernel Mcycles, M instructions, K mispredictions, K L1I misses, faults
import sys,collections,statistics as st
R=collections.defaultdict(lambda:collections.defaultdict(list)); w=sys.argv[2:]
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)>=11: R[p[0]][p[2]].append([float(x) for x in p[4:11]])
print('%-12s %-2s %9s %8s %8s %8s %8s %8s %7s'%('row','','wall ms','user M','kern M','ins M','misp K','l1i K','faults'))
for r,D in R.items():
    for a in w:
        v=[st.median(c) for c in zip(*D[a])]; print('%-12s %-2s %9.3f %8.2f %8.2f %8.2f %8.1f %8.1f %7.0f'%(r,a,v[0]/1e6,v[1]/1e6,v[2]/1e6,v[3]/1e6,v[4]/1e3,v[5]/1e3,v[6]))
