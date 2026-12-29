#!/usr/bin/env python3
# statefuzz.py PRINTER SEED COUNT [batch]: programs in which macros change between their uses: a few short names that `##` makes out of each other, #define, #undef,
# push_macro and pop_macro, headers with and without guards that several files share under other definitions. The tokens that PRINTER, a build with hook.py's
# patch, prints have to be clang's (clang -E, read by the same build). Differences stay in /dev/shm/statefuzz.
import collections, concurrent.futures as cf, os, random, re, shutil, subprocess, sys
B=os.environ.get('WF0C','/root/wf0c')+'/bin/'+sys.argv[1]+'/buster-cc'; SEED=int(sys.argv[2]); COUNT=int(sys.argv[3]); BATCH=len(sys.argv)>4; OUT='/dev/shm/statefuzz'; os.makedirs(OUT,exist_ok=True)
toks=lambda t: re.sub(rb'(?<!\S)\d+:',b'',b' '.join(re.sub(rb'@\d+',b'',t).split())).split()
NAMES=['a','b','ab','ba','aa','bb','abb','aab','bab','int','if','x','xa','ax','F','G','H','FG','GF','M_a','M_b','M_ab']
KW=['int','if']
class P:
    def __init__(s,R): s.R=R; s.n=R.choice([4,6,9]); s.pool=R.sample(NAMES[:9],min(s.n,9))+R.sample(NAMES,3); s.fn=['F','G','H','FG','C','C_','J']
    def atom(s,params,d=0):
        R=s.R; r=R.random()
        if params and r<.35: return R.choice(params)
        if r<.62: return R.choice(s.pool)
        if r<.80 and d<3: return s.call(params,d+1)
        if r<.90: return R.choice(['1','+',',','( %s )'%s.atom(params,d+1) if d<3 else 'q','"s"','__LINE__','__COUNTER__','-','2.5','M_'])
        return R.choice(s.fn)
    def arg(s,params,d): R=s.R; return ' '.join(s.atom(params,d) for _ in range(R.choice([0,1,1,1,1,2,3]))).replace(',',';')
    def call(s,params,d): R=s.R; f=R.choice(s.fn); n=R.choice([1,1,2]) if f not in ('C','C_') else 2; return '%s(%s)'%(f,', '.join(s.arg(params,d) for _ in range(n)))
    def text(s,params,va):
        R=s.R; o=[]
        for _ in range(R.choice([0,1,1,2,2,3,4])):
            r=R.random()
            if r<.30:
                x=R.choice(params+s.pool) if params else R.choice(s.pool); y=R.choice(params+s.pool) if params else R.choice(s.pool); o.append('%s ## %s'%(x,y)+(' ## '+R.choice(params+s.pool) if R.random()<.15 else ''))
            elif r<.38 and params: o.append('#'+R.choice(params))
            elif r<.45 and va: o.append(R.choice(['__VA_ARGS__','__VA_OPT__(%s)'%R.choice(s.pool)]))
            else: o.append(s.atom(params))
        return ' '.join(o)
    def define(s,name=None):
        R=s.R
        if name is None: name=R.choice(s.pool+s.fn) if R.random()<.8 else R.choice(['C','C_'])
        if name=='C': return '#undef C\n#define C(x, y) %s\n'%R.choice(['C_(x, y)','C_(x, y)','x ## y','C_(x, y) ## b','C_(C_(x, y), b)','y ## x'])
        if name=='C_': return '#undef C_\n#define C_(x, y) %s\n'%R.choice(['x ## y','x ## y','x ## y ## a','x y'])
        if name in s.fn or R.random()<.25:
            va=R.random()<.12; ps=R.choice([['p'],['p'],['p','q'],[]]) ; pl=ps+(['...'] if va else [])
            return '#undef %s\n#define %s(%s) %s\n'%(name,name,', '.join(pl),s.text(ps,va))
        return '#undef %s\n#define %s %s\n'%(name,name,s.text([],False))
    def change(s):
        R=s.R; r=R.random(); n=R.choice(s.pool+s.fn)
        if r<.45: return s.define()
        if r<.70: return '#undef %s\n'%n
        if r<.82: return '#pragma push_macro("%s")\n'%n+(s.define(n) if R.random()<.6 else '#undef %s\n'%n)
        if r<.94: return '#pragma pop_macro("%s")\n'%n
        return R.choice(['#include "h0.h"\n','#include "h1.h"\n'])
    def use(s): return s.atom([]) if s.R.random()<.6 else s.call([],1)
    def body(s,first): 
        R=s.R; o=[s.define(n) for n in R.sample(s.pool+s.fn,R.randrange(3,8))] if first else []; uses=[s.use() for _ in range(R.randrange(1,5))]
        for _ in range(R.randrange(2,9)): o+=['%s ;\n'%R.choice(uses) if R.random()<.7 else '%s ;\n'%s.use() for _ in range(R.randrange(1,4))]; o.append(s.change())
        o+=['%s ;\n'%u for u in uses]; return ''.join(o)
def run(fs,d):
    r=subprocess.run([B,'-c']+fs,cwd=d,capture_output=True); return r.returncode,toks(r.stdout)
def job(i):
    R=random.Random(SEED*1000003+i); d='/dev/shm/sf.%d'%os.getpid(); shutil.rmtree(d,ignore_errors=True); os.makedirs(d); p=P(R); g=R.random()<.3
    for h in range(2):
        t=''.join(p.define() for _ in range(R.randrange(1,7)))+(p.change() if R.random()<.3 else ''); t=t.replace('#include "h%d.h"\n'%h,'').replace('#include "h0.h"\n','')
        open('%s/h%d.h'%(d,h),'w').write('#ifndef H%d\n#define H%d\n%s#endif\n'%(h,h,t) if g else t)
    k=R.randrange(2,6) if BATCH else 1; fs=[]; want=[]
    for f in range(40):
        if len(fs)==k: break
        n='u%d.c'%len(fs); o=''.join(p.define() for _ in range(R.randrange(0,3)))+R.choice(['#include "h0.h"\n','#include "h0.h"\n#include "h1.h"\n','','#include "h1.h"\n'])+p.body(R.random()<.6)
        open(d+'/'+n,'w').write(o); c=subprocess.run(['clang','-w','-E','-P',n],cwd=d,capture_output=True)
        if c.returncode: continue
        open(d+'/clang.c','wb').write(c.stdout); a=run([n],d)
        if a[0]: 
            z='%s/%d_%d.refused'%(OUT,SEED,i); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return i,'we refuse, clang takes',z
        w=run(['clang.c'],d)[1]; w=[x for x in w]
        if a[1]!=w: z='%s/%d_%d.alone'%(OUT,SEED,i); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return i,'alone',z
        fs.append(n); want+=w
    if not fs: return i,'no valid file',''
    if BATCH:
        g=run(fs,d)
        if g!=(0,want): z='%s/%d_%d.batch'%(OUT,SEED,i); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return i,'batch',z
    return i,'right',''
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(4) as x:
    for i,k,z in x.map(job,range(COUNT),chunksize=16): K[k]+=1; X[k]+=[z] if z else []
print(dict(K)); [print(k,*v[:8]) for k,v in X.items() if v]
