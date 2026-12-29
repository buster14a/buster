#!/usr/bin/env python3
# bound.py DEBUG_BUILD BUILD ROW[:N]...: what a unit would cost if the declarations that nobody names weren't in its system headers. DEBUG_BUILD (made with
# -DWF_HX_DEBUG) lists the waiting declarations and those that were taken; the others are blanked out of a copy of the headers
import subprocess,sys,re,os,shutil,importlib.util
W=os.environ['WF_SCRATCH']; db,b=sys.argv[1:3]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
ROOTS=['/usr/lib/clang/23/include','/usr/include/x86_64-linux-gnu','/usr/include']
CC=f'{W}/bin/{b}/buster-cc'
def count(cc,fl,u,cwd,tag):
    o=f'{W}/out/bound.{tag}'
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',cc]+fl+[u,'-o',f'/dev/shm/bd{tag}.o'],capture_output=True,cwd=cwd)
    f,t=m.load(cc,o); return r.returncode,f,t,r.stderr[:200]
for a in sys.argv[3:]:
    c,_,n=a.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '.'
    A=[0,0]
    for u in (un[:1] if not n else un[::int(n)]):
        r=subprocess.run([f'{W}/bin/{db}/buster-cc','--demand-stats']+fl+[u,'-o',f'/dev/shm/bd{os.getpid()}.o'],capture_output=True,cwd=cwd).stderr.decode('latin-1')
        I=dict(re.findall('\x01I(\\d+)\x02(.*?)\x03',r,flags=re.S)); T=set(re.findall('\x01T(\\d+)\x03',r))
        used={I[t] for t in T if t in I}; blank={x for x in I.values() if x not in used}
        r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[u,'-o',f'/dev/shm/bd{os.getpid()}.o'],capture_output=True,text=True,cwd=cwd)
        F=sorted({q.replace('/usr/lib/llvm-23/lib/clang','/usr/lib/clang') for q in re.findall(r'= \d+<([^>]+)>',r.stderr) if os.path.isfile(q) and q.startswith('/usr')})
        tag=f'{c}{os.getpid()}'; res=[]; hits=0
        for mode in ('same','less'):
            dst=f'/dev/shm/hh/bd_{tag}_{mode}'
            if os.path.exists(dst): shutil.rmtree(dst)
            for f in F:
                root=max((q for q in ROOTS if f.startswith(q+'/')),key=len,default=None)
                if root is None: continue
                t=open(f,encoding='latin-1').read(); o=dst+'/'+str(ROOTS.index(root))+f[len(root):]
                if mode=='less':
                    for x in sorted(blank,key=len,reverse=True):
                        k=t.count(x)
                        if k: hits+=k; t=t.replace(x,'\n'*x.count('\n'))
                os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'w',encoding='latin-1').write(t)
            g=[]; i=0
            while i<len(fl):
                if fl[i]=='-isystem' and fl[i+1].startswith('/usr'): i+=2; continue
                if fl[i].startswith('-I/usr'): i+=1; continue
                g.append(fl[i]); i+=1
            if '-nostdinc' not in g: g.append('-nostdinc')
            for k in range(3): g+=['-isystem',f'{dst}/{k}']
            res.append(count(CC,g,u,cwd,tag+mode)); 
        (r0,f0,t0,e0),(r1,f1,t1,e1)=res; A[0]+=cyc(t0); A[1]+=cyc(t1)
        if not n: 
            print(c,'exit',r0,r1,'items',len(I),'taken',len(T),'blanked',hits,'%.2f -> %.2f Mcy (%.1f%%), %.2f -> %.2fM instructions, %.1f -> %.1fK mispredicts'%(cyc(t0)/1e6,cyc(t1)/1e6,100*(cyc(t1)/cyc(t0)-1),t0[0]/1e6,t1[0]/1e6,t0[4]/1e3,t1[4]/1e3),e1.decode('latin-1')[:200] if r1 else '')
            D=sorted(((cyc(f1.get(k,[0]*8))-cyc(f0.get(k,[0]*8)),k) for k in set(f0)|set(f1)))[:22]; print('   '+', '.join('%s %.0fK'%(k.replace('wf_',''),d/1e3) for d,k in D))
    if n: print(c,'%d files: %.2f -> %.2f Mcy (%.1f%%)'%(len(un[::int(n)]),A[0]/1e6,A[1]/1e6,100*(A[1]/A[0]-1)))
