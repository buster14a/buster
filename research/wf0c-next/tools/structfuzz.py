#!/usr/bin/env python3
# structfuzz.py BASE NEW COUNT SEED [JOBS]: files with structures in their own text between the includes of headers that have some, too: tags declared again,
# in blocks and lists as well, typedefs in and behind bodies, open and empty arrays, members twice, bodies that ask for a type, old-style definitions and `[*]`.
# Two of three have a mistake. Three files, alone and as one batch: exit code, messages and objects have to be BASE's.
import os,sys,random,subprocess,hashlib,shutil,collections,concurrent.futures as cf
W=os.environ['WF0C']; B,N=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
D='/dev/shm/structfuzz'; os.makedirs(D+'/diff',exist_ok=True)
class G:
    def __init__(g,r,pre): g.r=r; g.p=pre; g.n=0; g.tags=[]; g.fwd=[]; g.tds=[]; g.open=[]; g.enums=[]; g.fns=[]; g.late=[]
    def new(g,k): g.n+=1; return f'{g.p}{k}{g.n}'
    def later(g):
        # a tag that nothing has declared yet, and maybe a later item does, as the same kind or not
        if g.late and g.r.random()<.5: return g.r.choice(g.late)
        g.late.append(g.r.choice(['struct ','struct ','union '])+g.new('Later')); return g.late[-1]
    def scalar(g): return g.r.choice(['int','char','short','long','unsigned','double','float','signed char','unsigned char','_Bool','long long','unsigned short','const char *','void *','unsigned long']+[x for x,_ in g.tds[-6:]])
    def member(g,depth,names):
        r=g.r; m=g.new('m') if r.random()<.997 or not names else r.choice(names); k=r.random()
        if not .42<=k<.50: names.append(m)
        if r.random()<(.012 if g.p=='h' else .04): # what is rarely there or not taken at all, which gives a body back that was read in part
            t=r.choice([x for x,_ in g.tags] or ['int'])
            return r.choice([f'_Atomic int {m};',f'_Atomic({t}) {m};',f'_Complex double {m};',f'__int128 {m};',f'__int128 {m}:70;',f'__float128 {m};',f'_Alignas(32) char {m};',f'_Alignas({t}) int {m};',f'int {m} __attribute__((vector_size(16)));',f'int {m} __attribute__((mode(DI)));',f'long double {m};',f'_Float16 {m};',f'volatile {t} *const restrict {m};',f'int {m}[n];',f'int {m}(void);',f'void {m};',f'struct {{ int in; }} {m}[2][3];',f'_Static_assert(sizeof({t}) > 0, "s"); int {m};',f'_Static_assert(sizeof({t}) == 3, "s"); int {m};',f'__extension__ union {{ int {m}; float {g.new("m")}; }};',f'int {m} asm("x");',f'extern int {m};',f'const int {m} __attribute__((aligned({t})));',f'struct {{ int in[sizeof(struct {{ int a, b; }})]; }} {m};',f'int (*{m}[3])(int (*)(struct {{ int q; }} *));',f'auto {m};',f'__auto_type {m} = 1;',f'__typeof__(int[]) {m};'])
        if k<.42: return f'{g.scalar()} {m};'
        if k<.50: return f'{r.choice(["int","unsigned","unsigned char","long"])} {m if r.random()<.8 else ""}:{r.choice([1,1,3,7])};' if r.random()<.98 else r.choice(['int :0;',f'_Bool {m}:1;',f'int {m}:33;',f'int {m}:0;'])
        if k<.58: return f'{g.scalar()} {m}[{g.size()}];'
        if k<.64 and g.tags: s,_=r.choice(g.tags); return f'{s} {m};'
        if k<.72: return f'{r.choice([x for x,_ in g.tags]+g.fwd+[g.later()])} *{m};'
        if k<.77: return f'{g.scalar()} (*{m})({g.scalar()}, {r.choice([x for x,_ in g.tags] or ["int"])}{r.choice([""," *"])});'
        if k<.85 and depth<3:
            b,_,inner=g.body(depth+1)
            if r.random()<.6: return f'{b} {m};'
            names.remove(m); names.extend(inner); return b+';'
        if k<.89: a=g.new('m'); two=r.random()<.7; names.append(a) if two else names.remove(m); return f'{g.scalar()} {m}, *{a};' if two else f'int {m}:3, {a}:5;'
        if k<.92: e=g.new('E'); g.enums.append(e); return f'enum {{ {e}{r.choice(["","=5"])} }} {m};'
        if k<.95: return f'{g.scalar()} {m} __attribute__(({r.choice(["aligned(16)","packed","aligned(8)","unused"])}));'
        if k<.97: return f'__typeof__({r.choice(["1","1.5","(char)1","sizeof(int)"]+["*("+x+"*)0" for x,_ in g.tags[-3:]])}) {m};'
        return f'char {m}[_Generic({r.choice(["1","1.0","(char*)0"])}, int: 3, default: 5)];'
    def size(g):
        r=g.r; k=r.random()
        if k<.7: return str(r.choice([1,2,3,5,8]))
        if k<.8 and g.enums: return f'{r.choice(g.enums)} + 1'
        if k<.93 and g.tags: return f'sizeof({r.choice(g.tags)[0]})'
        return r.choice(['0','sizeof(int[3])','1 ? 2 : 3'])
    def body(g,depth=0,tag=None):
        r=g.r; kw=r.choice(['struct','struct','struct','union']); names=[]
        M=[g.member(depth,names) for _ in range(r.choice([1,2,3,3,4,6,9]) if r.random()<.97 else 0)]
        if kw=='struct' and depth==0 and r.random()<.12 and M: M.append(r.choice([f'{g.scalar()} {g.new("m")}[];',f'{r.choice(g.open)} {g.new("m")};' if g.open else 'int zz[];','char last[0];']))
        a=r.choice(['','','','','__attribute__((packed)) ','__attribute__((aligned(32))) '])
        return (f'{kw} {a}{tag+" " if tag else ""}{{ {" ".join(M)} }}',kw,names)
    def item(g,header):
        r=g.r; k=r.random()
        if g.late and r.random()<.12:
            t=g.late.pop(r.randrange(len(g.late))); kw,t=t.split(); kw=kw if r.random()<.97 else 'enum'
            if kw=='enum': return f'enum {t} {{ {g.new("E")} }};'
            b,_,ns=g.body(0,t); b=kw+b[b.index(' '):]; g.tags.append((f'{kw} {t}',ns)); return b+';'
        if g.late and r.random()<.05: t=r.choice(g.late); return r.choice([f'int {g.new("p")}({t} *a, int);',f'extern {t} {g.new("x")};',f'typedef {t} {g.new("U")};',f'int {g.new("p")}({t} {{ int in; }} *a);',f'int {g.new("f")}({t} *a) {{ return a == 0; }}',f'int {g.new("f")}(void) {{ {t} {{ int in; }}; return (int)sizeof({t}); }}',f'int {g.new("f")}(void) {{ {t}; return sizeof({t} *); }}'])
        if k<.38:
            t=g.new('S'); b,kw,ns=g.body(0,t)
            if r.random()<.15: g.fwd.append(f'{kw} {t}')
            pre=f'{kw} {t};\n' if r.random()<.2 else ''
            tail=r.choice([';',';',';',' '+g.new('v')+';' if not header else ';']); g.tags.append((f'{kw} {t}',ns)); return pre+b+tail
        if k<.52:
            t=g.new('T'); b,kw,ns=g.body(0,g.new('S') if r.random()<.5 else None); g.tds.append((t,1)); g.tags.append((t,ns)); return f'typedef {b} {t}{r.choice(["","",", *"+t+"p"])};'
        if k<.58: t=g.new('T'); g.open.append(t); return f'typedef {g.scalar()} {t}[];'
        if k<.63 and g.tags: s,_=r.choice(g.tags); return f'{s};'
        if k<.67 and g.tags: s,_=r.choice(g.tags); return (f'{s} {{ int again; }};' if r.random()<.03 and s.startswith(('s','u')) else f'typedef {s} {g.new("U")};')
        if k<.71: e=g.new('E'); g.enums.append(e); return f'enum {g.new("N")} {{ {e} = {r.choice([0,3,"sizeof(int)"])}, {e}b }};'
        if k<.75: return f'#pragma pack({r.choice(["push, 1","push, 4","pop","1",""])})'
        if k<.80: return f'#define {g.new("MAC")}(x) {r.choice(["struct x { int a; }","x","(x)"])}'
        if k<.86: s=r.choice([x for x,_ in g.tags] or ['int']); return f'{"extern " if r.random()<.3 else ""}{s} *{g.new("p")}({g.scalar()}, {s} *{r.choice(["","q"])}, int n, char a[{r.choice(["n","*","3",""])}]);'
        if header: return f'extern int {g.new("x")};'
        return g.function()
    def function(g):
        r=g.r; f=g.new('f'); T=[t for t in g.tags if t[1]] or [('struct { int a; }',['a'])]; s,ns=r.choice(T); s2,ns2=r.choice(T)
        if r.random()<.12:
            q=r.choice([f'int {f}(int a, char b[*]);',f'int {f}(int n, {s} b[n][*]);',f'int {f}(int n, char b[*]) {{ return n; }}',f'int {f}(a, b) {{ return a + b; }}',f'int {f}(a) struct {{ int x; }} a; {{ return a.x; }}',f'int {f}(a, b) {s} a, *b; {{ return (int)sizeof a + (int)sizeof *b; }}',f'int {f}(a, b, c) int a; struct {g.new("K")} {{ int x[a]; }} *b; {{ return a; }}',f'int {f}(a, a) int a; {{ return a; }}',f'int {f}(a) int b; {{ return a; }}',f'int {f}(a, b) short a; float b; {{ return a + (int)b; }} int {f}(int, double);',f'int {f}(a) register {s} *a; {{ return (int)sizeof *a; }}',f'int {f}(n, b) int n; char b[n]; {{ return (int)sizeof b; }}',f'int {f}() {{ return 0; }} int {f}({s});',f'int {f}(int n, struct {g.new("L")} {{ {s} in; }} *p) {{ return n + (int)sizeof p->in; }}',f'extern int {f}({s} (*)[*], int (*)(char [*]));'])
            return q
        if r.random()<.2 and s!='struct { int a; }': return f'int {f}(a, b, c) {s} *a; {r.choice(["char","float","short",s2+" *"])} b; int c; {{ return c + (int)sizeof(*a) + (int)sizeof b; }}'
        L=[f'int r = (int)sizeof({s2});']
        for _ in range(r.randrange(4)):
            k=r.random(); t,tn=r.choice(T)
            if k<.4: L.append(f'r += (int)sizeof(a->{r.choice(ns)});')
            elif k<.55: L.append(f'{{ {t.split()[0] if t.startswith(("struct","union")) else "struct"} {t.split()[-1] if t.startswith(("struct","union")) and " {" not in t else "Q"} {{ int in; char c[3]; }} z = {{ 1, "ab" }}; r += z.in + (int)sizeof z; }}')
            elif k<.7: L.append(f'r += (int)__builtin_offsetof({t}, {r.choice(tn)});')
            elif k<.85: L.append(f'{{ static {t} st; r += (int)_Alignof({t}) + (int)sizeof st; }}')
            else: L.append(f'{{ {t} l; __builtin_memset(&l, 0, sizeof l); r += *(char *)&l; }}')
        return f'int {f}({s} *a, int n{r.choice([""," , char b[n]",", char b[static 2]"])}) {{ {" ".join(L)} return r + n; }}'
