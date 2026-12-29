#!/usr/bin/env python3
# mistakes.py BASE NEW SEED COUNT: small programs of six macros that use each other, one of them with a text that can't be read: exit codes and
# first messages of two builds. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, random, subprocess, sys
W=os.environ['WF0C']+'/bin/'
def prog(seed):
    R=random.Random(seed); N=['M%d'%i for i in range(6)]; bad=R.choice(["'","'a",'"q','@','__VA_OPT__','08','1x']); L=[]; at=R.randrange(6); fn=[R.random()<.5 for _ in N]; fn[at]=False
    def use(j): return N[j]+('(%s)'%R.choice(['x','1','','(1)','x x']) if fn[j] else '')
    for i in range(6):
        if i==at: L.append(f'#define {N[i]} {R.choice(["",", ","1 "])}{bad}'); continue
        t=' '.join(R.choice(['x','1',',','+',use(R.randrange(6)),use(R.randrange(6)),use(at),'(',')','#x' if fn[i] else 'y']) for _ in range(R.randrange(1,6))); L.append(f'#define {N[i]}{"(x)" if fn[i] else ""} {t}')
    R.shuffle(L); return '\n'.join(L)+'\n'+' ;\n'.join(use(R.randrange(6)) for _ in range(3))+' ;\n'
def job(s):
    f=f'/dev/shm/gl.{s}.c'; open(f,'w').write(prog(s)); r=[]
    for b in sys.argv[1:3]:
        p=subprocess.run([W+b+'/buster-cc','-c',f],capture_output=True,text=True); r.append((p.returncode,p.stderr.split('error: ')[1].split('\n')[0] if 'error: ' in p.stderr else p.stderr[-60:]))
    os.remove(f); return s,r
K=collections.Counter(); X={}
with cf.ThreadPoolExecutor(4) as p:
    for s,r in p.map(job,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
        k=('same' if r[0]==r[1] else 'exit %d %d'%(r[0][0],r[1][0]) if r[0][0]!=r[1][0] else 'message'); K[k]+=1
        if k!='same' : X.setdefault(k,[]).append(s)
print(K,{k:v[:5] for k,v in X.items()})
for k,v in X.items(): print(k); print(prog(v[0]))
