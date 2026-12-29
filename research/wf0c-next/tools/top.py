#!/usr/bin/env python3
# top.py BUILD ROW [N]: a counted row's functions by share of its cycles
import os,importlib.util,sys
W=os.environ['WF_SCRATCH']
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
b,c=sys.argv[1:3]; n=int(sys.argv[3]) if len(sys.argv)>3 else 60
f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{c}'); T=cyc(t)
print('%s %s: %.2f Mcy, %.2fM instructions, %.1fK mispredicts'%(b,c,T/1e6,t[0]/1e6,t[4]/1e3)); s=0
L=sorted(f.items(),key=lambda x:-cyc(x[1]))
print(', '.join('%s %.1f (%.0fK %.1fK)'%(k.replace('wf_',''),100*cyc(v)/T,v[0]/1e3,v[4]/1e3) for k,v in L[:n]))
