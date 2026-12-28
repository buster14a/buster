#!/usr/bin/env python3
# armtable.py OUT ARM...: arms.sh's counts, each arm against the first
import sys,collections,statistics as st
V=collections.defaultdict(list); C=[]
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)>=4 and p[0]!='failed': V[(p[0],p[1],p[2])].append(float(p[3])); C+=[p[0]] if p[0] not in C else []
A=sys.argv[2:]
for c in C:
    m=lambda b,e: st.mean(V[(c,b,e)]); T=[m(b,'cycles:u')+m(b,'cycles:k') for b in A]
    print('%-9s'%c+'  '.join('%s %.3f M (%.3f) u %.2f k %.2f f %.0f'%(b,t/1e6,t/T[0],m(b,'cycles:u')/1e6,m(b,'cycles:k')/1e6,m(b,'page-faults')) for b,t in zip(A,T)))
