#!/usr/bin/env python3
# marksrun.py BUILD ROW...: costs by directive line of a batch row (build with marks), into out/marks.ROW; read them with marks.py
import os,sys,subprocess,importlib.util,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def one(c):
    fl,un,cwd=m.args(c); d=f'/dev/shm/mr.{c}'; os.makedirs(d,exist_ok=True)
    p=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/marks.so','-o',f'{W}/out/marks.{c}','--',f'{W}/bin/{sys.argv[1]}/buster-cc']+fl+un+(['-o',d+'/out.o'] if cwd else []),cwd=cwd or d,capture_output=True,text=True); return c,p.returncode,(p.stdout+p.stderr)[-300:]
with cf.ThreadPoolExecutor(4) as ex:
    for r in ex.map(one,sys.argv[2:]): print(*r)