def damage(t,r):
    W0=t.split(' '); i=r.randrange(len(W0)); k=r.random()
    if k<.4: del W0[i]
    elif k<.7: W0[i]+=' '+r.choice(['{','}',';',',',')','(','int','struct','*','[',']','x','typedef','='])
    else: j=r.randrange(len(W0)); W0[i],W0[j]=W0[j],W0[i]
    return ' '.join(W0)
def files(i):
    r=random.Random(SEED*1000003+i); F={}; g0=G(r,'h'); H=[]
    for h in range(r.choice([1,2,4,8,24])):
        F[f'h{h}.h']='\n'.join(([f'#pragma once'] if r.random()<.5 else [f'#ifndef H{h}',f'#define H{h}'])+[g0.item(True) for _ in range(r.randrange(1,6))]); F[f'h{h}.h']+='\n#endif\n' if '#ifndef' in F[f'h{h}.h'] else '\n'; H.append((h,len(g0.tags),len(g0.tds),len(g0.open),len(g0.enums)))
    for u in range(3):
        g=G(r,'abc'[u]); g.late=g0.late[:]; L=[]; at=0
        while at<len(H) or r.random()<.5:
            for _ in range(r.choice([0,1,1,2,4])): L.append(g.item(False))
            if at<len(H):
                h,a,b,c,d=H[at]; at+=1; L.append(f'#include "h{h}.h"'); g.tags=g0.tags[:a]+[x for x in g.tags if x[0].split()[-1][0]!='h']; g.tds=g0.tds[:b]+[x for x in g.tds if x[0][0]!='h']
        for _ in range(3): L.append(g.item(False))
        t='\n'.join(L)+'\n'; F[f'u{u}.c']=t if r.random()<.34 else damage(t,r)
    if r.random()<.1: k=f'h{r.randrange(len(H))}.h'; F[k]=damage(F[k],r)
    return F
