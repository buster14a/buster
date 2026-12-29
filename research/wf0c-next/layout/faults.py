#!/usr/bin/env python3
# faults.py NAME...: page faults a process, those of the image and all, mean over units that wf_layout didn't train on, over an existing object
import sys,os,subprocess,glob,shutil
from concurrent.futures import ThreadPoolExecutor
W=os.environ['WF0C']; PERF=glob.glob('/usr/lib/linux-tools/*/perf')[0]; r=lambda c,e:[x.decode() for x in open(f'{W}/args/{c}.{e}','rb').read().split(b'\0')[:-1]]
def one(n):
    d=f'/dev/shm/fl.{os.getpid()}.{n}'; os.makedirs(d); cc=d+'/cc'; shutil.copy(f'{W}/bin/{n}/buster-cc',cc); out=[]
    bss=next(int(l.split(']')[1].split()[2],16) for l in subprocess.run(['readelf','-SW',cc],capture_output=True,text=True).stdout.split('\n') if ' .bss ' in l)
    for c,k in (('ctest220',27),('musl1336',167),('lua33',8)):
        im=al=t=0
        for u in r(c,'units')[1::k]:
            a=[cc]+r(c,'flags')+[u]; subprocess.run(a,cwd=d,capture_output=True); subprocess.run(a,cwd=d,capture_output=True)
            subprocess.run([PERF,'record','-q','-e','page-faults:u','-c','1','-d','-o',d+'/pf']+a,cwd=d,capture_output=True)
            L=[l.split() for l in subprocess.run([PERF,'script','-i',d+'/pf','-F','comm,addr'],cwd=d,capture_output=True,text=True).stdout.split('\n') if l.strip()]
            L=[int(p[-1],16) for p in L if p[0]=='cc']; im+=sum(a<bss for a in L); al+=len(L); t+=1
        out.append('%s %.1f of %.1f'%(c,im/t,al/t))
    shutil.rmtree(d); return '%-6s image faults of all: %s'%(n,'; '.join(out))
with ThreadPoolExecutor(4) as p:
    for s in p.map(one,sys.argv[1:]): print(s,flush=True)
