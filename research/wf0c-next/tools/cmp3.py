#!/usr/bin/env python3
# cmp3.py BASE NEW ROW...: a counted row's change by three prices (.235 an instruction, 29.4 a misprediction, 10.5 an L1I miss) and by two
import sys,os,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,n=sys.argv[1:3]; P=lambda v:.235*v[0]+29.4*v[4]+10.5*v[5]; Q=lambda v:.19*v[0]+43*v[4]
for c in sys.argv[3:]:
    f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{c}'); g,u=m.load(f'{W}/bin/{n}/buster-cc',f'{W}/out/{n}.{c}')
    D=sorted(((P(g.get(k,[0]*8))-P(f.get(k,[0]*8)),k) for k in set(f)|set(g)),key=lambda x:-abs(x[0]))[:6]
    print('%-11s %7.2f Mcy, %+.2f%% (two prices %+.2f%%), ins %+.2f%%, misp %+.2f%%, L1I %+.2f%% | '%(c,P(u)/1e6,100*(P(u)/P(t)-1),100*(Q(u)/Q(t)-1),100*(u[0]/t[0]-1),100*(u[4]/t[4]-1),100*(u[5]/t[5]-1))+', '.join('%s %+.0fK'%(k.replace('wf_','')[:24],d/1e3) for d,k in D))
