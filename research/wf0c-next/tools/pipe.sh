#!/bin/bash
# pipe.sh NAME [TILE]: buster-wf of NAME with --wf-pipe on every corpus against buster-cc of BASE (mn3)
. /root/w.env; n=$1; t=$2
for c in shell sqlite3 radbin lnk raddbg lua33 ctest220 musl1336; do python3 - $n $c "$t" <<'E'
import os,sys,subprocess,hashlib
W=os.environ['WF_SCRATCH']; n,c,t=sys.argv[1:4]; r=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
fl=[x.decode() for x in r('flags').split(b'\0')[:-1]]; un=[x.decode() for x in r('units').split(b'\0')[:-1]]; cwd=r('cwd').decode() or '/dev/shm'
bad=0; k=0; E=''
for u in (un[:1] if len(un)<2 else un[::max(1,len(un)//60)]):
    H=[]
    for b,x in ((f'{W}/bin/mn3/buster-cc',[]),(f'{W}/bin/{n}/buster-wf',['--wf-pipe']+(['--tile-target',t] if t else []))):
        o=f'/dev/shm/pipe.{os.getpid()}.o'
        if os.path.exists(o): os.remove(o)
        p=subprocess.run([b]+x+fl+[u,'-o',o],cwd=cwd,capture_output=True)
        H.append((p.returncode,hashlib.md5(open(o,'rb').read()).hexdigest() if os.path.exists(o) else None)); e=p.stderr[-120:]
    k+=1
    if H[0]!=H[1]: bad+=1; E=E or (u.split('/')[-1]+' '+str(H)+' '+e.decode(errors='replace'))
print(n,c,t,'%d files, %d differ'%(k,bad),E)
E
done
