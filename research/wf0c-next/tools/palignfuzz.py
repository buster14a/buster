#!/usr/bin/env python3
# palignfuzz.py NEW BASE SEED COUNT [JOBS]: functions whose parameters ask for alignments, by an attribute, a typedef or both, defined and called in every way; objects and messages against BASE
import os,sys,random,subprocess,tempfile,concurrent.futures as cf
W=os.environ['W']; N,B=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; SEED,COUNT=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
T=['int','long','char','double','float','struct s','struct big','V','I64a','I4a','P16','const char *','unsigned','__int128','_Bool','short','long double','F *','W8','E3']
H='''struct s { int a, b; }; struct big { long a[5]; }; typedef int V __attribute__((vector_size(16))); typedef long I64a __attribute__((aligned(32))); typedef int I4a __attribute__((aligned(16)));
typedef int *P16 __attribute__((aligned(16))); typedef int F(int); typedef int W8 __attribute__((aligned(8))); typedef struct { char c[3]; } E3 __attribute__((aligned(8))); long sink; void use(void *);
'''
def unit(r):
    o=[H]
    for k in range(r.randint(1,4)):
        n=r.randint(0,8); ps=[]; kr=r.random()<.12
        for i in range(n):
            t=r.choice(T); al=f' __attribute__((aligned({r.choice([1,2,4,8,16,32,64,128])})))' if r.random()<.4 else ''; pos=r.random()
            ps.append((t,f'p{i}',al,pos))
        def decl(names): return ', '.join((f'{t}{a} {nm}' if q<.3 else f'{t} {nm}{a}') if names or q<.3 else f'{t} {a}' for t,nm,a,q in ps) or 'void'
        q=r.choice(['','static ','static inline ','static inline __attribute__((always_inline)) ','extern inline __attribute__((gnu_inline)) ']); rt=r.choice(['long','int','struct s','struct big','double'])
        var=', ...' if ps and r.random()<.15 and not kr else ''
        if r.random()<.4 and not kr: o.append(f'{q}{rt} f{k}({decl(r.random()<.5)}{var});')
        body=[f'long r = {r.randint(0,9)};']
        for t,nm,a,_ in ps:
            c=r.random()
            if c<.4: body.append(f'use(&{nm});')
            elif c<.6: body.append(f'r += _Alignof({nm});' )
            elif c<.8 and t in('int','long','char','unsigned','I64a','I4a','short','_Bool','W8'): body.append(f'r += {nm};')
        if r.random()<.3: body.append('char buf[r + 1]; use(buf);')
        ret={'struct s':'struct s z = { (int)r, 1 }; return z;','struct big':'struct big z = { { r } }; return z;'}.get(rt,f'return ({rt})r;')
        head=f'{q}{rt} f{k}({", ".join(nm for _,nm,_,_ in ps)}) '+' '.join(f'{t} {nm}{a};' for t,nm,a,_ in ps) if kr else f'{q}{rt} f{k}({decl(True)}{var})'
        o.append(head+' { '+' '.join(body)+' '+ret+' }')
        if 'gnu_inline' in q and r.random()<.5: o.append(f'{rt} f{k}({", ".join(f"{t} {nm}" for t,nm,_,_ in ps) or "void"}{var})'+' { '+' '.join(body)+' '+ret+' }')
        args=', '.join({'struct s':'(struct s){ 1, 2 }','struct big':'(struct big){ { 1 } }','V':'(V){ 1, 2, 3, 4 }','P16':'(P16)&sink','const char *':'"x"','F *':'(F *)0','E3':'(E3){ { 1 } }'}.get(t,str(r.randint(0,99))) for t,_,_,_ in ps)
        if r.random()<.7: o.append(f'void g{k}(void) {{ f{k}({args}{", 1, 2.0" if var else ""}); }}')
    return '\n'.join(o)+'\n'
def one(k):
    r=random.Random(SEED*1000003+k); s=unit(r); d=tempfile.mkdtemp(prefix='pa',dir='/dev/shm'); open(d+'/u.c','w').write(s); R=[]
    for b in (N,B):
        q=subprocess.run([b,'-w','-c','u.c','-o','u.o'],cwd=d,capture_output=True,text=True); R.append((q.returncode,q.stderr,open(d+'/u.o','rb').read() if q.returncode==0 else b''))
        if os.path.exists(d+'/u.o'): os.remove(d+'/u.o')
    subprocess.run(['rm','-rf',d]); return k,s,R
ok=bad=0
with cf.ThreadPoolExecutor(JOBS) as ex:
    for k,s,(a,b) in ex.map(one,range(COUNT)):
        ok+=b[0]==0
        if a!=b:
            bad+=1; f=f'/dev/shm/ovt/pbad.{SEED}.{k}.c'; open(f,'w').write(s)
            if bad<=10: print('DIFF',f,a[0],b[0],'object' if a[:2]==b[:2] else (a[1].strip()[:150],b[1].strip()[:150]))
print(f'{COUNT} units, {ok} valid, {bad} differ')
