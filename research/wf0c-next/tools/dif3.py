#!/usr/bin/env python3
# dif3.py BASE NEW ROW [N]: every function's difference: cycles by three prices, instructions, mispredictions, L1I misses
import os,sys,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,n,c=sys.argv[1:4]; N=int(sys.argv[4]) if len(sys.argv)>4 else 40
f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{c}'); g,u=m.load(f'{W}/bin/{n}/buster-cc',f'{W}/out/{n}.{c}')
P=lambda v:.235*v[0]+29.4*v[4]+10.5*v[5]; T=P(t); D={k:[g.get(k,[0]*8)[i]-f.get(k,[0]*8)[i] for i in range(8)] for k in set(f)|set(g)}
print('%s: %+.2f%%, instructions %+.2f%% of cycles, mispredictions %+.2f%%, L1I %+.2f%%'%(c,100*(P(u)-T)/T,23.5*(u[0]-t[0])/T,2940*(u[4]-t[4])/T,1050*(u[5]-t[5])/T))
for k,v in sorted(D.items(),key=lambda x:-abs(P(x[1])))[:N]: print('%+7.0fK %+6.2f%%  ins %+8.1fK misp %+6.2fK im %+6.2fK  %s'%(P(v)/1e3,100*P(v)/T,v[0]/1e3,v[4]/1e3,v[5]/1e3,k))
