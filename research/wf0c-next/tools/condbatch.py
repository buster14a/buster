#!/usr/bin/env python3
# condbatch.py NEW SEED COUNT [JOBS]: headers of random conditions, and files that define the names in them in different ways, include them one to three
# times and go in one batch: each object has to be the one of the file compiled alone, and clang's symbols
import random,subprocess,sys,os,re,concurrent.futures as cf,shutil
W=os.environ['WF_SCRATCH']; NEW=f'{W}/bin/{sys.argv[1]}/buster-cc'; D='/dev/shm/cbz.%d'%os.getpid(); os.makedirs(D)
src=open(W+'/tools/condfuzz3.py').read(); i=src.index("MAC=["); j=src.index("HEAD=''.join"); exec(src[i:j])
QS=['__has_feature','__has_extension','__has_attribute','__has_builtin','__has_include','__has_include_next','__has_c_attribute']
ALT={'HD':['defined(OBJ)','defined(UNDEF)','defined(NOPE)','1'],'ONE':['1','0','2'],'ZERO':['0','1'],'NEG':['(-1)','(1)'],'UNS':['1u','1'],'LONG':['201112L','199901L'],'SUM':['1 + 2','2 - 2'],'EMPTY':[''],'HEX':['0x1e','0x0'],'OBJ':['ONE','ZERO','HEX'],'F(x)':['x','!x','(x)','1'],'G(x,y)':['((x) > (y))','((x) < (y))'],
 'USE_A':['1','0'],'USE_B':['0','1'],'GP(a,b)':['((__GNUC__ << 16) + __GNUC_MINOR__ >= ((a) << 16) + (b))','((VERS << 16) + ONE >= ((a) << 16) + (b))','0'],'HA(x)':['__has_attribute(x)','0','1'],'HE(x)':['__has_extension (x)','0'],'USEIT(F)':['USE_ ## F','F ## _USE'],'VERS':['4','9'],'aligned2':['aligned','nothing_at_all'],'UNDEF':['3']}
def valid(d,C):
    t=''.join('#define %s %s\n'%m for m in MAC); ln=t.count('\n')+1; at=[]
    for c in C: at.append(ln); x=f'#if {c}\nint a;\n#endif\n'; t+=x; ln+=x.count('\n')
    open(d+'/v.c','w').write(t); p=subprocess.run(['clang','-w','-ferror-limit=0','-fsyntax-only',d+'/v.c'],capture_output=True,text=True)
    bad=set()
    for m in re.findall(r'\.c:(\d+):\d+: error',p.stderr): bad.add(max([i for i in range(len(C)) if at[i]<=int(m)] or [0]))
    return [c for i,c in enumerate(C) if i not in bad]
def one(s):
    r=random.Random(s); d=f'{D}/{s}'; os.makedirs(d+'/a'); os.makedirs(d+'/b'); M=dict(MAC); hs=r.choice([1,1,2]); C=[]
    for h in range(hs):
        t='#ifndef H%d\n#define H%d\n'%(h,h) if r.random()<.6 else ''
        L=valid(d,[c for c in (cond(r) for _ in range(r.randint(6,30))) if c.count('\n')<7])
        for k,c in enumerate(L):
            t+=f'#if {c}\nextern int t{h}_{k};\nenum {{ v{h}_{k} = 1 }};\n#else\nenum {{ v{h}_{k} = 0 }};\n#endif\n' if t.startswith('#ifndef') else f'#if {c}\nextern int t{h}_{k};\n#else\nextern long u{h}_{k};\n#endif\n'
            C.append((h,k,t.startswith('#ifndef')))
            if r.random()<.15: n=r.choice(['USE_A','ONE','UNDEF2','HEX']); t+=r.choice([f'#undef {n}\n',f'#undef {n}\n#define {n} {r.choice([0,1,3])}\n',f'#ifndef {n}\n#define {n} 1\n#endif\n'])
        t+='#endif\n' if t.startswith('#ifndef') else ''
        open(f'{d}/h{h}.h','w').write(t)
    N=[]
    for u in range(r.choice([2,3,4,6])):
        t=''
        for k,v in M.items():
            v=r.choice(ALT[k]) if k in ALT and r.random()<.35 else v
            if r.random()<.93: t+=f'#define {k} {v}\n'
        for k in ('VERS','UNDEF'):
            if r.random()<.3: t+=f'#define {k} {r.choice(ALT[k])}\n'
        if r.random()<.4:
            for q in r.sample(QS,r.randint(1,2)): t+=r.choice(['#undef %s\n'%q,'#define %s(x) 1\n'%q,'#define %s(x) 0\n'%q,'#undef %s\n#define %s(x) x\n'%(q,q),'#pragma push_macro("%s")\n#undef %s\n#pragma pop_macro("%s")\n'%(q,q,q)])
        for h in range(hs): t+=f'#include "h{h}.h"\n'*r.choice([1,1,2])
        g=[(h,k) for h,k,z in C if z]
        t+='int all[] = { 0'+''.join(', v%d_%d'%x for x in g)+' };\n' if g else 'int all;\n'
        open(f'{d}/u{u}.c','w').write(t); N.append(f'u{u}.c')
    A=[]
    for n in N:
        p=subprocess.run([NEW,'-c',n,'-o','a/'+n[:-1]+'o'],cwd=d,capture_output=True); A.append((p.returncode,open(f'{d}/a/{n[:-1]}o','rb').read() if p.returncode==0 else None))
    G=[n for n,a in zip(N,A) if a[0]==0]; bad=None
    if len(G)>1:
        p=subprocess.run([NEW,'-c']+G+sum((['-o','b/'+n[:-1]+'o'] for n in G),[]),cwd=d,capture_output=True)
        if p.returncode: p=subprocess.run([NEW,'-c']+[os.path.abspath(f'{d}/{n}') for n in G],cwd=d+'/b',capture_output=True)
        if p.returncode: bad='batch exits %d %s'%(p.returncode,p.stderr[:200])
        else:
            for n,a in zip(N,A):
                if a[0]==0 and open(f'{d}/b/{n[:-1]}o','rb').read()!=a[1]: bad='object of '+n; break
    if bad is None: shutil.rmtree(d)
    return s,len(G),bad
S=int(sys.argv[2]); K=int(sys.argv[3]); ok=n=0
with cf.ThreadPoolExecutor(int(sys.argv[4]) if len(sys.argv)>4 else 4) as p:
    for s,g,b in p.map(one,range(S,S+K)):
        n+=1; ok+=g
        if b: print('DIFF',s,b,f'{D}/{s}')
print(n,'batches with',ok,'files that compile')
