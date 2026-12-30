#!/usr/bin/env python3
# tinymac.py HOOKBUILD SEED COUNT [JOBS] [LETTERS]: tiny programs of macros whose five names are made of each other (`##`), so that nearly each has a hidden, a pasted or a called
# name (letters: b also as one batch, v variadic macros and #x, c those with `, ## __VA_ARGS__` or a named `...`, s with -std=c17, m macros that stand for a `)`, a `,` or a `(`, u all 40 programs of a group in one file, which is 20 times as fast), expanded by a build with hook.py's patch and by clang -E: the tokens have to be the same wherever clang takes the program. The dump of clang's output is made by the same build.
import sys,os,random,subprocess,re,concurrent.futures as cf
W=os.environ.get('WF0C','/root/w'); b=f'{W}/bin/{sys.argv[1]}/buster-cc'; SEED,COUNT=int(sys.argv[2]),int(sys.argv[3]); JOBS=int(sys.argv[4]) if len(sys.argv)>4 else 4; BATCH=len(sys.argv)>5 and 'b' in sys.argv[5]; L=sys.argv[5] if len(sys.argv)>5 else ''; COMMA='c' in L; VA='v' in L or COMMA; STD='-std=c17' if 's' in L else '-std=gnu17'
NAMES=['A','B','AB','BA','C','CA']; D=f'/dev/shm/tiny.{os.getpid()}'; os.makedirs(D)
def seq(r,params,n,defn):
    o=[]; open_=0
    while len(o)<n:
        c=r.random()
        if c<.42: o.append(r.choice(NAMES))
        elif c<.6 and params: o.append(r.choice(params))
        elif c<.72: o.append('('); open_+=1
        elif c<.82 and open_: o.append(')'); open_-=1
        elif c<.88 and open_: o.append(',')
        elif c<.95: o.append(r.choice(['1','+','z']))
        elif defn and params: o.append('#'+r.choice(params))
        if defn and o and len(o)<n and r.random()<.22 and re.match(r'\w',o[-1]): o.append('##'); o.append(r.choice(NAMES[:2]+['C']+params))
    if r.random()<.93: o+=[')']*open_
    return ' '.join(o)
def expr(r,AR,params,d):
    # one item: a name alone, a call with as many arguments as the macro takes, a call behind a call, a pasted name, a parameter, perhaps called
    c=r.random()
    if COMMA and params and params[-1] in ('__VA_ARGS__','args') and r.random()<.3: return ', ## '+params[-1]
    if d<=0 or c<.16: return r.choice(NAMES+params+params+['1','z']+(['#'+params[0],','] if VA and params else []))
    def args(k): return '('+', '.join(items(r,AR,params,d-1,r.choice([0,1,1,1,2])) for _ in range(max(k,1)))+')'
    if c<.52: n=r.choice(NAMES); t=n+args(AR.get(n,1)) if AR.get(n,1)>=0 else n
    elif c<.72: t='P('+r.choice(NAMES+params)+','+r.choice(NAMES+params+['_',''])+')'
    elif c<.8: t='I('+expr(r,AR,params,d-1)+')'
    elif c<.88 and params: t=r.choice(params)+args(1)
    elif c<.94: t='('+items(r,AR,params,d-1,1)+')'
    else: t=r.choice(NAMES)+'##'+r.choice(NAMES+params+['_']) if params or r.random()<.5 else r.choice(NAMES)
    while r.random()<.3: t+=args(r.choice([1,1,1,2]))
    return t
def items(r,AR,params,d,n): return ' '.join(expr(r,AR,params,d) for _ in range(n))
def define(r,AR):
    n=r.choice(NAMES+['A_','B_']); k=r.random(); s=[f'#undef {n}']
    if 'm' in L and r.random()<.2: AR[n]=-1; s.append(f'#define {n} '+r.choice([')',')',')',',',',','(','1 )','1 , z',') (','( 1'])); return s
    if k<.45: AR[n]=-1; s.append(f'#define {n} '+items(r,AR,[],2,r.choice([0,1,1,1,2])))
    elif k<.85 or not VA: a=r.choice([1,1,1,2,0]); AR[n]=a; ps=['x','y'][:a]; s.append(f'#define {n}({", ".join(ps)}) '+items(r,AR,ps,2,r.choice([0,1,1,2])))
    else:
        a=r.choice([1,2]); AR[n]=r.choice([a,a+1,a+2]+([a-1,a-1] if COMMA else [])); ps=['x'][:a-1]; va='args' if COMMA and r.random()<.35 else '__VA_ARGS__'
        s.append(f'#define {n}({", ".join(ps+["args..." if va=="args" else "..."])}) '+items(r,AR,ps+[va],2,r.choice([0,1,1,2])))
    return s
