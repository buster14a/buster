#!/usr/bin/env python3
# kindsrun.py BUILD ROW...: costs by kind of directive line and function of a batch row (build with marks), into out/kinds.ROW; read them with kinds.py
import os,sys,subprocess,importlib.util,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def one(c):
    fl,un,cwd=m.args(c); d=f'/dev/shm/mr.{c}'; os.makedirs(d,exist_ok=True)
    p=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/kinds.so','-o',f'{W}/out/kinds.{c}','--',f'{W}/bin/{sys.argv[1]}/buster-cc']+fl+un+(['-o',d+'/out.o'] if cwd else []),cwd=cwd or d,capture_output=True,text=True); return c,p.returncode,(p.stdout+p.stderr)[-300:]
with cf.ThreadPoolExecutor(4) as ex:
    for r in ex.map(one,sys.argv[2:]): print(*r)
