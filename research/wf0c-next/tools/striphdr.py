#!/usr/bin/env python3
# striphdr.py BUILD ROW...: ceilings for the system headers of a row's header-only unit (out of hdronly.py): their text without declarations, without
# comments, and without #defines that the unit's own text and the kept headers never name
import subprocess,sys,re,os,shutil,collections,importlib.util
W=os.environ['WF_SCRATCH']; b=sys.argv[1]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
def rd(c,e): return open(f'{W}/args/{c}.{e}','rb').read()
CC=f'{W}/bin/{b}/buster-cc'
ROOTS=['/usr/lib/clang/23/include','/usr/include/x86_64-linux-gnu','/usr/include']
def nocomment(t):
    # line structure stays
    def f(x):
        s=x.group(0)
        if s[0] in '"\'': return s
        return ' '+'\n'*s.count('\n') if s.startswith('/*') else ''
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',f,t,flags=re.S)
def make(dst,mode,used):
    if os.path.exists(dst): shutil.rmtree(dst)
    for r in ROOTS:
        for f in FILES:
            if f.startswith(r+'/') and not any(f.startswith(q+'/') for q in ROOTS if len(q)>len(r)):
                t=open(f,encoding='latin-1').read(); o=dst+'/'+str(ROOTS.index(r))+f[len(r):]
                if mode!='same':
                    t=nocomment(t)
                    if mode in('dir','used'):
                        out=[]; cont=False
                        for l in t.split('\n'):
                            if cont or re.match(r'\s*#',l): out.append(l); cont=l.endswith('\\')
                        t='\n'.join(out)+'\n'
                    t=re.sub(r'\n\s*\n+','\n',t)
                os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'w',encoding='latin-1').write(t)
def count(dst,f,fl,tag):
    fl=[x for x in fl if not x.startswith('/usr')]; g=[]
    i=0
    while i<len(fl):
        if fl[i]=='-isystem': i+=1; continue
        if fl[i].startswith('-I/usr'): i+=1; continue
        g.append(fl[i]); i+=1
    if '-nostdinc' not in g: g.append('-nostdinc')
    for k in range(3): g+=['-isystem',f'{dst}/{k}']
    o=f'{W}/out/strip.{tag}'
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+g+[f,'-o',f'/dev/shm/ys{tag}.o'],capture_output=True)
    _,t=m.load(CC,o); return r.returncode,t
for c in sys.argv[2:]:
    fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; f=f'/dev/shm/hh/only_{c}.c'
    r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[f,'-o','/dev/shm/xs.o'],capture_output=True,text=True)
    FILES=sorted({q.replace('/usr/lib/llvm-23/lib/clang','/usr/lib/clang') for q in re.findall(r'= \d+<([^>]+)>',r.stderr) if os.path.isfile(q) and q.startswith('/usr')})
    base=None
    for mode in ['same','nocom','dir']:
        d=f'/dev/shm/hh/strip_{c}_{mode}'; make(d,mode,None); e,t=count(d,f,fl,c+mode); base=base or cyc(t)
        print('%-8s %-6s exit %d %.2f Mcy (%.0f%%) %.2f M instructions, %.1f K mispredicts, %d KB'%(c,mode,e,cyc(t)/1e6,100*cyc(t)/base,t[0]/1e6,t[4]/1e3,sum(os.path.getsize(os.path.join(x,z)) for x,_,y in os.walk(d) for z in y)//1024))
