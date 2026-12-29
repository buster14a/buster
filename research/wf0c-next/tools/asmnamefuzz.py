#!/usr/bin/env python3
# asmnamefuzz.py BASE NEW COUNT SEED: static and inline functions that only another name's __asm__ label or an alias names, and pragmas inside bodies: exit codes, messages and objects of two builds
import random,sys,os,subprocess,collections,concurrent.futures as cf
W='/dev/shm/asmname'
def prog(r):
    n=r.choice([2,5,12,90]); F=['fn_%d'%i for i in range(n)]+['a','bcd','a_name_of_more_than_twenty_four_bytes','name_of_24_bytes_exactly']; o=[]; decl=[]; lab=[r.choice(F) for _ in range(r.choice([0,1,3,8,80]))]; renamed={}
    for f in F:
        k=r.random()
        if k<.15: renamed[f]=r.choice(['lbl_'+f,r.choice(F),f]); o.append('static int %s(int) __asm__("%s");'%(f,renamed[f]))
    for i,l in enumerate(lab): o.append(r.choice(['extern int via_%d(int) __asm__("%s");','extern int via_%d(int) __asm("%s");','extern int via_%d __asm__("%s");'])%(i,renamed.get(l,l) if r.random()<.8 else l))
    r.shuffle(F)
    for i,f in enumerate(F):
        q=r.choice(['static','static','static inline','static __inline__','inline','extern inline','__attribute__((used)) static','static __attribute__((always_inline)) inline','int' ]); 
        b='return a + %d;'%i if r.random()<.4 else 'return %s(a) + %d;'%(r.choice(F[:i]) if i else 'putchar',i)
        if r.random()<.2: b=r.choice(['\n#pragma pack(1)\n','\n#pragma pack(push, 2)\n','\n#pragma pack()\n','\n#pragma STDC FENV_ACCESS OFF\n','\n#pragma weak zz\n','\n#pragma GCC visibility push(hidden)\n','\n#pragma pack(4)\nstruct { char c; long l; } s; a += sizeof s;\n'])+'int q[%d]; q[0] = a; '%r.choice([1,9])+' '.join('q[0] += %d;'%k for k in range(r.choice([0,3,30])))+r.choice(['','\n#pragma pack(2)\n'])+b
        o.append('%s%s %s(int a) { %s }'%(q,'' if q=='int' else ' int',f,b))
    if r.random()<.3: o.append('extern int al(int) __attribute__((alias("%s")));'%r.choice(F))
    if r.random()<.3: o.append('struct T { char c; long l; }; int st = sizeof(struct T);')
    u=[('via_%d(%d)'%(i,i) if 'via_%d('%i in '\n'.join(o) else 'via_%d'%i) for i in range(len(lab)) if r.random()<.7]
    o.insert(0,'int putchar(int);'); o.append('int main(void) { return %s; }'%' + '.join(u+['%s(1)'%r.choice(F) for _ in range(r.choice([0,0,2]))] or ['0'])); return '\n'.join(o)+'\n'
def run(b,f,o):
    if os.path.exists(o): os.remove(o)
    q=subprocess.run([b,'-c',f,'-o',o],capture_output=True); return q.returncode,q.stderr,open(o,'rb').read() if os.path.exists(o) else b''
def one(a):
    B,N,i=a; d='%s/%d'%(W,os.getpid()); os.makedirs(d,exist_ok=True); f=d+'/t.c'; open(f,'w').write(prog(random.Random(i))); x,y=run(B,f,d+'/a'),run(N,f,d+'/b')
    if x!=y: os.makedirs(W+'/diff',exist_ok=True); os.replace(f,W+'/diff/%d.c'%i); return (i,x[:2],y[:2])
    return 'ok' if x[0]==0 else 'refused'
if __name__=='__main__':
    B,N=[x if '/' in x else os.environ['WF0C']+'/bin/%s/buster-cc'%x for x in sys.argv[1:3]]; n,s=int(sys.argv[3]),int(sys.argv[4]); C=collections.Counter()
    with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as x:
        for v in x.map(one,[(B,N,s*1000000+i) for i in range(n)],chunksize=25):
            if isinstance(v,tuple): C['DIFFERENT']+=1; print(v) if C['DIFFERENT']<6 else 0
            else: C[v]+=1
    print(dict(C))
