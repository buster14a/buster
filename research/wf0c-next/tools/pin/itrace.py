import os,sys,subprocess,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,c=sys.argv[1:3]; k=c.split(':')[0]; fl,un,cwd=m.args(k); d=f'/dev/shm/it/d.{b}.{c}'; os.makedirs(d,exist_ok=True); o=f'/dev/shm/it/{b}.{c}'
each=int(c.split(':')[1]) if ':' in c else 0; L=[un] if not each else [[u] for u in un[::max(1,len(un)//each)][:each]]; open(o,'wb').close()
for u in L:
    p=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/itrace.so','-o',o+'.1','--',f'{W}/bin/{b}/buster-cc']+fl+u+(['-o',d+'/out.o'] if cwd else []),cwd=cwd or d,capture_output=True,text=True)
    if p.returncode: print(c,p.returncode,p.stderr[-200:])
    open(o,'ab').write(open(o+'.1','rb').read()); os.remove(o+'.1')
print(c,os.path.getsize(o)>>20,'MB',p.stderr.strip()[-60:])
