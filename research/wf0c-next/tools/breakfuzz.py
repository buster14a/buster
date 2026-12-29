#!/usr/bin/env python3
# breakfuzz.py NEW BASE CORPUS SEED COUNT [JOBS]: real sources with one or two tokens changed, compiled alone: exit code, messages and object have to be the same.
# With HDR=1 a header that the file includes with quotes is changed in its place (a copy beside the file). For a unit whose includes have paths, as the RAD
# Debugger's, that is any file of a directory that it names (a copy of the directory, found first). With BATCH=n the file is one of n in a batch, and with HDR=1
# too the n files include that header: messages, exit code and all objects have to be the same. PUNCT=1 replaces or adds punctuators only.
import os,sys,re,random,subprocess,hashlib,shutil,collections,concurrent.futures as cf,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
new,base,corpus=sys.argv[1:4]; seed,count=int(sys.argv[4]),int(sys.argv[5]); jobs=int(sys.argv[6]) if len(sys.argv)>6 else 4
fl,un,cwd=m.args(corpus); fl=[f for f in fl if f!='-w']; D='/dev/shm/bf'; os.makedirs(D+'/bad',exist_ok=True); D+='/%d'%os.getpid(); os.makedirs(D)
TOK=re.compile(rb'\s+|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\.?\d[\w.]*|<<=|>>=|\.\.\.|[-+*/%&|^=<>!]=|->|\+\+|--|<<|>>|&&|\|\||##|.',re.S)
PUNCT=[b'(',b')',b'{',b'}',b'[',b']',b';',b',',b'*',b'=',b':',b'?',b'.',b'->',b'&',b'++',b'!',b'~',b'-',b'...',b'==',b'+=',b'&&']
def swap(t,r):
    T=TOK.findall(t); I=[i for i,x in enumerate(T) if x in PUNCT]; W=PUNCT[:8]*3+PUNCT # brackets and separators are read by vectors
    if len(I)<4: return t
    for _ in range(r.choice([1,1,2])): i=r.choice(I); x=r.choice(W); T[i]=x if r.random()<.6 else x+T[i] if r.random()<.6 else T[i]+x
    return b''.join(T)
def change(t,r):
    if os.environ.get('PUNCT'): return swap(t,r)
    T=TOK.findall(t); I=[i for i,x in enumerate(T) if not x.isspace() and not x.startswith((b'//',b'/*'))]
    if len(I)<4: return t
    for _ in range(r.choice([1,1,1,2])):
        i=r.choice(I); k=r.randrange(9)
        if k==0: T[i]=b''
        elif k==1: T[i]=T[i]+b' '+T[i]
        elif k==2: j=r.choice(I); T[i],T[j]=T[j],T[i]
        elif k==3: T[i]=r.choice([b'(',b')',b'{',b'}',b'[',b']',b';',b',',b'*',b'=',b':',b'?',b'#',b'##',b'.',b'->',b'"',b"'",b'\\',b'/*',b'*/',b'//',b'@',b'$',b'`'])
        elif k==4: T[i]=r.choice([b'int',b'struct',b'return',b'if',b'else',b'case',b'typedef',b'static',b'sizeof',b'unknown_name',b'0x',b'1.5',b'08',b"'ab'",b'""',b'enum',b'void',b'const',b'goto',b'default',b'do',b'while',b'__attribute__',b'_Static_assert',b'extern',b'inline'])+b' '
        elif k==5: T[i]=T[i]+b')' if r.random()<.5 else b'('+T[i]
        elif k==6 and len(T[i])>1: q=r.randrange(1,len(T[i])); T[i]=T[i][:q]+b' '+T[i][q:]
        elif k==7: T[i]=T[i]+r.choice([b';',b',',b'}',b'{',b'\n#endif\n',b'\n#else\n',b'\n#if 1\n',b'\n#define X(\n',b'\n#undef NULL\n'])
        else: T[i]=T[i][:-1] if len(T[i])>1 else b''
    return b''.join(T)
