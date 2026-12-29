#!/usr/bin/env python3
# errbatch.py GOES NEW MAIN SEED COUNT: batches with broken files among good ones, which share headers full of macros. GOES is NEW built so that its driver goes on behind
# a file that failed (in app/cc.c, without `result == 0 &&` in the loop over the files), as no driver does: each good file has to give the object that it gives alone, and
# each broken one its message. NEW itself has to refuse a batch that ends with a broken file as it refuses that file, and alone each file is as MAIN has it.
import collections, concurrent.futures as cf, importlib.util, os, random, re, shutil, subprocess, sys
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; G,N,M=[W+x+'/buster-cc' for x in sys.argv[1:4]]; SEED=int(sys.argv[4]); COUNT=int(sys.argv[5]); OUT='/dev/shm/errbatch'; os.makedirs(OUT,exist_ok=True)
H='''#define ID(x) x
#define P2(a, b) a ## b
#define P(a, b) P2(a, b)
#define S2(x) #x
#define S(x) S2(x)
#define EACH(m) m(1) m(2)
#define ADD(x) + x
#define SUM EACH(ADD)
#define NAME(n) P(n, _t)
#define OPEN ID(
#define WRONG P2(+, 1)
#define WRONG2(x) P(x, -)
#define STR 'a
#define STR2(x) "x
#define STRAY @
#define SELF SELF + 1
#define VA(f, ...) f(__VA_ARGS__)
#define VO(f, ...) f(0 __VA_OPT__(,) __VA_ARGS__)
#define LN __LINE__
#define NEED V
#define TWICE(x) ID(x) + ID(x)
#define CNT __COUNTER__
#define TWO(a, b) (a * 10 + b)
#define DEEP TWICE(TWICE(TWICE(NEED)))
#define OCT 08
#define BIG 99999999999999999999
'''
GOOD=['ID(3)','P(1, 2)','sizeof(S(ab c))','0 SUM','TWO(1, 2)','VA(ID, 4)','VA(TWO, 4, 5)','OPEN 6 )','TWICE(2)','DEEP','NEED','ID(ID)(3)','P(NE, ED)','sizeof(NAME(int))','LN * 0','ID(LN) * 0','TWICE(NEED)','VO(ID)','VO(TWO, 3)','P(TW, O)(3, 4)','CNT * 0','ID(ID(ID(5)))','sizeof(S(NEED))']
BAD=['ID(1, 2)','TWO(1)','WRONG','WRONG2(3)','STR','STR2(1)','STRAY','SELF','OPEN 6','ID(3','P(, )','VA()','OCT','BIG','undeclared','P(undecl, ared)','VA(TWO, 1)','ID(STRAY)','TWICE(STRAY)','EACH(TWO)','P(NE,)','VO(TWO, 3, 4)','sizeof(NAME(long))','DEEP(','S(']
TOPB=['#if ID(1\n#endif\n','#if NEED ==\n#endif\n','#if STRAY\n#endif\n','#error no\n','#include "none.h"\n','#define ID2(a, a) 1\n','#else\n','#if 1\n','#if TWO(1)\n#endif\n','#if STR\n#endif\n','#include ID("none2.h")\n','#line STRAY\n','#if OPEN 1\n#endif\n','#if P2(=,)\n#endif\n','#undef\n','#if DEEP( \n#endif\n']
TOPG=['#if NEED > 2\n#endif\n','#undef NEED\n#define NEED 4\n','#undef ADD\n#define ADD(x) - x\n','#pragma push_macro("ID")\n#undef ID\n#define ID(x) (x)\n#pragma pop_macro("ID")\n','#if TWO(1, 2) == 12\nint two;\n#endif\n','#ifdef STRAY\n#endif\n','#undef P2\n#define P2(a, b) b ## a\n','#undef STRAY\n#define STRAY 5\n','#undef ID\n#define ID(x) x x\n#undef ID\n#define ID(x) x\n','#if ID(NEED)\n#endif\n','#undef WRONG\n#define WRONG 6\n']
def source(R,f,bad,hs):
    v='#define V %s\n'%R.choice(['1','2','7','(3)','ID(4)','0x5','TWO(1, 1)','CNT * 0']); t=[v if R.random()<.8 else 'enum { V = 3 };\n']+['#include "h%d.h"\n'%h for h in R.sample(range(hs),R.randrange(1,hs+1))]
    t=['#include "m.h"\n']+t if R.random()<.7 else t+['#include "m.h"\n']; k=R.randrange(1,5); at=R.randrange(k) if bad else -1; o=[]
    for i in range(k):
        for _ in range(R.randrange(0,2)): o.append(R.choice(TOPG))
        if i==at and R.random()<.35: o.append(R.choice(TOPB)); at=-1
        o.append('int v%d_%d[] = { %s };\n'%(f,i,', '.join([R.choice(GOOD) for _ in range(R.randrange(1,5))]+([R.choice(BAD)] if i==at else []))) if R.random()<.5 else 'int f%d_%d(int x) { %sreturn x + %s; }\n'%(f,i,'int y = %s; x += y; '%R.choice(GOOD) if R.random()<.5 else '',R.choice(BAD if i==at else GOOD)))
    return ''.join(t+o)
