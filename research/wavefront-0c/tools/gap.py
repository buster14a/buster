#!/usr/bin/env python3
# gap.py BIN OUT MAIN ORACLE FIRST EMPTY [n]: what a build spends beyond the legal floor of headers (oracle + first readings - an empty process), by function
import sys,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import spmu
b,o,m,B,H,E=sys.argv[1:7]; n=int(sys.argv[7]) if len(sys.argv)>7 else 40
f,t=spmu.load(b,o); x=[spmu.load(m,q) for q in (B,H,E)]
fl=lambda k: [x[0][0].get(k,[0]*8)[i]+x[1][0].get(k,[0]*8)[i]-x[2][0].get(k,[0]*8)[i] for i in range(8)]
T=[x[0][1][i]+x[1][1][i]-x[2][1][i] for i in range(8)]
print('build ins %.2fM misp %.1fK l1i %.1fK model %.2fMcy; floor ins %.2fM misp %.1fK l1i %.1fK model %.2fMcy; gap %.2fM ins %.2fMcy'%(t[0]/1e6,t[4]/1e3,t[5]/1e3,spmu.cost(t)/1e6,T[0]/1e6,T[4]/1e3,T[5]/1e3,spmu.cost(T)/1e6,(t[0]-T[0])/1e6,(spmu.cost(t)-spmu.cost(T))/1e6))
K=set(f)|set(x[0][0])|set(x[1][0]); d={k:[f.get(k,[0]*8)[i]-fl(k)[i] for i in range(8)] for k in K}
for k,v in sorted(d.items(),key=lambda z:-abs(spmu.cost(z[1])))[:n]: print('%+7.3fMcy ins %+7.3fM misp %+6.1fK l1i %+6.1fK  %s'%(spmu.cost(v)/1e6,v[0]/1e6,v[4]/1e3,v[5]/1e3,k))