def run(b,src,d,o,extra):
    p=f'{d}/{o}'; os.path.exists(p) and os.unlink(p)
    try: q=subprocess.run([f'{W}/bin/{b}/buster-cc']+extra+fl+[src,'-c','-o',p],cwd=cwd or d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return ('timeout','','')
    return q.returncode,q.stderr+q.stdout,hashlib.sha256(open(p,'rb').read()).hexdigest() if os.path.exists(p) else ''
def batch(b,files,d,extra):
    o=f'{d}/{b}'; shutil.rmtree(o,ignore_errors=True); os.makedirs(o)
    try: q=subprocess.run([f'{W}/bin/{b}/buster-cc']+fl+extra+['-c']+files,cwd=o,capture_output=True,timeout=60)
    except subprocess.TimeoutExpired: return ('timeout','','')
    e=hashlib.sha256()
    for f in sorted(os.listdir(o)): e.update(f.encode()+open(f'{o}/{f}','rb').read())
    return q.returncode,q.stderr+q.stdout,e.hexdigest()
def apart(L):
    # files with names of their own, since each one's object is named after it
    N=set(); return [x for x in L if not (os.path.basename(x) in N or N.add(os.path.basename(x)))]
def one_batch(s,n):
    r=random.Random(s); d=f'{D}/{s}'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d); al=[u if os.path.isabs(u) else os.path.join(cwd,u) for u in un]; u=r.choice(al); dr=os.path.dirname(u); extra=['-I'+dr]; t=open(u,'rb').read()
    H=[h.decode() for h in re.findall(rb'#\s*include\s*"([^"/]+)"',t) if os.path.exists(os.path.join(dr,h.decode()))] if os.environ.get('HDR') else []
    if H:
        h=r.choice(H); q=re.compile(rb'#\s*include\s*"'+re.escape(h.encode())+rb'"'); same=[x for x in al if os.path.dirname(x)==dr and q.search(open(x,'rb').read())]; F=[]
        open(f'{d}/{h}','wb').write(change(open(os.path.join(dr,h),'rb').read(),r))
        for x in r.sample(same,min(len(same),n)): shutil.copy(x,d); F.append(f'{d}/{os.path.basename(x)}')
    else:
        f=f'{d}/{os.path.basename(u)}'; open(f,'wb').write(change(t,r)); F=[f]
    F=apart(F+r.sample(al,min(n,len(al))))[:n]; r.shuffle(F); a=batch(base,F,d,extra); b=batch(new,F,d,extra); bad=a!=b
    if bad: open(d+'/files','w').write('\n'.join(F)); shutil.rmtree(f'/dev/shm/bf/bad/{corpus}.b{s}',ignore_errors=True); shutil.move(d,f'/dev/shm/bf/bad/{corpus}.b{s}')
    else: shutil.rmtree(d)
    return s,bad,a,b
def overlay(t,d,r):
    # the unit names files by their path from an include directory: a copy of one of those directories with one file changed
    I=[os.path.normpath(os.path.join(cwd,f[2:])) for f in fl if f.startswith('-I') and len(f)>2]
    H=[(i,h.decode()) for h in re.findall(rb'^\s*#\s*include\s*"([^"]+/[^"]+)"',t,re.M) for i in I if os.path.exists(os.path.join(i,h.decode()))]
    i,h=r.choice(H); q=os.path.dirname(h); shutil.copytree(os.path.join(i,q),f'{d}/{q}',ignore=lambda a,b:[x for x in b if not x.endswith(('.c','.h','.inc')) and not os.path.isdir(os.path.join(a,x))])
    L=[os.path.join(a,x) for a,_,b in os.walk(f'{d}/{q}') for x in b if x.endswith(('.c','.h','.inc'))]; f=r.choice(L); x=open(f,'rb').read()
    y=change(x,r) if len(x)<600000 else x[:300000]+b' ) '+x[300000:]; open(f,'wb').write(y); return ['-I'+d]
def one(s):
    if os.environ.get('BATCH'): return one_batch(s,int(os.environ['BATCH']))
    r=random.Random(s); u=un[r.randrange(len(un))]; u=u if os.path.isabs(u) else os.path.join(cwd,u); d=f'{D}/{s}'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d); t=open(u,'rb').read(); extra=['-I'+os.path.dirname(u)]
    if os.environ.get('HDR'):
        H=[h for h in re.findall(rb'#\s*include\s*"([^"]+)"',t) if os.path.exists(os.path.join(os.path.dirname(u),h.decode())) and b'/' not in h]
        if cwd: extra=overlay(t,d,r)+extra
        elif H: h=r.choice(H).decode(); open(f'{d}/{h}','wb').write(change(open(os.path.join(os.path.dirname(u),h),'rb').read(),r))
        else: t=change(t,r)
    else: t=change(t,r)
    f=f'{d}/{os.path.basename(u)}'; open(f,'wb').write(t); a=run(base,f,d,'o',extra); b=run(new,f,d,'o',extra)
    if a!=b: a=run(base,f,d,'o',extra); b=run(new,f,d,'o',extra) # a __TIME__ can fall between two seconds
    bad=a!=b
    if bad: shutil.rmtree(f'/dev/shm/bf/bad/{corpus}.{s}',ignore_errors=True); shutil.move(d,f'/dev/shm/bf/bad/{corpus}.{s}')
    else: shutil.rmtree(d)
    return s,bad,a,b
n=ok=k=0; C=collections.Counter(); L=[]
with cf.ThreadPoolExecutor(jobs) as ex:
    for s,bad,a,b in ex.map(one,range(seed,seed+count)):
        n+=1; ok+=a[0]==0; k+=bad
        if bad:
            z=lambda x:re.sub(rb"/\S*/|:\d+",b'',x[1].split(b'\n')[0] if x[1] else b'')[:90]
            C[(a[0],b[0],z(a),z(b))]+=1; L.append(s)
print('%s: %d programs, %d accepted by %s, %d differ'%(corpus,n,ok,base,k)); 
for (x,y,p,q),c in C.most_common(12): print('   %3d  exit %s %s: %s | %s'%(c,x,y,p.decode(errors='replace'),q.decode(errors='replace')))
print('   seeds:',L[:20])
shutil.rmtree(D,ignore_errors=True)
