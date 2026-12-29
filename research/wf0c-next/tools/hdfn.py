#!/usr/bin/env python3
# hdfn.py BUILD ROW HEADER: what the declarations of one system header of a row cost by function, behind the headers before it: as it is and
# with its directives only
import subprocess,sys,os,importlib.util
W=os.environ['WF_SCRATCH']; b,c,h=sys.argv[1:4]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
CC=f'{W}/bin/{b}/buster-cc'; z=[0]*8
def run(text,mode):
    d=f'/dev/shm/hh/strip_{c}_{mode}'; t=f'{os.getpid()}'; f=f'/dev/shm/hh/fn_{t}.c'; open(f,'w').write(text); o=f'{W}/out/fn.{t}'
    if os.path.exists(o): os.remove(o)
    subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC,'-w','-c','-nostdinc','-isystem',d+'/0','-isystem',d+'/1','-isystem',d+'/2',f,'-o',f'/dev/shm/yf{t}.o'],capture_output=True)
    r=m.load(CC,o)[0]; os.remove(o); return r
L=[l for l in open(f'/dev/shm/hh/only_{c}.c').read().split('\n') if l.startswith('#include')]; k=L.index('#include <%s>'%h)
pre='#define _GNU_SOURCE\n'+'\n'.join(L[:k])+'\n'; full=pre+L[k]+'\n'
a,b0=run(full,'same'),run(pre,'same'); d,e=run(full,'dir'),run(pre,'dir')
D={n:[(a.get(n,z)[i]-b0.get(n,z)[i])-(d.get(n,z)[i]-e.get(n,z)[i]) for i in range(8)] for n in set(a)|set(b0)|set(d)|set(e)}
T=sum(cyc(v) for v in D.values()); print(h,'declarations %.0f Kcy'%(T/1e3))
print('  '+', '.join('%s %.0fKcy (%.0fK %.1fK)'%(n.replace('wf_',''),cyc(v)/1e3,v[0]/1e3,v[4]/1e3) for n,v in sorted(D.items(),key=lambda x:-cyc(x[1]))[:26]))
