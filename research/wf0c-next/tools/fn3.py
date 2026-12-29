#!/usr/bin/env python3
# fn3.py BUILD PMUFILE [N]: functions by three prices (.235 an instruction, 29.4 a misprediction, 10.5 an L1I miss), with their executions of the entry block
import sys,os,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
f,t=m.load(f'{W}/bin/{sys.argv[1]}/buster-cc',sys.argv[2]); P=lambda v:.235*v[0]+29.4*v[4]+10.5*v[5]; T=P(t); n=int(sys.argv[3]) if len(sys.argv)>3 else 60
print('%.0fK cycles, %d functions run; %.0f%% instructions, %.0f%% mispredictions, %.0f%% L1I'%(T/1e3,len(f),23.5*t[0]/T,2940*t[4]/T,1050*t[5]/T))
c=0
for i,(k,v) in enumerate(sorted(f.items(),key=lambda x:-P(x[1]))[:n]):
    c+=P(v); print('  %-40s %5.2f%% (%4.1f%%) ins %7.1fK misp %5.2fK im %5.2fK'%(k,100*P(v)/T,100*c/T,v[0]/1e3,v[4]/1e3,v[5]/1e3))