def program(r):
    AR={}; s=['#define P(a,b) a##b','#define I(n) n']
    if r.random()<.3: s[0]='#define P_(a,b) a##b\n#define P(a,b) P_(a,b)'
    for _ in range(r.randint(2,5)): s+=define(r,AR)
    for _ in range(r.randint(1,3)):
        u=('( ' if 'm' in L and r.random()<.4 else '')+items(r,AR,[],r.choice([1,2,2,3]),r.choice([1,1,2])).replace('##',' ')+' ;'+(' ) ) ) ) ;' if 'm' in L else ''); s.append(u)
        if r.random()<.4: s.append(u)
        if r.random()<.35: s+=define(r,AR); s.append(u)
    return '\n'.join(s)+'\n;\n'
def dump(d,fs):
    q=subprocess.run([b,'-w',STD,'-c']+fs,cwd=d,capture_output=True); return q.returncode,re.sub(rb'@\d+',b'',q.stdout).split()
CLEAR=['#undef '+x for x in ['P','P_','I','A_','B_']+NAMES]
def unit(d,g,P):
    # One file: names of the program before are undefined, so plans end and are made again. The number in front of a program tells whose tokens differ.
    live=list(range(len(P)))
    for turn in range(12):
        own={}; at=0; text=''
        for i in live:
            t='\n'.join(CLEAR)+f'\n"no_{i}"\n{P[i]}'; n=t.count('\n'); own.update((k,i) for k in range(at+1,at+n+1)); at+=n; text+=t
        open(f'{d}/all.c','w').write(text); e=subprocess.run(['clang','-E','-P','-w','-ferror-limit=0',STD,'all.c'],cwd=d,capture_output=True)
        bad={own.get(int(x)) for x in re.findall(rb'all\.c:(\d+):\d+: error',e.stderr)}
        if not e.returncode: break
        live=[i for i in live if i not in bad]
    else: return g,0,[(-2,(0,[b'clang refuses the file']),(0,[e.stderr[:200]]))]
    open(f'{d}/e.c','wb').write(e.stdout); x=dump(d,['e.c']); y=dump(d,['all.c']); out=[]
    def part(t):
        q={}; k=-1
        for w in t[1]:
            m=re.match(rb'3:"no_(\d+)"$',w); k=int(m.group(1)) if m else k; q.setdefault(k,[]).append(w)
        return q
    u,v=part(x),part(y); assert all(i in u for i in live),'the numbers are not in the output'
    if x!=y: out=[(i,(x[0],u.get(i,[])),(y[0],v.get(i,[]))) for i in live if u.get(i)!=v.get(i)] or [(-1,x,y)]
    for i,_,_ in out: i>=0 and open(f'{d}/p{i}.c','w').write(P[i])
    if out: k=f'/dev/shm/tinybad/{SEED}.{g}'; subprocess.run(['rm','-rf',k]); os.makedirs('/dev/shm/tinybad',exist_ok=True); subprocess.run(['mv',d,k])
    else: subprocess.run(['rm','-rf',d])
    return g,len(live),out
def group(g):
    r=random.Random(SEED*7919+g); d=f'{D}/{g}'; os.makedirs(d); P=[program(r) for _ in range(40)]
    if 'u' in L: return unit(d,g,P)
    for i,s in enumerate(P): open(f'{d}/p{i}.c','w').write(s)
    c=subprocess.run(['clang','-E','-P','-w',STD]+[f'p{i}.c' for i in range(len(P))],cwd=d,capture_output=True,text=True)
    bad={int(x) for x in re.findall(r'^p(\d+)\.c:\d+:\d+: error',c.stderr,re.M)}; bad|={int(x) for x in re.findall(r'^In file.*?p(\d+)\.c',c.stderr,re.M)}
    out=[]; ok=0; good=[i for i in range(len(P)) if i not in bad]
    for i in good:
        e=subprocess.run(['clang','-E','-P','-w',STD,f'p{i}.c'],cwd=d,capture_output=True)
        if e.returncode: continue
        open(f'{d}/e{i}.c','wb').write(e.stdout); x=dump(d,[f'e{i}.c']); y=dump(d,[f'p{i}.c']); ok+=1
        if x!=y: out.append((i,x,y))
    if BATCH:
        fs=[f'p{i}.c' for i in good]; r.shuffle(fs); q=dump(d,fs); w=[]
        for f in fs: w+=dump(d,['e'+f[1:]])[1]
        if q[1]!=w: out.append((-1,(0,[b'batch']),(q[0],[' '.join(fs).encode()])))
    if out:
        k=f'/dev/shm/tinybad/{SEED}.{g}'; subprocess.run(['rm','-rf',k]); os.makedirs('/dev/shm/tinybad',exist_ok=True); subprocess.run(['mv',d,k])
    else: subprocess.run(['rm','-rf',d])
    return g,ok,out
n=t=0; shown=0
with cf.ThreadPoolExecutor(JOBS) as ex:
    for g,ok,out in ex.map(group,range(COUNT//40)):
        t+=ok
        for i,x,y in out:
            n+=1
            if shown<12: shown+=1; print(f'/dev/shm/tinybad/{SEED}.{g}/p{i}.c clang',b' '.join(x[1])[:150].decode(),'| ours',y[0],b' '.join(y[1])[:150].decode())
subprocess.run(['rm','-rf',D]); print(f'{COUNT} programs, {t} that clang takes, {n} differ')
