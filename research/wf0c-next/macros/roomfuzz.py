#!/usr/bin/env python3
# roomfuzz.py BASE NEW COUNT SEED [JOBS]: a header with 100 to 1,000 macros that call each other, and files of a batch that define hundreds to thousands of their own on top,
# so that the tables of macros, texts and plans grow and move while plans are made. Each file's object has to be that of the file alone, and BASE's. A few programs are broken.
import os,sys,random,subprocess,collections,concurrent.futures as cf
W=os.environ['WF0C']; B,N=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
D='/dev/shm/roomfuzz'; os.makedirs(D+'/diff',exist_ok=True)
def macros(r,p,n,used):
    # (name, parameters, text): numbers, names, sums and calls of the macros before, in the same set or of the header
    o=[]
    for i in range(n):
        k=r.random(); old=o[-40:]+(r.sample(used,min(len(used),12)) if used else []); m=f'{p}{i}'
        def call(d=0):
            if not old or d>2 or r.random()<.25: return str(r.randrange(1,99))
            q=r.choice(old); return q[0] if q[1]==0 else f'{q[0]}({", ".join(call(d+1) for _ in range(abs(q[1])))})'
        if k<.35: o.append((m,0,str(r.randrange(1,99999))))
        elif k<.6: o.append((m,0,f'({call()} + {call()})'))
        elif k<.7: o.append((m,0,call()))
        else:
            a=r.randint(1,4); P=['a','b','c','d'][:a]; t=[r.choice(P) if r.random()<.6 else call() for _ in range(r.randint(1,4))]
            q=r.random()
            if q<.12: t.append(f'(sizeof(#{r.choice(P)}) & 7)')
            elif q<.24:
                plain=[x[0] for x in old if x[1]==0]; z=r.choice(plain) if plain else ''; k=r.randrange(1,len(z)) if z else 0
                t.append(f'{z[:k]} ## {z[k:]}' if z and z[k:]!='' and r.random()<.7 else f'N_(1 ## {r.randrange(10)}, {P[0]})')
            elif q<.36 and a>1: P2=P[:-1]; t=[x for x in t if P[-1] not in x.split()]+[f'V_({P2[0]}, __VA_ARGS__)',r.choice(['0 __VA_OPT__(+ 1)','(1, ## __VA_ARGS__)','(__VA_ARGS__)']) ]; o.append((m,-a,'('+' ^ '.join(t)+')')); continue
            o.append((m,a,'('+' ^ '.join(t)+')'))
    return o
def head(m,a): return m+('('+', '.join('abcd'[:a])+')' if a>0 else '('+', '.join(list('abcd'[:-a-1])+['...'])+')' if a<0 else '')
def text(L): return ''.join(f'#define {head(m,a)} {t}\n' for m,a,t in L)
def use(r,L):
    q=r.choice(L); 
    def arg(d):
        if d>2 or r.random()<.5: return str(r.randrange(1,50))
        z=r.choice(L); return z[0] if z[1]==0 else f'{z[0]}({", ".join(arg(d+1) for _ in range(abs(z[1])))})'
    return q[0] if q[1]==0 else f'{q[0]}({", ".join(arg(0) for _ in range(abs(q[1])))})'
def one(i):
    r=random.Random(SEED*1000003+i); d=f'{D}/{os.getpid()}'; os.makedirs(d,exist_ok=True)
    for f in os.listdir(d): os.unlink(d+'/'+f)
    H=macros(r,'W',r.choice([100,300,300,300,600,1000]),[]); r2=H[:]; 
    if r.random()<.3: r.shuffle(r2)
    open(d+'/h.h','w').write('#ifndef H\n#define H\n#define N_(a, b) ((a) + (b))\n#define V_(a, ...) ((a) + (0, __VA_ARGS__))\n'+text(r2)+'#endif\n'); F=['a.c']; open(d+'/a.c','w').write('#include "h.h"\nlong a[] = { '+', '.join(use(r,H) for _ in range(r.randint(1,30)))+' };\n')
    for j in range(r.randint(1,3)):
        O=macros(r,'D',r.choice([r.randrange(1,900),r.randrange(900,1400),r.randrange(900,1400),r.randrange(1400,2600)]),H if r.random()<.7 else []); t='#include "h.h"\n'; k=r.randrange(len(O)+1)
        t+=text(O[:k])+f'long x{j}[] = {{ {", ".join(use(r,H+O[:k]) for _ in range(r.randint(1,60)))} }};\n'
        if r.random()<.3: q=r.choice(H); t+=f'#undef {q[0]}\n#define {head(q[0],q[1])} 5\n'
        t+=text(O[k:])+f'long y{j}[] = {{ {", ".join(use(r,H+O) for _ in range(r.randint(20,400)))} }};\n'
        for _ in range(r.randint(0,6)): t+=f'#if {use(r,H+O)} > {r.randrange(99)}\nlong z{j}_{_} = {use(r,H+O)};\n#endif\n'.replace('sizeof','')
        if r.random()<.06: t=t.replace(', ',',, ',1) if r.random()<.5 else t+use(r,H+O)[:-1]+';\n'
        open(f'{d}/b{j}.c','w').write(t); F.append(f'b{j}.c')
    def run(b,fs):
        for f in os.listdir(d):
            if f.endswith('.o'): os.unlink(d+'/'+f)
        try: q=subprocess.run([b,'-w','-c']+fs,cwd=d,capture_output=True,timeout=60)
        except subprocess.TimeoutExpired: return 'timeout',b'',{}
        return q.returncode,q.stderr,{f:open(f'{d}/{f}','rb').read() for f in sorted(os.listdir(d)) if f.endswith('.o')}
    base={f:run(B,[f]) for f in F}; alone={f:run(N,[f]) for f in F}; bad=None
    for f in F:
        if base[f]!=alone[f]: bad=('alone',f,base[f][0],alone[f][0],base[f][1][:80],alone[f][1][:80]); break
    good=[f for f in F if alone[f][0]==0]; worse=[f for f in F if alone[f][0]!=0]
    if not bad and good:
        a=run(N,good+worse[:1])
        for f in good:
            if a[2].get(f[:-1]+'o')!=alone[f][2].get(f[:-1]+'o'): bad=('batch',f,a[0],a[1][:100]); break
        if not bad and worse and a[1]!=alone[worse[0]][1]: bad=('message in a batch',worse[0],a[1][:100],alone[worse[0]][1][:100])
    if bad: z=f'{D}/diff/{SEED}_{i}'; subprocess.run(['rm','-rf',z]); os.rename(d,z); return i,bad,len(F),len(good)
    return i,None,len(F),len(good)
K=collections.Counter(); n=0
with cf.ProcessPoolExecutor(JOBS) as x:
    for i,b,f,g in x.map(one,range(COUNT),chunksize=4):
        K['files']+=f; K['valid']+=g
        if b:
            n+=1
            if n<=8: print(i,*b)
print(f'{COUNT} batches',dict(K),f'{n} differ')
