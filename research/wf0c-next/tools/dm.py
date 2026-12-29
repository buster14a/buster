#!/usr/bin/env python3
# dm.py BUILD ROW [N]: the functions with the most data misses by the model (no prefetcher in it): L1D misses, L2 misses, and both for a hundred instructions
import os,sys,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,c=sys.argv[1:3]; n=int(sys.argv[3]) if len(sys.argv)>3 else 30
f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{c}')
print('%s %s: %.0fK L1D misses, %.0fK L2 misses, %.1fM instructions'%(b,c,t[6]/1e3,t[7]/1e3,t[0]/1e6)); print('%-36s %8s %8s %8s %8s'%('function','L2 K','L1D K','L2 %','ins K'))
for k,v in sorted(f.items(),key=lambda x:-(x[1][7]*50+x[1][6]*10))[:n]: print('%-36s %8.1f %8.1f %8.1f %8.0f'%(k.replace('wf_',''),v[7]/1e3,v[6]/1e3,100*v[7]/t[7],v[0]/1e3))
