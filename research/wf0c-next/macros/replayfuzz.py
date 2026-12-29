#!/usr/bin/env python3
# replayfuzz.py NEW MAIN SEED COUNT: headers whose declarations macros make, with names, types, values and whole declarators out of macros that each file defines in
# its own way before (or not at all), changes with #undef, push_macro and pop_macro inside the headers, and files that use what is declared. Every file has to give
# the same object, or the same message, alone and in a batch, and alone the one that MAIN gives. Differences stay in /dev/shm/replayfuzz.
import collections, concurrent.futures as cf, os, random, re, shutil, subprocess, sys
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; N=W+sys.argv[1]+'/buster-cc'; M=W+sys.argv[2]+'/buster-cc'; SEED=int(sys.argv[3]); COUNT=int(sys.argv[4]); OUT='/dev/shm/replayfuzz'; os.makedirs(OUT,exist_ok=True)
VAL=['1','2','7','(3 + 4)','1 << 3','sizeof(T)','V + 1','0x10',"'c'",'J(1, 2)','__LINE__','sizeof("ab" S)','ID(V)','EMPTY 9']
TYP=['int','unsigned','long','char','short','struct tag','P *','unsigned ID(char)','T_ ## x']
def setting(R,name):
    return {'V':lambda:'#define V %s\n'%R.choice([v for v in VAL if 'V' not in v]),'T':lambda:'#define T %s\n'%R.choice(TYP[:5]+['unsigned char','signed ID(char)']),'P':lambda:'#define P %s\n'%R.choice(['int','char','long']),
     'S':lambda:'#define S %s\n'%R.choice(['"x"','"yy" "z"','','"a\\n"']),'ID':lambda:'#define ID(x) %s\n'%R.choice(['x','x','(x)','EMPTY x']) if R.random()<.7 else '#define ID(x) x\n','EMPTY':lambda:'#define EMPTY%s\n'%R.choice(['',' ',' /**/']),
     'J':lambda:'#define J(a, b) %s\n'%R.choice(['a ## b','a##b','a + b','J_(a, b)']),'J_':lambda:'#define J_(a, b) %s\n'%R.choice(['a ## b','b ## a']),'NAME':lambda:'#define NAME(x) %s\n'%R.choice(['x','x ## _1','pre_ ## x','J_(x, _2)','x']),
     'DECL':lambda:'#define DECL(t, n) %s\n'%R.choice(['extern t n','t n','extern __typeof__(t) n']),'ATTR':lambda:'#define ATTR %s\n'%R.choice(['','__attribute__((unused))','__attribute__((aligned(16)))','__attribute__((section("sec")))']),
     'FLAG':lambda:'#define FLAG %s\n'%R.choice(['0','1','V','defined(T)']),'ARGS':lambda:'#define ARGS %s\n'%R.choice(['(void)','(int a)','(T a, P b)','()']),'STATIC':lambda:'#define STATIC %s\n'%R.choice(['static','static inline','static __inline__ ATTR','extern']),
     'name0':lambda:'#define name0 %s\n'%R.choice(['other0','name0','NAME(other)']),'pre_name1':lambda:'#define pre_name1 renamed1\n'}[name]()