def run(b,d,a):
    for x in os.listdir(d):
        if x.endswith('.o'): os.unlink(d+'/'+x)
    try: q=subprocess.run([b,'-c']+a,cwd=d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return 'hang',b'',()
    return q.returncode,q.stderr,tuple((x,hashlib.sha256(open(d+'/'+x,'rb').read()).hexdigest()) for x in sorted(os.listdir(d)) if x.endswith('.o'))
def one(i):
    d=f'{D}/{os.getpid()}'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d); F=files(i); bad=[]; ok=0
    for n,t in F.items(): open(f'{d}/{n}','w').write(t)
    for a in (['u0.c'],['u1.c'],['u2.c'],['u0.c','u1.c','u2.c']):
        x,y=run(B,d,a),run(N,d,a); ok+=x[0]==0 and len(a)==1
        if x!=y: bad.append((' '.join(a),x[0],y[0],'message' if x[1]!=y[1] else 'object',x[1].decode('latin-1').split('\n')[0][:110],y[1].decode('latin-1').split('\n')[0][:110]))
    if bad: shutil.rmtree(f'{D}/diff/{SEED}_{i}',ignore_errors=True); shutil.copytree(d,f'{D}/diff/{SEED}_{i}')
    return i,ok,bad
if __name__=='__main__':
    n=bad=0
    with cf.ProcessPoolExecutor(JOBS) as x:
        for i,ok,b in x.map(one,range(COUNT),chunksize=8):
            n+=ok; bad+=bool(b)
            if b: print(i,*b[0],flush=True)
    print(COUNT,'sets of 3 files,',n,'files valid,',bad,'sets differ')
