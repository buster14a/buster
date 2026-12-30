#!/usr/bin/env python3
# allcalls.py PRINTER [MAINS]: all short texts of a macro over one set of macros that has every kind: calls of what a call left, calls in arguments, `##`, `#`, dropped and doubled
# arguments, words for other macros, macros that name themselves, `...`, GNU's comma, and macros that stand for a `)`, a `(` or a `,`. PRINTER, a build with hook.py's patch, has to print
# clang's tokens for each text that clang takes. 250 texts make a file. PART=k/n takes every n-th file from k on.
import collections, concurrent.futures as cf, itertools, os, re, subprocess, sys, tempfile
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; N=sys.argv[1]; M=sys.argv[2] if len(sys.argv)>2 else None; T=tempfile.mkdtemp(dir='/dev/shm'); K0,KN=map(int,os.environ.get('PART','0/1').split('/'))
H='''#define P(a,b) a##b
#define PP(a,b) P(a,b)
#define I(n) n
#define E
#define CALL(f,x) f(x)
#define T(f) f(1)
#define C(x) <x>
#define V(x,...) [__VA_ARGS__]
#define O(...) {__VA_ARGS__}
#define A2(x,...) (x, ## __VA_ARGS__)
#define Z() z
#define D(x)
#define U(x,...)
#define S(x) x x
#define X(x) #x
#define Q(x) x##k
#define K C
#define W 1 C
#define Y(x) Y x
#define G G 1
#define F(x) C
#define J(x) x C
#define R )
#define L (
#define B ,
#define L1 ( 1
#define R1 1 )
#define B1 1 , 2
#define N1 (1)
#define H(x) )
#define A1k 7
#define qC(x) q
#define qR )
#define qB ,
#define qL (
'''
one=['I','C','V','O','D','U','S','X','Q','K','Y','F','J','T','Z','A2']; atom=['1','C','I','D','E','K','W','G','R','L','B','L1','R1','B1','N1','F(1)','P(q,C)','P(q,R)','P(q,B)','PP(q,L)','H(1)','A1']
def texts():
    p=itertools.product
    for f,a,b in p(one,atom,atom): yield f'{f}({a})({b})',None
    for f,g,a in p(one,one,atom): yield f'{f}({g}({a}))',None; yield f'CALL({f},{g}({a}))',None; yield f'I({f})({g}({a}))',None; yield f'CALL(I,{f})({g}({a}))',None
    for f,g,a,b in p(one,one,atom,atom[:15]): yield f'{f}({g}({a}))({b})',None; yield f'{f}({a})({g}({b}))',None; yield f'CALL({f},{g}({a}) {b})',None
    for f,a,b,c in p(one[:10],atom,atom,atom[:14]): yield f'{f}({a} {b})({c})',None; yield f'P({f},)({a})({b} {c})',None
    for a,b,c in p(atom,atom,atom): yield f'{a} {b} {c}',None; yield f'I({a}) {b} ({c})',None; yield f'CALL({a},{b}) {c}',None
    for q in one[:12]+['H','L','R','E','G','F(1)']:
        for a,b in p(atom,atom): yield f'x({a})({b})',q; yield f'x {a} ({b})',q; yield f'CALL(x,{a}) {b}',q; yield f'P(x,)({a}) {b}',q
        for f,a in p(one,atom): yield f'{f}(x({a}))',q; yield f'CALL({f},x({a}))',q; yield f'{f}(x {a})',q; yield f'I({f})(x({a}))',q; yield f'{f}(x)({a})',q; yield f'CALL({f},x)({a})',q; yield f'S({f}(x({a})))',q
def files():
    part=[]; n=0
    for t in texts():
        part.append(t)
        if len(part)==250:
            if n%KN==K0: yield n,part
            part=[]; n+=1
    if part and n%KN==K0: yield n,part
def dump(b,f):
    p=subprocess.run([W+b+'/buster-cc','-w','-c',f],cwd=T,capture_output=True); q={}; k=None
    for w in re.sub(rb'(?<=[^" ])@\d+(?=\s|$)',b'',p.stdout).split():
        m=re.match(rb'3:"no_(\d+)"$',w); k=int(m.group(1)) if m else k; q.setdefault(k,[]).append(w)
    return p.returncode,q
def lines(i,t,q,inner): d=f'#define A0{"(x)" if q else ""} {t}'; u=f'A0({q})' if q else 'A0'; return [f'"no_{i}"','#undef A0',d,(f'I({u})' if inner else u)+' ; ) ) ) ) ;']
def one_file(z):
    n,part=z; K=collections.Counter(); bad=[]
    for inner in (0,1):
        f=f'{T}/{n}.{inner}'; live=list(range(len(part)))
        def write(name,ids): open(name,'w').write(H+'\n'.join('\n'.join(lines(i,*part[i],inner)) for i in ids)+'\n')
        for turn in range(20):
            write(f+'.c',live); e=subprocess.run(['clang','-E','-P','-w','-ferror-limit=0',f+'.c'],capture_output=True); at=H.count('\n')
            if not e.returncode: break
            no={live[(int(l)-at-1)//4] for l in re.findall(rb'\.c:(\d+):\d+: error',e.stderr) if int(l)>at}; live=[i for i in live if i not in no]
        K['refused by clang']+=len(part)-len(live); open(f+'.e.c','wb').write(e.stdout); x=dump(N,f+'.e.c'); y=dump(N,f+'.c')
        if x==y: K['right']+=len(live); os.unlink(f+'.c'); os.unlink(f+'.e.c'); continue
        for i in live:
            if y[0]==0 and x[1].get(i)==y[1].get(i): K['right']+=1; continue
            write(f+'.1.c',[i]); e=subprocess.run(['clang','-E','-P','-w',f+'.1.c'],capture_output=True)
            if e.returncode: K['refused by clang when alone']+=1; continue
            open(f+'.e.c','wb').write(e.stdout); a=dump(N,f+'.e.c'); b=dump(N,f+'.1.c')
            if a==b: K['right']+=1; continue
            m=(dump(M,f+'.1.c')==a) if M else None; v='refused' if b[0] else 'WRONG'; v+=', main right' if m else ', main not' if M else ''; K[v]+=1; bad.append((v,part[i],'inner' if inner else '',b' '.join(a[1].get(i,[])[1:-6]).decode()[:80],'| new',b' '.join(b[1].get(i,[])[1:-6]).decode()[:80]))
        for s in ('.c','.e.c','.1.c'): os.path.exists(f+s) and os.unlink(f+s)
    return K,bad
if __name__=='__main__':
    K=collections.Counter(); shown=collections.Counter()
    with cf.ThreadPoolExecutor(int(os.environ.get('JOBS','4'))) as ex:
        for k,bad in ex.map(one_file,files()):
            K+=k
            for b in bad:
                shown[b[0]]+=1
                if shown[b[0]]<=(40 if 'main right' in b[0] else 8): print(*b,flush=True)
    subprocess.run(['rm','-r',T]); print(dict(K)); sys.exit(1 if any('main right' in k or k=='WRONG' for k in K) else 0)
