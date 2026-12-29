#!/usr/bin/env python3
# breakfuzz.py NEW BASE CORPUS SEED COUNT [JOBS]: real sources with one or two tokens changed, compiled alone: exit code, messages and object have to be the same.
# With HDR=1 a header that the file includes with quotes is changed in its place (a copy beside the file).
import os,sys,re,random,subprocess,hashlib,shutil,collections,concurrent.futures as cf,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
new,base,corpus=sys.argv[1:4]; seed,count=int(sys.argv[4]),int(sys.argv[5]); jobs=int(sys.argv[6]) if len(sys.argv)>6 else 4
fl,un,cwd=m.args(corpus); fl=[f for f in fl if f!='-w']; D='/dev/shm/bf'; os.makedirs(D+'/bad',exist_ok=True)
TOK=re.compile(rb'\s+|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\.?\d[\w.]*|<<=|>>=|\.\.\.|[-+*/%&|^=<>!]=|->|\+\+|--|<<|>>|&&|\|\||##|.',re.S)
def change(t,r):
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
    try: q=subprocess.run([f'{W}/bin/{b}/buster-cc']+fl+extra+[src,'-c','-o',p],cwd=cwd or d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return ('timeout','','')
    return q.returncode,q.stderr+q.stdout,hashlib.sha256(open(p,'rb').read()).hexdigest() if os.path.exists(p) else ''
def one(s):
    r=random.Random(s); u=un[r.randrange(len(un))]; u=u if os.path.isabs(u) else os.path.join(cwd,u); d=f'{D}/{s}'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d); t=open(u,'rb').read(); extra=['-I'+os.path.dirname(u)]
    if os.environ.get('HDR'):
        H=[h for h in re.findall(rb'#\s*include\s*"([^"]+)"',t) if os.path.exists(os.path.join(os.path.dirname(u),h.decode())) and b'/' not in h]
        if H: h=r.choice(H).decode(); open(f'{d}/{h}','wb').write(change(open(os.path.join(os.path.dirname(u),h),'rb').read(),r))
        else: t=change(t,r)
    else: t=change(t,r)
    f=f'{d}/{os.path.basename(u)}'; open(f,'wb').write(t); a=run(base,f,d,'o',extra); b=run(new,f,d,'o',extra); bad=a!=b
    if bad: shutil.rmtree(f'{D}/bad/{corpus}.{s}',ignore_errors=True); shutil.move(d,f'{D}/bad/{corpus}.{s}')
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
