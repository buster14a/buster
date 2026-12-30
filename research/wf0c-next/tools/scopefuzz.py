#!/usr/bin/env python3
# scopefuzz.py BASE NEW COUNT SEED [JOBS]: functions that declare tags and enumerators, a few names again and again with other sizes and values, in the headers
# of if, while, switch, do and for, in what these control without braces, in blocks, lists and declarations; by sizeof, _Alignof, casts, compound literals,
# _Generic, offsetof, statement expressions and array bounds. Each use adds what it sees to a sum, which a run compares with clang's. One of six
# programs has a mistake. Exit code, messages and object have to be BASE's, and the sums of what compiles clang's; four files at a time also as a batch.
import os,sys,random,subprocess,shutil,collections,concurrent.futures as cf
W=os.environ['WF0C']; B,N=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
import glob
CL=glob.glob(os.path.expanduser('~/.cache/buster/toolchain/*/llvm-*/bin/clang'))[0]; D='/dev/shm/scopefuzz'; os.makedirs(D+'/diff',exist_ok=True)
TAGS=['T0','T1','T2','T3']; ENUMS=['E0','E1','E2','E3']
class P:
    def __init__(p,r): p.r=r; p.s=[]; p.id=0; p.k=0; p.wrong=r.random()<1/6; p.out=[]
    def new(p): p.id+=1; return p.id
    def push(p): p.s.append({})
    def pop(p): p.s.pop()
    def seen(p,names): return [n for n in names if any(n in s for s in p.s)]
    def free(p,names):
        # what the innermost scope hasn't declared yet
        f=[n for n in names if n not in p.s[-1]]
        return names if p.wrong and p.r.random()<.04 else f
    def members(p):
        r=p.r; n=r.randint(1,40); return r.choice([f'char a[{n}];',f'char a[{n}];',f'int b; char a[{n}];',f'short a[{n}];',f'char a[{n}]; int b;'])
    def struct(p):
        # a definition, which can declare more inside; its tag is known from the tag on
        r=p.r; f=p.free(TAGS); kw=r.choice(['struct','struct','union'])
        if not f or r.random()<.08: return f'{kw} {{ {p.members()} }}'
        t=r.choice(f); inner=''
        if r.random()<.12: inner=f'char in{p.new()}[{p.enum()+" 0) + 1" if False else "sizeof("+p.enum()+")"}]; '
        elif r.random()<.12 and [x for x in p.seen(TAGS) if x!=t]:
            u=r.choice([x for x in p.seen(TAGS) if x!=t]); inner=f'char in{p.new()}[sizeof({p.kind(u)} {u})]; '
        s=f'{kw} {t} {{ {inner}{p.members()} }}'; p.s[-1][t]=kw; return s
    def kind(p,t):
        for s in reversed(p.s):
            if t in s: return s[t]
        return 'struct'
    def enum(p):
        r=p.r; f=p.free(ENUMS); r.shuffle(f); f=f[:r.choice([1,1,2])]
        if not f: return f'enum {{ X{p.new()} }}'
        L=[]
        for e in f:
            v=str(r.randint(0,60)); o=p.seen(ENUMS)
            if o and r.random()<.3: v=f'{r.choice(o)} + {r.randint(1,9)}'
            if p.seen(TAGS) and r.random()<.15: t=r.choice(p.seen(TAGS)); v=f'(int)sizeof({p.kind(t)} {t})'
            L.append(f'{e} = {v}'); p.s[-1][e]='enum'
        return f'enum {{ {", ".join(L)} }}'
    def use(p):
        r=p.r; T=p.seen(TAGS); E=p.seen(ENUMS)
        if p.wrong and r.random()<.02: return r.choice(['(int)sizeof(struct T9)','E9','(int)sizeof(struct '+r.choice(TAGS)+')',r.choice(ENUMS)])
        if E and (r.random()<.5 or not T): return r.choice(E)
        if T: t=r.choice(T); return r.choice([f'(int)sizeof({p.kind(t)} {t})',f'(int)sizeof({p.kind(t)} {t}[2])',f'(int)_Alignof({p.kind(t)} {t})'])
        return str(r.randint(0,9))
    def value(p,d=0):
        r=p.r; k=r.random()
        if k<.33 or d>3: return p.use()
        if k<.42: return f'(int)sizeof({p.struct()})'
        if k<.47: return f'(int)_Alignof({p.struct()})'
        if k<.53: return f'(int)sizeof({p.enum()})'
        if k<.59: return f'({p.enum()}){r.randint(0,9)}'
        if k<.64: return f'(({p.struct()} *)0 == 0)'
        if k<.68: return f'(int)sizeof(({p.struct()}){{ 0 }})'
        if k<.72: s=p.struct(); return f'_Generic(({s} *)0, default: {p.use()})'
        if k<.76: t=p.struct(); return f'(int)sizeof(char[sizeof({t})])'
        if k<.81:
            p.push(); a=p.declaration(); b=p.value(d+1); c=p.value(d+1) if r.random()<.4 else '0'; p.pop(); return f'({{ {a} z += {c}; {b}; }})' # any order gives the same sum
        if k<.86: a=p.value(d+1); b=p.value(d+1); return f'({a} + {b})'
        if k<.90: a=p.value(d+1); b=p.value(d+1); c=p.value(d+1); return f'({a} > {r.randint(0,40)} ? {b} : {c})'
        if k<.94: a=p.value(d+1); b=p.value(d+1); return f'({a}, {b})'
        if k<.97: s=p.struct(); return f'(int)__builtin_offsetof(struct {{ {s} m; char z; }}, z)'
        return f'sum({p.value(d+1)}, {p.value(d+1)})'
    def declaration(p):
        r=p.r; k=r.random(); v=p.new()
        if k<.25: return f'int v{v} = {p.value(1)};'
        if k<.40: return f'{p.struct()} v{v};'
        if k<.50: return f'{p.enum()} v{v} = {r.randint(0,3)};'
        if k<.60: return p.enum()+';'
        if k<.72:
            s=p.struct(); return s+';' if ' T' in s[:9] else s+f' v{v};'
        if k<.80: return f'typedef {p.struct()} U{v}; z += (int)sizeof(U{v});'
        if k<.88: return f'char v{v}[sizeof({p.struct()})]; z += (int)sizeof v{v};'
        if k<.94: p.push(); a=p.struct(); b=p.use(); p.pop(); return f'int g{v}({a} *, char [({b}) + 1]);'
        t=[x for x in TAGS if x not in p.s[-1]]
        if t: t=r.choice(t); p.s[-1][t]='struct'; return f'struct {t}; struct {t} {{ {p.members()} }};'
        return ';'
    def body(p,d):
        # what a statement controls: a scope, with braces or not
        r=p.r; p.push()
        if r.random()<.35: s=p.block(d+1,False)
        else: s=p.statement(d+1)
        p.pop(); return s
    def block(p,d,own=True):
        if own: p.push()
        L=[]
        for _ in range(p.r.randint(1,4)): L.append(p.declaration() if p.r.random()<.4 else p.statement(d+1))
        if own: p.pop()
        return '{ '+' '.join(L)+' }'
    def loop(p): p.k+=1; return f'lim({p.k%64})'
    def statement(p,d):
        r=p.r; k=r.random()
        if k<.30 or d>5: return f'r = r * 31 + {p.value()};'
        if k<.36: return p.block(d)
        if k<.40: return f'l{p.new()}: '+p.statement(d+1)
        if k<.42: return ';'
        p.push()
        if k<.62:
            c=p.value(); a=p.body(d); s=f'if ({c}) {a}'
            if r.random()<.5 or a.startswith('if'): s=f'if ({c}) {{ {a} }} else {p.body(d)}' if 'if (' in a or r.random()<.2 else f'if ({c}) {a} else {p.body(d)}'
        elif k<.72: c=p.value(); s=f'while ({p.loop()} && (({c}) | 1)) {p.body(d)}'
        elif k<.80: b=p.body(d); s=f'do {b} while ({p.loop()} && (({p.value()}) | 1));'
        elif k<.91:
            i=r.choice([lambda:f'int j{p.new()} = {p.value()}',lambda:f'{p.struct()} j{p.new()}',lambda:f'{p.enum()} j{p.new()} = 1',lambda:f'z += {p.value()}',lambda:''])(); c=p.value(); st=p.value(); s=f'for ({i}; {p.loop()} && (({c}) | 1); z += {st}) {p.body(d)}'
        else:
            c=p.value(); p.push(); L=[]
            if r.random()<.25: s=f'switch (({c}) & 1) case {r.choice(["0","1"])}: {p.statement(d+1)}'
            else:
                for i in range(r.randint(1,4)):
                    e=p.seen(ENUMS); L.append(f'case {100*i}{" + ("+r.choice(e)+" & 1)" if e and r.random()<.4 else ""}: '+p.statement(d+1)+r.choice([' break;','']))
                    if r.random()<.3: L.append(p.declaration())
                if r.random()<.6: L.append('default: '+p.statement(d+1))
                s=f'switch (({c}) % 3 * 100) {{ {" ".join(L)} }}'
            p.pop()
        p.pop(); return s
    def program(p):
        r=p.r; T=['int lim(int); int sum(int, int); static int z;']; n=r.randint(1,4); F=[]; p.push()
        for i in range(n):
            if r.random()<.5: d=r.choice([p.struct,p.enum])(); T.append(d+';' if '{' in d and not d.startswith(('struct {','union {')) else '')
            p.push(); L=[]
            if r.random()<.35: L.append(f'{p.struct()} *q')
            if r.random()<.2: L.append(f'char w[{p.value(3)} + 1]')
            for _ in range(r.randint(2,7)): F.append(p.declaration() if r.random()<.35 else p.statement(0))
            T.append(f'int f{i}({", ".join(["int r"]+L)}) {{ '+'\n    '.join(F)+'\n    return r * 7 + z; }'); T.append(f'int c{i}(void) {{ return f{i}({", ".join(["7"]+["0"]*len(L))}); }}'); F=[]; p.pop()
        t='\n'.join(T); K=t.split(' ')
        if p.wrong and r.random()<.4: i=r.randrange(len(K)); K[i]=r.choice(['',K[i]+' )',K[i]+' {','struct',K[i]+' ;']); t=' '.join(K)
        return t+f'\nint count(void) {{ return {n}; }}\nint (*const all[])(void) = {{ {", ".join(f"c{i}" for i in range(n))} }};\n'
