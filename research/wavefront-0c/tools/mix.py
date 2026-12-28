import sys,os,subprocess
S='/tmp/claude-0/s/744440734721/scratchpad'; sys.path.insert(0,S+'/tools'); import spmu
b=sys.argv[1]; R={}
for c in sys.argv[2:]:
    fl,un,cwd=spmu.args(c); d='/dev/shm/mix.'+c; os.makedirs(d,exist_ok=True); o=f'{S}/out/mix.{c}'
    r=subprocess.run([S+'/sde/kit/pinkit/pin','-t',S+'/pmu/obj-intel64/mix.so','-eng',str(0xc00000),'-engsz','420032','-o',o,'--',b]+fl+un+(['-o',d+'/o.o'] if cwd else []),cwd=cwd or d,capture_output=True)
    if r.returncode: print(c,r.stderr[-300:]); continue
    R[c]=dict((l.rsplit('\t',1)[0],int(l.rsplit('\t',1)[1])) for l in open(o))
k=list(next(iter(R.values())))
print('%-28s'%'% of instructions',*['%9s'%c for c in R])
for x in k[1:]: print('%-28s'%x,*['%9.2f'%(100*R[c][x]/R[c]['total']) for c in R])
