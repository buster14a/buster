#!/usr/bin/env python3
# calls.py BUILD ROW [TOP]: functions by modelled cycles with their calls, instructions, mispredictions and L1I misses a call
import sys,os; W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu,bisect
b,row=sys.argv[1:3]; top=int(sys.argv[3]) if len(sys.argv)>3 else 80; exe=f'{W}/bin/{b}/buster-cc'; o=f'{W}/out/{b}.{row}.h'; f,t=spmu.load(exe,o); A,N=spmu.syms(exe); at=dict(zip(N,A)); calls={}
for l in open(o):
    q=l.split(); a=int(q[0],16); i=bisect.bisect_right(A,a)-1
    if A[i]==a: calls[N[i]]=calls.get(N[i],0)+int(q[4])
cy=lambda v:0.235*v[0]+29.4*v[4]+10.5*v[5]; T=cy(t)
for n,v in sorted(f.items(),key=lambda x:-cy(x[1]))[:top]:
    c=calls.get(n,0) or 1; print('%5.2f%% %8.0fK ins %8d calls  %7.0f ins %5.2f misp %5.1f l1i  %6.0f cy  %s'%(100*cy(v)/T,v[0]/1e3,c,v[0]/c,v[4]/c,v[5]/c,cy(v)/c,n.replace('wf_','')))