MAIN='#include <stdio.h>\nint count(void); extern int (*const all[])(void); static int n[64]; int lim(int i) { return ++n[i] % 3; } int sum(int a, int b) { return a * 3 + b; }\nint main(void) { for (int i = 0; i < count(); i++) printf("%d ", all[i]()); return 0; }\n'
def cc(c,f,o,d):
    os.path.exists(d+'/'+o) and os.unlink(d+'/'+o)
    try: q=subprocess.run([c,'-w','-c',f,'-o',o],cwd=d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return 'hang',b'',b''
    return q.returncode,q.stderr,open(d+'/'+o,'rb').read() if q.returncode==0 else b''
def run(o,d):
    if subprocess.run([CL,o,'m.o','-o','x'],cwd=d,capture_output=True).returncode: return 'no link'
    try: return subprocess.run(['./x'],cwd=d,capture_output=True,timeout=10).stdout
    except subprocess.TimeoutExpired: return 'loops'
def one(g):
    d=f'{D}/{os.getpid()}'; os.makedirs(d,exist_ok=True); R=[]; new=[]
    if not os.path.exists(d+'/m.o'): open(d+'/m.c','w').write(MAIN); cc(CL,'m.c','m.o',d)
    for u in range(4):
        i=g*4+u; t=P(random.Random(SEED*1000003+i)).program(); open(f'{d}/u{u}.c','w').write(t); a,b,c=cc(B,f'u{u}.c','a.o',d),cc(N,f'u{u}.c','b.o',d),cc(CL,f'u{u}.c','c.o',d); new.append(b); bad=None
        kind='valid' if c[0]==0 else 'clang refuses it'
        if b[0] not in (0,1): bad=f'ends with {b[0]}'
        elif a!=b: bad=f'other than BASE: {a[0]} {b[0]}, clang {c[0]}'
        elif c[0]==0 and b[0]==0:
            x,y=run('b.o',d),run('c.o',d)
            if x!=y: bad='other sums than clang, as BASE'
        elif c[0]==0: kind='valid, and both refuse it'
        if a!=b and a[0]==b[0]==c[0]==0: x,y,z=run('a.o',d),run('b.o',d),run('c.o',d); bad+=f' (sums: BASE {"right" if x==z else "WRONG"}, NEW {"right" if y==z else "WRONG"})'
        if bad or 'both' in kind: shutil.copy(f'{d}/u{u}.c',f'{D}/diff/{SEED}_{i}.c')
        R.append((i,kind,bad,(a[1][:120],b[1][:120])))
    for u in range(4): os.path.exists(f'{d}/u{u}.o') and os.unlink(f'{d}/u{u}.o')
    Q=[]
    for b in (B,N):
        q=subprocess.run([b,'-w','-c']+[f'u{u}.c' for u in range(4)],cwd=d,capture_output=True); Q.append((q.returncode,q.stderr,[open(f'{d}/u{u}.o','rb').read() if os.path.exists(f'{d}/u{u}.o') else b'' for u in range(4)])); [os.path.exists(f'{d}/u{u}.o') and os.unlink(f'{d}/u{u}.o') for u in range(4)]
    if Q[0]!=Q[1] or any(x and x!=new[u][2] for u,x in enumerate(Q[1][2])): R.append((g*4,'batch','other than BASE or alone in a batch',(Q[0][1][:120],Q[1][1][:120]))); [shutil.copy(f'{d}/u{v}.c',f'{D}/diff/{SEED}_b{g}_{v}.c') for v in range(4)]
    return R
if __name__=='__main__':
    K=collections.Counter(); X=collections.Counter()
    with cf.ProcessPoolExecutor(JOBS) as x:
        for R in x.map(one,range(COUNT//4),chunksize=4):
            for i,k,b,m in R:
                K[k]+=k!='batch'
                if b:
                    X[b]+=1
                    if X[b]<=5: print(i,k,'|',b,*[z.decode('latin-1').strip()[-100:] for z in m],flush=True)
                elif 'both' in k and K[k]<=4: print(i,k,m[1].decode('latin-1').strip()[-100:])
    print(COUNT,'programs',dict(K),dict(X))
