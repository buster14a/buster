#!/usr/bin/env python3
# hdreach.py BUILD ROW: each top-level system header of a row alone: its cycles, with its declarations and with its directives only
import subprocess,sys,re,os,importlib.util
W=os.environ['WF_SCRATCH']; b,c=sys.argv[1:3]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
CC=f'{W}/bin/{b}/buster-cc'; fl=[x.decode() for x in open(f'{W}/args/{c}.flags','rb').read().split(b'\0')[:-1]]
fl=[x for x in fl if not x.startswith('/usr') and x!='-isystem' and not x.startswith('-I') and x!='-nostdinc']+['-nostdinc']
def count(text,d,tag):
    f=f'/dev/shm/hh/each_{tag}.c'; open(f,'w').write(text); o=f'{W}/out/each.{tag}'
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+fl+['-isystem',d+'/0','-isystem',d+'/1','-isystem',d+'/2',f,'-o',f'/dev/shm/ye{tag}.o'],capture_output=True)
    return cyc(m.load(CC,o)[1])
L=[l for l in open(f'/dev/shm/hh/only_{c}.c').read().split('\n') if l.startswith('#include')]
pre='#define _GNU_SOURCE\n'; last=[count(pre,f'/dev/shm/hh/strip_{c}_same',c+'s'),count(pre,f'/dev/shm/hh/strip_{c}_dir',c+'d')]
R=[]
for l in L:
    pre+=l+'\n'; now=[count(pre,f'/dev/shm/hh/strip_{c}_same',c+'s'),count(pre,f'/dev/shm/hh/strip_{c}_dir',c+'d')]
    R.append((now[0]-last[0],now[1]-last[1],l)); last=now
for a,d,l in sorted(R,key=lambda x:-(x[0]-x[1])): print('%-32s %7.0f Kcy, directives only %6.0f, declarations %6.0f'%(l[9:],a/1e3,d/1e3,(a-d)/1e3))