def comp(b,fs,d,o):
    shutil.rmtree(d+'/'+o,ignore_errors=True); os.makedirs(d+'/'+o); r=subprocess.run([b,'-c']+['../'+f for f in fs],cwd=d+'/'+o,capture_output=True,timeout=60)
    return r.returncode,r.stderr,{f:open(d+'/'+o+'/'+f,'rb').read() for f in os.listdir(d+'/'+o)}
def job(i):
    R=random.Random(SEED*1000003+i); d='/dev/shm/eb.%d'%os.getpid(); shutil.rmtree(d,ignore_errors=True); os.makedirs(d)
    def keep(k): z='%s/%d_%d.%s'%(OUT,SEED,i,k); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return z
    open(d+'/m.h','w').write('#ifndef M_H\n#define M_H\n'+H+'#endif\n' if R.random()<.7 else H); hs=R.randrange(1,4)
    for h in range(hs): open('%s/h%d.h'%(d,h),'w').write('#ifndef G%d\n#define G%d\n%s#endif\n'%(h,h,''.join(R.choice(['extern int e%d_%d;\n'%(h,j),'#define X%d_%d(x) x + V\n'%(h,j),'typedef int t%d_%d;\n'%(h,j),'#ifdef ID\nenum { E%d_%d = ID(%d) };\n#endif\n'%(h,j,j),'#if defined NEED && NEED > 1\nextern int NAME(q%d_%d);\n#endif\n'%(h,j),'#ifdef P2\nstatic inline int P2(g%d_, %d)(void) { return TWICE(1); }\n#endif\n'%(h,j)]) for j in range(R.randrange(1,7)))))
    al={}; fs=[]
    for f in range(R.randrange(3,10)):
        n='u%d.c'%f; open(d+'/'+n,'w').write(source(R,f,R.random()<.4,hs)); a=comp(N,[n],d,'a'); m=comp(M,[n],d,'m')
        # Main leaves a call that a macro's text opens as it is (OPEN), and crashes on a text with a quote that is open.
        if a!=m and 'OPEN' not in open(d+'/'+n).read() and m[0]!=-11: return i,'alone differs from main',keep('alone')
        fs.append(n); al[n]=a
    g=comp(G,fs,d,'g'); objs={}; msg=b''
    for n in fs: objs.update(al[n][2]); msg+=al[n][1]
    if g[2]!=objs: return i,'an object behind an error',keep('object')
    if g[1]!=msg: return i,'a message behind an error',keep('message')
    good=[n for n in fs if al[n][0]==0]; bad=[n for n in fs if al[n][0]!=0]
    for n in bad[:3]:
        R.shuffle(good); r=comp(N,good+[n],d,'b')
        if r[:2]!=al[n][:2]: return i,'the last file\'s message',keep('last')
    return i,'right',''
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as x:
    for i,k,z in x.map(job,range(COUNT),chunksize=8): K[k]+=1; X[k]+=[z] if z else []
print(dict(K)); [print(k,*v[:8]) for k,v in X.items() if v]
