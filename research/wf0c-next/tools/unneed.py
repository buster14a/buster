#!/usr/bin/env python3
# unneed.py BUILD ROW KIND[+KIND...]: what a unit would cost if its headers didn't hold what nothing needs. Kinds: long (function-like #defines over
# several lines), fdef (all function-like #defines), odef (the others), fn (function definitions), decl (declarations with a ';' at file scope).
# ONLY=regex: the files that lose text (default ^/usr/). The files are copied; needed is what the rest names, over the names in what is needed.
import subprocess,sys,re,os,shutil,importlib.util
W=os.environ['WF_SCRATCH']; b,c=sys.argv[1:3]; KIND=sys.argv[3].split('+'); ONLY=re.compile(os.environ.get('ONLY','^/usr/'))
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
cyc=lambda v:0.19*v[0]+43*v[4]
CC=f'{W}/bin/{b}/buster-cc'
def count(fl,u,cwd,tag):
    o=f'{W}/out/unneed.{tag}'
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+fl+[u,'-o',f'/dev/shm/un{tag}.o'],capture_output=True,cwd=cwd)
    f,t=m.load(CC,o); return r.returncode,f,t,r.stderr[:300]
TOK=re.compile(r'/\*.*?\*/|//(?:[^\n\\]|\\.|\\\n)*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|^[ \t]*#(?:/\*.*?\*/|[^\n\\]|\\\r?\n|\\)*|[{};()]|[A-Za-z_]\w*',re.S|re.M)
ID=re.compile(r'[A-Za-z_]\w*'); STR=re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',re.S)
def names(s): return set(ID.findall(STR.sub(' ',s)))
def items(t):
    # (kind, start, end, name) of what may go; all else is kept
    R=[]; lastch=''; prevch=''; d=0; p=0; start=0; body=None; lastid=None; fname=None; seen_brace=False; toks=0; dirin=False
    for x in TOK.finditer(t):
        s=x.group(0); a,e=x.span()
        if s.lstrip(' \t')[:1]=='#' and '#' in s[:s.find('#')+1] and s.lstrip(' \t').startswith('#'):
            q=re.match(r'[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)(\()?',s)
            if q:
                k=('long' if '\\\n' in s or '\\\r\n' in s else 'fdef') if q.group(2) else 'odef'
                R.append((k,a,e,q.group(1)))
            if d==0 and p==0:
                if toks==0: start=e
                else: dirin=True
            elif body is not None: dirin=True
            continue
        if s[0] in '/"\'': 
            if s[0]!='/': toks+=1
            continue
        if toks==0 and d==0 and p==0: start=a; dirin=False; fname=None; seen_brace=False
        toks+=1; lastch,prevch=s,(lastch if toks>1 else '')
        if s=='{': lastch=prevch
        if s=='(':
            if d==0 and p==0: cand=lastid
            p+=1
        elif s==')':
            p=max(0,p-1)
            if p==0 and d==0: fname=cand; after=True
        elif s=='{':
            if d==0 and p==0: body=a; isfn=lastch==')'
            d+=1
        elif s=='}':
            d=max(0,d-1)
            if d==0 and p==0 and body is not None and isfn and not re.match(r'\s*extern\s*"C',t[start:body]):
                if fname and not dirin and re.search(r'\b(static|internal|inline|__inline|__inline__|force_inline|local_persist|SQLITE_PRIVATE|SQLITE_API|U_FUNC|BASEDEF)\b',t[start:body]) and 'extern inline' not in t[start:body]: R.append(('fn',start,e,fname))
                toks=0; body=None; dirin=False
        elif s==';':
            if d==0 and p==0:
                if body is None and not dirin and fname and '=' not in t[start:e]: R.append(('decl',start,e,fname))
                toks=0; body=None; dirin=False
        else: lastid=s
    return R
rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '/'; u=un[int(os.environ.get('UNIT','0'))]
r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[u,'-o','/dev/shm/unx.o'],capture_output=True,text=True,cwd=cwd)
F=sorted({os.path.realpath(q) for q in re.findall(r'= \d+<([^>]+)>',r.stderr) if os.path.isfile(q) and not q.startswith('/dev/')})
T={f:open(f,encoding='latin-1').read() for f in F}; I=[]; roots=set()
for f,t in T.items():
    R=[x for x in items(t) if x[0] in KIND] if ONLY.search(f) and len(t)<11000000 and t.count('0x')*12<len(t) else []
    # outermost only
    R.sort(key=lambda x:(x[1],-x[2])); K=[]; e=-1
    for x in R:
        if x[1]>=e: K.append(x); e=x[2]
    keep=[]; l=0
    for k,a,z,n in K: keep.append(t[l:a]); l=z; I.append((f,k,a,z,n,names(t[a:z])))
    keep.append(t[l:]); roots|=names(' '.join(keep))
by={}
for i,x in enumerate(I): by.setdefault(x[4],[]).append(i)
need=set(); Q=list(roots); seen=set(Q)
EXTRA=set(os.environ.get('EXTRA','').split()); Q+=[x for x in EXTRA if x not in seen]; seen|=EXTRA
while Q:
    n=Q.pop()
    for i in by.get(n,()):
        if i not in need:
            need.add(i)
            for z in I[i][5]:
                if z not in seen: seen.add(z); Q.append(z)
gone=[x for i,x in enumerate(I) if i not in need]
tag=f'{c}{os.getpid()}'; res=[]
for mode in ('same','less'):
    dst=f'/dev/shm/hh/un_{tag}_{mode}'
    if os.path.exists(dst): shutil.rmtree(dst)
    for f in F:
        t=T[f]; o=dst+f
        if mode=='less':
            out=[]; l=0
            for x in sorted((x for x in gone if x[0]==f),key=lambda x:x[2]): out.append(t[l:x[2]]); l=x[3]
            t=''.join(out)+t[l:]
        os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'w',encoding='latin-1').write(t)
    mv=lambda p:dst+os.path.realpath(os.path.join(cwd,p)); g=[]; i=0
    while i<len(fl):
        if fl[i]=='-isystem': g+=['-isystem',mv(fl[i+1])]; i+=2; continue
        if fl[i].startswith('-I'): g.append('-I'+mv(fl[i][2:])); i+=1; continue
        g.append(fl[i]); i+=1
    if '-nostdinc' not in g:
        g.append('-nostdinc')
        for d in ('/usr/lib/clang/23/include','/usr/include/x86_64-linux-gnu','/usr/include'): g+=['-isystem',mv(d)]
    os.makedirs(dst+os.path.realpath(cwd),exist_ok=True); res.append(count(g,mv(u),dst+os.path.realpath(cwd),tag+mode)); os.system(f'cp /dev/shm/un{tag}{mode}.o /dev/shm/un.{mode}.o 2>/dev/null')
    if not os.environ.get('KEEP'): shutil.rmtree(dst)
(r0,f0,t0,e0),(r1,f1,t1,e1)=res
from collections import Counter
print(c,sys.argv[3],'exit',r0,r1,'text size same:',subprocess.run("cmp <(llvm-objcopy -O binary -j .text /dev/shm/un.same.o /dev/stdout 2>/dev/null | md5sum) <(llvm-objcopy -O binary -j .text /dev/shm/un.less.o /dev/stdout 2>/dev/null | md5sum) && echo yes || echo no",shell=True,executable='/bin/bash',capture_output=True,text=True).stdout.strip() if False else '','items',dict(Counter(x[1] for x in I)),'gone',dict(Counter(x[1] for x in gone)),'%.0f KB'%(sum(x[3]-x[2] for x in gone)/1e3))
print('   %.2f -> %.2f Mcy (%.1f%%), %.2f -> %.2fM instructions (%.1f%%), %.1f -> %.1fK mispredictions (%.1f%%)'%(cyc(t0)/1e6,cyc(t1)/1e6,100*(cyc(t1)/cyc(t0)-1),t0[0]/1e6,t1[0]/1e6,100*(t1[0]/t0[0]-1),t0[4]/1e3,t1[4]/1e3,100*(t1[4]/t0[4]-1)),(e1 or b'')[:300].decode('latin-1') if r1 else '')
if os.environ.get('SHOW'):
    D=sorted(((cyc(f1.get(k,[0]*8))-cyc(f0.get(k,[0]*8)),k) for k in set(f0)|set(f1)))[:int(os.environ['SHOW'])]; print('   '+', '.join('%s %.0fK'%(k.replace('wf_',''),d/1e3) for d,k in D))
