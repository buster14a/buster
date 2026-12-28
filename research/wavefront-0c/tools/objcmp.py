#!/usr/bin/env python3
# objcmp.py BIN CORPUS...: compiles each corpus as one batch with the pinned base and with BIN, and compares the objects byte for byte.
import sys,os,subprocess,shutil,filecmp
S='/tmp/claude-0/s/744440734721/scratchpad'
args=os.environ.get('SPMU_ARGS',S+'/args')
base=S+'/base/buster-cc'
def rd(p): 
    b=open(p,'rb').read().split(b'\0'); return [x for x in b if x]
def run(bin,c,out,extra=[]):
    shutil.rmtree(out,ignore_errors=True); os.makedirs(out)
    fl=rd(f'{args}/{c}.flags'); un=rd(f'{args}/{c}.units'); cwd=None
    if os.path.exists(f'{args}/{c}.cwd'): cwd=open(f'{args}/{c}.cwd').read().strip() or None
    cmd=[bin.encode()]+[e.encode() for e in extra]+fl+un
    wd=out
    if cwd: wd=cwd; cmd+=[b'-o',(out+'/out.o').encode()]
    r=subprocess.run(cmd,cwd=wd,capture_output=True)
    return r
bin=sys.argv[1]
extra=os.environ.get('BIN_FLAGS','').split()
for c in sys.argv[2:]:
    b0='/dev/shm/oc.base.'+c; b1='/dev/shm/oc.new.'+c
    r0=run(base,c,b0); r1=run(bin,c,b1,extra)
    n0=sorted(os.listdir(b0)); n1=sorted(os.listdir(b1))
    diff=[f for f in n0 if f in n1 and not filecmp.cmp(b0+'/'+f,b1+'/'+f,shallow=False)]
    print(f'{c}: base exit {r0.returncode} new exit {r1.returncode}; objects {len(n0)} / {len(n1)}; differ {len(diff)} {diff[:8]}; missing {[f for f in n0 if f not in n1][:4]}')
    if r1.returncode or r1.stderr: print('   ',r1.stderr.decode(errors="replace")[:600])
