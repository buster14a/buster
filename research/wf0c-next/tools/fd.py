#!/usr/bin/env python3
# fd.py OLD NEW ROW [N]: how the instructions and mispredicts of each function differ between two counted builds (out/BUILD.ROW)
import os,importlib.util,sys
W=os.environ['WF_SCRATCH']
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
a,b,c=sys.argv[1:4]; n=int(sys.argv[4]) if len(sys.argv)>4 else 40
A,ta=m.load(f'{W}/bin/{a}/buster-cc',f'{W}/out/{a}.{c}'); B,tb=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{c}')
print('%s: %.2f -> %.2f Mcy (0.19 ins + 43 misp), %.2f -> %.2f M instructions, %.1f -> %.1f K mispredicts'%(c,cyc(ta)/1e6,cyc(tb)/1e6,ta[0]/1e6,tb[0]/1e6,ta[4]/1e3,tb[4]/1e3))
D=[]
for f in set(A)|set(B):
    x=A.get(f,[0]*8); y=B.get(f,[0]*8); D.append((cyc(y)-cyc(x),f,y[0]-x[0],y[4]-x[4],y[0],y[4]))
D.sort(key=lambda x:-abs(x[0]))
print('  '+', '.join('%s %+.0fKcy (%+.0fK %+.1fK, now %.0fK %.1fK)'%(f.replace('wf_',''),d/1e3,i/1e3,p/1e3,ni/1e3,np/1e3) for d,f,i,p,ni,np in D[:n]))
