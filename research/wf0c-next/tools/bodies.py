#!/usr/bin/env python3
# bodies.py KEPT_BUILD BUILD ROW[:N]...: what a unit would cost if the bodies of the functions that it holds back and never uses weren't in its files.
# KEPT_BUILD prints \1N<tokens> <name>\2 for each such function and \1U... for the used ones. The files are copied, the bodies become {}.
import subprocess,sys,re,os,shutil,importlib.util
W=os.environ['WF_SCRATCH']; kb,b=sys.argv[1:3]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
CC=f'{W}/bin/{b}/buster-cc'
def count(fl,u,cwd,tag):
    o=f'{W}/out/bodies.{tag}'
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+fl+[u,'-o',f'/dev/shm/by{tag}.o'],capture_output=True,cwd=cwd)
    f,t=m.load(CC,o); return r.returncode,f,t,r.stderr[:200]
tok=re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[{}]|\n[ \t]*#',re.S)
def blank(t,names):
    # function bodies at file scope: ident ( ... ) { ... }, by the braces outside of comments and quotes
    out=[]; last=0; n=0; d=0; start=0; size=0; cur=None; hasdir=False
    for x in tok.finditer(t):
        c=x.group(0)
        if c=='{':
            if d==0:
                h=t[max(0,x.start()-3000):x.start()]; h2=re.sub(r'/\*.*?\*/|//[^\n]*',' ',h,flags=re.S).rstrip(); cur=None
                if h2.endswith(')'):
                    k=len(h2)-1; q=0
                    while k>=0:
                        q+=(h2[k]==')')-(h2[k]=='(')
                        if q==0: break
                        k-=1
                    y=re.search(r'([A-Za-z_]\w*)\s*$',h2[:max(k,0)]); cur=y.group(1) if y else None
                start=x.end(); hasdir=False
            d+=1
        elif c=='}':
            d=max(0,d-1)
            if d==0 and cur in names and not hasdir:
                out.append(t[last:start]); last=x.start(); n+=1; size+=x.start()-start
        elif c[0]=='\n': hasdir=True
    out.append(t[last:]); return ''.join(out),n,size
for a in sys.argv[3:]:
    c,_,n=a.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '/'
    A=[0,0]; TXT=0; NB=0
    for u in (un[:1] if not n else un[::int(n)]):
        tag=f'{c}{os.getpid()}'
        r=subprocess.run([f'{W}/bin/{kb}/buster-cc']+fl+[u,'-o',f'/dev/shm/by{tag}.o'],capture_output=True,cwd=cwd).stderr.decode('latin-1')
        no={x.split(' ',1)[1] for x in re.findall('\x01N(.*?)\x02',r)}; us={x.split(' ',1)[1] for x in re.findall('\x01U(.*?)\x02',r)}; no-=us
        r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[u,'-o',f'/dev/shm/by{tag}.o'],capture_output=True,text=True,cwd=cwd)
        F=sorted({os.path.realpath(q) for q in re.findall(r'= \d+<([^>]+)>',r.stderr) if os.path.isfile(q) and not q.startswith('/dev/')})
        res=[]
        for mode in ('same','less'):
            dst=f'/dev/shm/hh/by_{tag}_{mode}'
            if os.path.exists(dst): shutil.rmtree(dst)
            for f in F:
                t=open(f,encoding='latin-1').read(); o=dst+f
                if mode=='less' and re.search(os.environ.get('ONLY',''),f): t,k,z=blank(t,no); NB+=k; TXT+=z
                os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'w',encoding='latin-1').write(t)
            def mv(p,base=cwd):
                q=os.path.realpath(os.path.join(base,p)); return dst+q
            g=[]; i=0
            while i<len(fl):
                if fl[i]=='-isystem': g+=['-isystem',mv(fl[i+1])]; i+=2; continue
                if fl[i].startswith('-I'): g.append('-I'+mv(fl[i][2:])); i+=1; continue
                g.append(fl[i]); i+=1
            if '-nostdinc' not in g:
                g.append('-nostdinc')
                for d in ('/usr/lib/clang/23/include','/usr/include/x86_64-linux-gnu','/usr/include'): g+=['-isystem',mv(d)]
            os.makedirs(dst+os.path.realpath(cwd),exist_ok=True)
            res.append(count(g,mv(u),dst+os.path.realpath(cwd),tag+mode))
            if os.environ.get('KEEP'): open(f'/dev/shm/hh/by_{c}_{mode}.args','w').write('\n'.join([dst+os.path.realpath(cwd)]+g+[mv(u)]))
            else: shutil.rmtree(dst)
        (r0,f0,t0,e0),(r1,f1,t1,e1)=res; A[0]+=cyc(t0); A[1]+=cyc(t1)
        if not n:
            print(c,'exit',r0,r1,'unused',len(no),'bodies blanked',NB,'with %.0f KB'%(TXT/1e3),'%.2f -> %.2f Mcy (%.1f%%), %.2f -> %.2fM instructions, %.1f -> %.1fK mispredicts'%(cyc(t0)/1e6,cyc(t1)/1e6,100*(cyc(t1)/cyc(t0)-1),t0[0]/1e6,t1[0]/1e6,t0[4]/1e3,t1[4]/1e3),(e0+e1).decode('latin-1')[:300] if r1 or r0 else '')
            D=sorted(((cyc(f1.get(k,[0]*8))-cyc(f0.get(k,[0]*8)),k) for k in set(f0)|set(f1)))[:24]; print('   '+', '.join('%s %.0fK'%(k.replace('wf_',''),d/1e3) for d,k in D))
    if n: print(c,'%d files: bodies blanked %d with %.0f KB, %.2f -> %.2f Mcy (%.1f%%)'%(len(un[::int(n)]),NB,TXT/1e3,A[0]/1e6,A[1]/1e6,100*(A[1]/A[0]-1)))
