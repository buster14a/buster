#!/usr/bin/env python3
# sigfuzz.py BASE NEW COUNT SEED [JOBS]: small files full of prototypes whose structures wait and have pointers to functions as members, so that reading one signature makes others while
# the table of signatures grows. Exit codes, messages and objects of two builds; differences stay in /dev/shm/sigfuzz/diff.
import os,sys,random,subprocess,collections,concurrent.futures as cf
W=os.environ['WF0C']; B,N=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
D='/dev/shm/sigfuzz'; os.makedirs(D+'/diff',exist_ok=True); S=['int','long','char','short','double','float','unsigned','struct E','struct Q *','char *','int *','long double','_Bool']
def prog(r):
    T=[]; o=['struct E { long e[3]; }; struct Q { long v[3]; };']+(['typedef _Float16 hf;'] if r.random()<.25 else []); F=[]; body=[]
    def ty(new=True): return r.choice(T)[0] if T and r.random()<.35 else r.choice(T)[0]+' *' if T and r.random()<.1 else r.choice(S)
    def plist(n): return [ty() for _ in range(n)]
    def value(t): return {'struct E':'e','struct Q *':'q','char *':'"s"','int *':'0'}.get(t,'0' if t.endswith('*') else f'*v_{t.split()[-1]}' if any(t==x[0] for x in T) else str(r.randrange(9)))
    for i in range(r.randint(3,40)):
        k=r.random()
        if k<.3:
            n=f'T{i}'; M=' '.join(f'{r.choice(["int","long","void",ty()])} (*m{j})({", ".join(plist(r.randint(1,4)))});' if r.random()<.6 else f'{r.choice(S[:7])} m{j};' for j in range(r.randint(1,5)))
            if r.random()<.7: o.append(f'typedef struct {{ {M} }} {n};'); T.append((n,))
            else: o.append(f'struct S{i} {{ {M} }};'); T.append((f'struct S{i}',))
        elif k<.75: P=plist(r.randint(0,9)); R=ty(); o.append(f'{R} f{i}({", ".join(P) or "void"});'); F.append((f'f{i}',R,P))
        elif k<.9: P=plist(r.randint(1,6)); o.append(f'int d{i}({", ".join(f"{t} a{j}" for j,t in enumerate(P))}) {{ return {i}; }}'); F.append((f'd{i}','int',P))
        else: P=plist(r.randint(1,5)); o.append(f'extern {r.choice(["int","void",ty()])} (*p{i})({", ".join(P)});')
    V=', '.join(f'{x[0]} *v_{x[0].split()[-1]}' for x in T)
    for j in range(r.randint(1,4)):
        L=[f'{f}({", ".join(value(t) for t in P)});' for f,R,P in r.sample(F,min(len(F),r.randint(1,12)))]; o.append(f'int use{j}(struct E e, struct Q *q{", "+V if V else ""}) {{ {" ".join(L)} return {j}; }}')
    return '\n'.join(o)+'\n'
def one(i):
    t=prog(random.Random(SEED*1000003+i)); f=f'{D}/{os.getpid()}.c'; open(f,'w').write(t); r=[]
    for b in (B,N):
        o=f[:-1]+'o'; os.path.exists(o) and os.unlink(o); q=subprocess.run([b,'-w','-c',f,'-o',o],capture_output=True); r.append((q.returncode,q.stderr,open(o,'rb').read() if q.returncode==0 else b''))
    if r[0]!=r[1]: k=f'{D}/diff/{SEED}_{i}.c'; open(k,'w').write(t); return 'DIFFERENT',(i,r[0][0],r[1][0],r[0][1][:80],r[1][1][:80],k)
    return ('ok' if r[0][0]==0 else 'refused',None)
K=collections.Counter()
with cf.ProcessPoolExecutor(JOBS) as x:
    for k,v in x.map(one,range(COUNT),chunksize=32):
        K[k]+=1
        if v and K[k]<=6: print(*v)
print(dict(K))
