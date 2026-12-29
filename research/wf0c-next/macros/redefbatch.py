#!/usr/bin/env python3
# redefbatch.py NEW SEED COUNT: batches of small files whose headers define the same few macros, with the same text or another one, in the strict modes:
# the valid files and then one that isn't. Objects and messages have to be those of the files compiled alone, and those have to fail where clang refuses
# them. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, random, subprocess, sys
B=os.environ['WF0C']+'/bin/'+sys.argv[1]+'/buster-cc'; T='/dev/shm/redef.%d'%os.getpid(); os.makedirs(T); FL=['-std=c17','-pedantic-errors','-c']
def project(d,seed):
    R=random.Random(seed); names=['A','B','C','LONG_NAME_OF_A_MACRO'][:R.randrange(1,5)]; texts=['1','2','1 + 0','','(3)','A','x y','0x1'] if R.random()<.5 else ['1','2']
    H=['h%d.h'%i for i in range(R.randrange(2,6))]; F=['f%d.c'%i for i in range(R.randrange(3,9))]
    def line():
        r=R.random(); n=R.choice(names)
        if r<.62: return '#define %s %s'%(n,R.choice(texts))
        if r<.72: return '#undef '+n
        if r<.82: return '#ifndef %s\n#define %s %s\n#endif'%(n,n,R.choice(texts))
        if r<.9: return 'extern int v%d;'%R.randrange(4)
        return 'enum { E%d_%d = 1 };'%(R.randrange(10**6),R.randrange(10**6))
    for i,h in enumerate(H):
        L=[line() for _ in range(R.randrange(1,5))]
        if i and R.random()<.5: L.insert(R.randrange(len(L)+1),'#include "%s"'%R.choice(H[:i]))
        t='\n'.join(L)+'\n'; g='H%d_H'%i
        open(d+'/'+h,'w').write('#ifndef %s\n#define %s\n%s#endif\n'%(g,g,t) if R.random()<.7 else t)
    for f in F:
        L=['#include "%s"'%R.choice(H) if R.random()<.75 else line() for _ in range(R.randrange(1,6))]
        open(d+'/'+f,'w').write('\n'.join(L)+'\nint %s;\nint t%s = sizeof(int);\n#ifdef A\nint a_there;\n#endif\n'%(f[:-2],f[1:-2]))
    return F
def run(cmd,d): return subprocess.run(cmd,cwd=d,capture_output=True,text=True)
def job(s):
    d='%s/%d'%(T,s); os.makedirs(d); F=project(d,s); res=[]; alone={}; good=[]; bad=[]
    read=lambda p: open(p,'rb').read() if os.path.exists(p) else None
    for f in F:
        a=run([B]+FL+[f,'-o','alone.o'],d); alone[f]=(a.returncode,a.stderr,read(d+'/alone.o') if a.returncode==0 else None); (bad if a.returncode else good).append(f)
        if (a.returncode!=0)!=(run(['clang','-fsyntax-only']+FL[:2]+[f],d).returncode!=0): res.append('clang')
    # The valid files, in two orders, and then one that has to be refused as it is alone.
    for last in [None]+bad:
        for order in (good,good[::-1]):
            r=run([B]+FL+order+([last] if last else []),d) if order or last else None
            if r is None: continue
            ok=all(read(d+'/'+f[:-2]+'.o')==alone[f][2] for f in order) if len(order)+(last is not None)>1 else True
            res.append(('same, refused' if last else 'same') if ok and (r.returncode,r.stderr)==((1,alone[last][1]) if last else (0,'')) else 'other object or message')
    if not set(res)&{'clang','other object or message'}:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,res
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ThreadPoolExecutor(4) as p:
    for s,r in p.map(job,range(int(sys.argv[2]),int(sys.argv[2])+int(sys.argv[3]))):
        for x in r: K[x]+=1
        for x in set(r)&{'clang','other object or message'}: X[x].append(s)
print(dict(K),{k:v[:5] for k,v in X.items()},T if X else '')
if not X: os.rmdir(T)
