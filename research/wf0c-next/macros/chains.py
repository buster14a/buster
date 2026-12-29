#!/usr/bin/env python3
# chains.py BASE NEW SEED COUNT: a header whose macros are mostly the name of another one, and a file that uses them, defines them again and calls
# them: the output, exit code and first message of two printing builds. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, random, re, subprocess, sys
W=os.environ['WF0C']+'/bin/'; T='/dev/shm/chains.%d'%os.getpid(); os.makedirs(T)
def prog(seed):
    R=random.Random(seed); n=R.randrange(3,14); N=[R.choice(['M%d','a_macro_with_a_long_name_%d','MACRO_OF_%d_BYTES'])%i for i in range(n)]
    plain=['x','y','1','1.5','"s"','unsigned','+','(',')',',','__LINE__','a_name_of_24_bytes_or_so','']
    def text(i):
        r=R.random()
        if r<.6: return R.choice(N)
        if r<.75: return R.choice(plain)
        return ' '.join(R.choice(N+plain) for _ in range(R.randrange(2,5)))
    def define(i):
        fn=R.random()<.12; return '#define %s%s%s%s%s'%(N[i],'(x)' if fn else '',R.choice([' ','\t\t','  ']),R.choice(['x ','']) if fn else '',text(i))+R.choice(['','','',' ',' /* c */',' // c','\t'])
    H=[define(i) for i in range(n)]; R.shuffle(H); B=[]
    for _ in range(R.randrange(3,16)):
        r=R.random(); i=R.randrange(n)
        if r<.12: B.append('#undef '+N[i])
        elif r<.24: B+=['#undef '+N[i],define(i)]
        elif r<.3: B.append('#if defined %s && %s\nz\n#endif'%(N[i],R.choice(['1',N[i]])))
        else: B.append(' '.join(N[R.randrange(n)]+R.choice(['','','','','(1)',' (y)','\n(2)']) for _ in range(R.randrange(1,5)))+' ;')
    return '\n'.join(H)+'\n','#include "h.h"\n'+'\n'.join(B)+'\n'
def job(s):
    d='%s/%d'%(T,s); os.makedirs(d); h,c=prog(s); open(d+'/h.h','w').write(h); open(d+'/p.c','w').write(c); r=[]
    for b in sys.argv[1:3]:
        p=subprocess.run([W+b+'/buster-cc','-c','p.c'],cwd=d,capture_output=True); r.append((p.returncode,re.sub(rb'@\d+',b'',p.stdout),p.stderr.split(b'\n')[0]))
    for f in os.listdir(d): os.remove(d+'/'+f)
    os.rmdir(d); return s,r
if __name__=='__main__':
    K=collections.Counter(); X={}
    with cf.ThreadPoolExecutor(4) as p:
        for s,r in p.map(job,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
            k='same, exit %d'%r[0][0] if r[0]==r[1] else 'exit %d %d'%(r[0][0],r[1][0]) if r[0][0]!=r[1][0] else 'output' if r[0][1]!=r[1][1] else 'message'
            K[k]+=1
            if not k.startswith('same'): X.setdefault(k,[]).append(s)
    os.rmdir(T); print(dict(K),{k:v[:5] for k,v in X.items()})
