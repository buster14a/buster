#!/usr/bin/env python3
# marks.py FILE [N]: directive lines by what they cost (three prices), and by kind
import sys,re,collections
L=[]
for l in open(sys.argv[1],errors='replace'):
    p=l.rstrip('\n').split(' ',4); L.append((.235*int(p[0])+29.4*int(p[1])+10.5*int(p[2]),int(p[3]),int(p[0]),int(p[1]),p[4]))
T=sum(x[0] for x in L); print('%.0fK cycles behind marks'%(T/1e3)); K=collections.defaultdict(lambda:[0,0,0])
for c,n,i,m,t in L:
    q=re.match(r'#\s*(\w*)',t); k=q.group(1) if q else t; K[k][0]+=c; K[k][1]+=n; K[k][2]+=m
for k,(c,n,m) in sorted(K.items(),key=lambda x:-x[1][0])[:14]: print('  %-26s %5.1f%% %6d times %7.0f cycles each, %.2f mispredictions'%(k,100*c/T,n,c/n,m/n))
for c,n,i,m,t in sorted(L,reverse=True)[:int(sys.argv[2]) if len(sys.argv)>2 else 40]: print('%7.0f cycles, %3d times, %6d instructions, %3d mispredictions: %s'%(c,n,i,m,t[:130]))