KEYS=['V','T','P','S','ID','EMPTY','J','J_','NAME','DECL','ATTR','FLAG','ARGS','STATIC']; ODD=['name0','pre_name1']
def header(R,h):
    o=[]; use=[]
    for k in KEYS: o.append('#ifndef %s\n%s#endif\n'%(k,setting(R,k)))
    for i in range(R.randrange(2,14)):
        n='n%d_%d'%(h,i); r=R.random()
        if r<.16: o.append('enum { %s_e = %s, NAME(%s_f) };\n'%(n,R.choice(VAL),n)); use.append('%s_e'%n); use.append('NAME(%s_f)'%n)
        elif r<.30: o.append('typedef T %s_t;\nSTATIC %s_t NAME(%s)(void) { return (%s_t)(%s); }\n'%(n,n,n,n,R.choice(VAL))); use.append('NAME(%s)()'%n); use.append('sizeof(%s_t)'%n)
        elif r<.42: o.append('DECL(T, NAME(%s));\n'%n); use.append('NAME(%s)'%n)
        elif r<.54: o.append('struct %s_s { T a; P b[%s]; ATTR char c; };\n'%(n,R.choice(['2','V','sizeof(T)','ID(3)']))); use.append('sizeof(struct %s_s)'%n)
        elif r<.64: o.append('#if %s\nextern int %s_c[%s];\n#else\nextern char %s_c[1];\n#endif\n'%(R.choice(['FLAG','V > 2','ID(1)','defined V && V','J(1,1) == 11']),n,R.choice(['4','5']),n)); use.append('sizeof(%s_c)'%n)
        elif r<.72: o.append('extern T NAME(%s) ARGS;\n'%n); use.append('(NAME(%s) != 0)'%n)
        elif r<.80: k=R.choice(KEYS); o.append(R.choice(['#pragma push_macro("%s")\n#undef %s\n%s','#undef %s\n#undef %s\n%s','#pragma push_macro("%s")\n#pragma push_macro("%s")\n#undef '+k+'\n%s'])%(k,k,setting(R,k)))
        elif r<.86: o.append('#pragma pop_macro("%s")\n'%R.choice(KEYS))
        elif r<.92: k=R.choice(ODD); o.append('#undef %s\n%s'%(k,setting(R,k)) if R.random()<.7 else '#undef %s\n'%k); o.append('extern int name%d;\nextern int J_(pre_, name1);\n'%0); use.append('name0')
        else: o.append('#define X%d(m) m(NAME(%s_a)) m(%s_b)\n#define E%d(x) x = V + __COUNTER__,\nenum { X%d(E%d) %s_z };\n'%(i,n,n,i,i,i,n)); use.append('%s_b'%n)
    g=R.random(); t=''.join(o)
    return ('#ifndef H%d\n#define H%d\n%s#endif\n'%(h,h,t) if g<.6 else '#pragma once\n'+t if g<.8 else t),use
def comp(b,fs,d,o):
    shutil.rmtree(d+'/'+o,ignore_errors=True); os.makedirs(d+'/'+o); r=subprocess.run([b,'-c']+['../'+f for f in fs],cwd=d+'/'+o,capture_output=True)
    return r.returncode,r.stderr,{f:open(d+'/'+o+'/'+f,'rb').read() for f in os.listdir(d+'/'+o)}
def job(i):
    R=random.Random(SEED*1000003+i); d='/dev/shm/rf.%d'%os.getpid(); shutil.rmtree(d,ignore_errors=True); os.makedirs(d); use=[]; H=R.randrange(1,4)
    for h in range(H):
        t,u=header(R,h); use.append(u)
        if h and R.random()<.4: t='#include "h%d.h"\n'%(h-1)+t
        open('%s/h%d.h'%(d,h),'w').write(t)
    fs=[]; al={}; K=collections.Counter()
    def keep(k): z='%s/%d_%d.%s'%(OUT,SEED,i,k.split()[0]); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return z
    same=''.join(setting(R,k) for k in R.sample(KEYS,R.randrange(0,5)))
    for f in range(R.randrange(3,9)):
        n='u%d.c'%f; hs=R.sample(range(H),R.randrange(1,H+1)); pre=same if R.random()<.5 else ''.join(setting(R,k) for k in R.sample(KEYS,R.randrange(0,6)))
        t='struct tag { int q; };\n'+pre+''.join('#include "h%d.h"\n%s'%(h,'#undef V\n#define V 5\n' if R.random()<.15 else '') for h in hs); us=[u for h in hs for u in use[h]]; R.shuffle(us)
        # What a file can't use, it leaves: each use is tried alone.
        body=[]; 
        for u in us[:R.randrange(0,7)]:
            open(d+'/try.c','w').write(t+'long v = 0; long f%d(void) { return (long)(%s); }\n'%(f,u))
            if comp(M,['try.c'],d,'t')[0]==0: body.append(u)
        t+='long f%d(void)\n{\n    return %s;\n}\n'%(f,' + '.join('(long)(%s)'%u for u in body) or '0'); open(d+'/'+n,'w').write(t); a=comp(M,[n],d,'m'); b=comp(N,[n],d,'a')
        if a!=b: return i,'alone differs from main',keep('alone')
        if a[0]==0: fs.append(n); al.update(b[2])
        elif R.random()<.2 and fs: # a file that is refused ends the batch
            g=comp(N,fs+[n],d,'b')
            if g[0]!=b[0] or g[1]!=b[1]: return i,'message in a batch',keep('message')
    if len(fs)<2: return i,'too few files',''
    R.shuffle(fs)
    g=comp(N,fs,d,'b')
    if g[0]!=0 or g[2]!=al: return i,'batch differs from alone: %d'%g[0],keep('batch')
    return i,'right','%d'%0 if False else ''
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(4) as x:
    for i,k,z in x.map(job,range(COUNT),chunksize=8): K[k]+=1; X[k]+=[z] if z else []
print(dict(K)); [print(k,*v[:8]) for k,v in X.items() if v]
