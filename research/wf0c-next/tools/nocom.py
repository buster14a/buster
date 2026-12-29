#!/usr/bin/env python3
# nocom.py BUILD ROW...: bounds on a unit's own text: without comments (their newlines stay), and also without blank lines and indentation
import subprocess,sys,re,os,shutil,importlib.util
W=os.environ['WF_SCRATCH']; b=sys.argv[1]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
CC=f'{W}/bin/{b}/buster-cc'
R=re.compile(rb'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',re.S)
def f(x):
    s=x.group(0)
    return s if s[:1] in b'"\'' else (b' '+b'\n'*s.count(b'\n') if s[:2]==b'/*' else b'')
for c in sys.argv[2:]:
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; u=rd('units').split(b'\0')[0].decode(); cwd=rd('cwd').decode() or '.'
    r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[u,'-o',f'/dev/shm/nc{os.getpid()}.o'],capture_output=True,text=True,cwd=cwd).stderr
    F=sorted({q for q in re.findall(r'= \d+<([^>]+)>',r) if os.path.isfile(q) and not q.startswith('/usr') and q.endswith(('.c','.h','.inc','.cpp'))})
    base=None
    for mode in ('same','nocom','tight'):
        d=f'/dev/shm/nc_{c}_{os.getpid()}_{mode}'; shutil.rmtree(d,ignore_errors=True); n=0
        for q in F:
            t=open(q,'rb').read()
            if mode!='same': t=R.sub(f,t)
            if mode=='tight': t=re.sub(rb'\n[ \t]+',b'\n',re.sub(rb'[ \t]+\n',b'\n',t)); t=re.sub(rb'\n{2,}',b'\n',t)
            o=d+q; os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'wb').write(t); n+=len(t)
        g=[re.sub(r'^(-I|-iquote|-include)(/(?!usr).*)$',lambda x:x.group(1)+d+x.group(2),x) for x in fl]
        up=u if u.startswith('/') else os.path.normpath(os.path.join(cwd,u))
        o=f'{W}/out/nc.{os.getpid()}'
        if os.path.exists(o): os.remove(o)
        r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+g+[d+up,'-o',f'/dev/shm/nc{os.getpid()}.o'],capture_output=True,cwd=d+(cwd if cwd.startswith('/') else ''))
        a,t=m.load(CC,o); base=base or (cyc(t),a)
        D=sorted(((cyc(a.get(k,[0]*8))-cyc(base[1].get(k,[0]*8)),k) for k in set(a)|set(base[1])))[:8]
        print('%-8s %-6s exit %d %5.2f MB own text, %.2f Mcy (%+.1f%%)  '%(c,mode,r.returncode,n/1e6,cyc(t)/1e6,100*(cyc(t)/base[0]-1)),', '.join('%s %.0fK'%(k.replace('wf_',''),x/1e3) for x,k in D) if mode!='same' else '',flush=True)
        shutil.rmtree(d,ignore_errors=True)
