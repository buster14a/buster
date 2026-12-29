#!/usr/bin/env python3
# ovfuzz.py NEW BASE SEED COUNT [JOBS]: random units with overload sets, used in every place a value can stand; objects, messages and exit codes against BASE
import os,sys,random,subprocess,tempfile,concurrent.futures as cf
W=os.environ['W']; N,B=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; SEED,COUNT=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
T=['int','double','long','float','char','unsigned','struct s *','const char *','void *','_Bool','long double','unsigned long','struct s','enum e','short','int *']
A='__attribute__((overloadable))'
def unit(r):
    o=['struct s { int x; double d; }; enum e { E0, E1 = 5 }; struct s gs; extern int gi; int *gp; double gd; void ext(int); int (*fp0)(int);']
    sets={}
    for k in range(r.randint(1,3)):
        n=f'f{k}'; sets[n]=[]
        for ty in r.sample(T,r.randint(1,5)):
            np=r.choice([1,1,1,2,0]); ps=[ty]+[r.choice(T) for _ in range(np-1)] if np else []
            if ps in [q[0] for q in sets[n]]: continue
            rt=r.choice(['int','int','double','long','void *','struct s','char','void']); st=r.random()<.25
            body=r.random()<.6 or st; pl=', '.join(f'{t} a{i}' for i,t in enumerate(ps)) or 'void'
            ret={'void':'','struct s':'return gs;'}.get(rt,f'return ({rt}){r.randint(0,99)};' if rt!='void *' else 'return 0;')
            inl=r.choice(['','inline ','inline __attribute__((always_inline)) ']) if st else ''
            sets[n].append((ps,rt)); un=r.random()<.03
            head=f'{"static " if st else ""}{inl}{rt} '; at=A if r.random()<.93 else ''
            if un: at+=' __attribute__((unavailable))'
            if r.random()<.5: d=f'{at} {head}{n}({pl})' if at and not st else f'{head}{at} {n}({pl})'
            else: d=f'{head}{n}({pl}) {at}'
            if r.random()<.2: o.append(d+';')
            o.append(d+(f' {{ {ret} }}' if body else ';'))
    names=list(sets)
    def arg(d):
        return r.choice(['1','2.0','3l','4.0f',"'c'",'5u','&gs','"s"','(void *)0','gp','gi','gd','gs','E1','x','y','p',str(r.randint(0,9)),'0']) if d<=0 or r.random()<.7 else expr(d-1)
    def call(d):
        n=r.choice(names); s=r.choice(sets[n]) if sets[n] else ([],'int'); ex={'int':['1','x','gi'],'double':['2.0','gd','y'],'long':['3l'],'float':['4.0f'],'char':['(char)1'],'unsigned':['5u'],'struct s *':['&gs'],'const char *':['"s"'],'void *':['(void *)gp'],'_Bool':['(_Bool)1'],'long double':['1.0L'],'unsigned long':['7ul'],'struct s':['gs'],'enum e':['(enum e)1'],'short':['(short)2'],'int *':['gp','p']}
        a=[r.choice(ex[t]) if r.random()<.75 else arg(d) for t in s[0]]
        if r.random()<.06: a.append(arg(d))
        f=r.choice([n,n,n,n,f'({n})',f'(({n}))',f'(*{n})',f'(&{n})'] if r.random()<.3 else [n]); return f'{f}({", ".join(a)})'
    def expr(d):
        k=r.randint(0,15); n=r.choice(names)
        if d<=0 or k<5: return call(d)
        if k==5: return f'({expr(d-1)} + {expr(d-1)})'
        if k==6: return f'(x ? {expr(d-1)} : {expr(d-1)})'
        if k==7: return f'(x, {expr(d-1)})'
        if k==8: return f'(int)sizeof({expr(d-1)})'
        if k==9: return f'({{ int z = 1; z + (int){expr(d-1)}; }})'
        if k==10: return f'((int (*)(int)){r.choice(["","&"])}{n})(1)'
        if k==11: return f'_Generic({expr(d-1)}, int: 1, double: 2, default: 3)'
        if k==12: return f'(x && {expr(d-1)})'
        if k==13: return f'((long){expr(d-1)} * (y > 1 || {call(0)}))'
        if k==14: return f'(p[{call(0)}] + {expr(d-1)})'
        return f'(fp0 == {n})' if r.random()<.5 else f'(int)(long)((long (*)(long)){n})'
    def fptr(): 
        n=r.choice(names); s=r.choice(sets[n]) if sets[n] else (['int'],'int'); return n,s[1],', '.join(s[0]) or 'void'
    for i in range(r.randint(1,4)):
        L=['int x = 1, *p = gp; double y = 2;']
        for _ in range(r.randint(1,5)):
            k=r.randint(0,12); n,rt,pl=fptr(); amp=r.choice(['','','&','(',]); u={'(':f'({n})'}.get(amp,amp+n)
            L.append({0:lambda:f'{expr(2)};',1:lambda:f'x = (int){expr(2)};',2:lambda:f'{rt} (*q{len(L)})({pl}) = {u}; (void)q{len(L)};',3:lambda:f'{rt} (*q{len(L)})({pl}); q{len(L)} = {u};',
             4:lambda:f'struct {{ {rt} (*m)({pl}); int k; }} t{len(L)} = {{ .m = {u}, .k = 1 }}; (void)t{len(L)};',5:lambda:f'static {rt} (*q{len(L)})({pl}) = {u}; (void)q{len(L)};',6:lambda:f'if ({expr(1)}) x++;',
             7:lambda:f'{rt} (*r{len(L)}[2])({pl}) = {{ {u}, {u} }}; (void)r{len(L)};',8:lambda:f'__typeof__({call(1)}) *w{len(L)} = 0; (void)w{len(L)};',9:lambda:f'{{ int {A} f9(int); {A} int f9(double); x += f9(x) + f9(y); }}',
             10:lambda:f'while ({call(0)}) break;',11:lambda:f'p[x] += (int){expr(1)};',12:lambda:f'(void){n};' if r.random()<.2 else f'(void){call(1)};'}[k]())
        L.append(r.choice([f'return (int){expr(1)};','return x;']))
        o.append(f'int g{i}(void) {{ {" ".join(L)} }}')
    if r.random()<.3:
        n,rt,pl=fptr(); o.append(f'{rt} (*gq)({pl}) = {r.choice(["","&"])}{n};')
    if r.random()<.15: o.append(f'int f0(long x) {{ return 1; }}')
    return '\n'.join(o)+'\n'
def one(k):
    r=random.Random(SEED*1000003+k); s=unit(r); d=tempfile.mkdtemp(prefix='ov',dir='/dev/shm'); open(d+'/u.c','w').write(s); R=[]
    for b in (N,B):
        q=subprocess.run([b,'-w','-c','u.c','-o','u.o'],cwd=d,capture_output=True,text=True); ob=open(d+'/u.o','rb').read() if q.returncode==0 else b''; R.append((q.returncode,q.stderr,ob))
        if os.path.exists(d+'/u.o'): os.remove(d+'/u.o')
    subprocess.run(['rm','-rf',d]); return k,s,R
ok=bad=0
with cf.ThreadPoolExecutor(JOBS) as ex:
    for k,s,(a,b) in ex.map(one,range(COUNT)):
        ok+=b[0]==0
        if a!=b:
            bad+=1; f=f'/dev/shm/ovt/bad.{SEED}.{k}.c'; open(f,'w').write(s)
            if bad<=12: print('DIFF',f,a[0],b[0],'object' if a[:2]==b[:2] else (a[1].strip()[:150],b[1].strip()[:150]))
print(f'{COUNT} units, {ok} valid, {bad} differ')
