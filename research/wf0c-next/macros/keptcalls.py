#!/usr/bin/env python3
# keptcalls.py NEW SEED COUNT: files whose macros change between conditions that call them (#define, #undef, push_macro, pop_macro, a header's #defines that
# wait): which conditions hold, against clang, alone and in batches of four. WF0C is the kit's directory.
import collections, concurrent.futures as cf, multiprocessing, os, random, subprocess, sys
B=os.environ['WF0C']+'/bin/'+sys.argv[1]+'/buster-cc'; T='/dev/shm/keptcalls.%d'%os.getpid(); os.makedirs(T)
ALL=['F','G','H','K','LONG_NAME_OF_A_CALL_','F1','F2','F3','F4','F5','F6','F7'],['A','B','N','V','A_NAME']; FN,OB=ALL
def text(R):
    v=lambda: R.choice(['x','x','1','2','3']+OB)
    r=R.random()
    if r<.45: return '((%s) %s %s)'%(v(),R.choice(['>','<','==','!=','+','-','&','|','*']),v())
    if r<.6: return '(((%s) << 2) + (%s) >= ((%s) << 2) + %s)'%(v(),v(),v(),v())
    if r<.7: return '((%s) > %s || ((%s) == %s && (%s) >= %s))'%tuple(v() for _ in range(6))
    if r<.78: return R.choice(['__has_attribute(x)','__has_builtin (x)','__has_extension(x)'])
    if r<.88: return R.choice(['A ## x','F ## x','x','(x)','!x','-x'])
    return '%s(x)'%R.choice(FN)
def define(R,name=None):
    n=name or R.choice(FN if R.random()<.6 else OB)
    return '#define %s(x) %s\n'%(n,text(R)) if n in ALL[0] else '#define %s %s\n'%(n,R.choice(['0','1','2','3','-1','(4)','2u','200000L']+OB+['','x']))
def line(R):
    r=R.random(); n=R.choice(FN+OB)
    if r<.4: return '#undef %s\n%s'%(n,define(R,n))
    if r<.45: return '#undef %s\n'%n
    if r<.75: return '#pragma push_macro("%s")\n#undef %s\n%s'%(n,n,define(R,n))
    return '#pragma pop_macro("%s")\n'%n
def cond(R):
    a=lambda: R.choice(['%s(%s)'%(R.choice(FN),R.choice(['1','2','3','5',' 2 ','A','packed','N'])),'%s(%s)'%(R.choice(FN),R.choice(['1','2','3'])),R.choice(OB),'defined '+R.choice(FN+OB),str(R.randrange(4))])
    s=a()
    for _ in range(R.randrange(3)): s+=R.choice([' && ',' || ',' == ',' + '])+a()
    return s
def source(R):
    # Two thirds of the files use few names, so that a macro is called before and behind each change of it; the others have more macros than calls are kept.
    global FN,OB
    few=R.random()<.67; FN=R.sample(ALL[0],2) if few else ALL[0]; OB=R.sample(ALL[1],2) if few else ALL[1]
    H=''.join(define(R,n) for n in FN+OB if few or R.random()<.8); S=['#include "h.h"\n'] if R.random()<.6 else [H]; C=[]
    for _ in range(R.randrange(4,30)):
        if R.random()<.45: S.append(line(R))
        else: S.append(None); C.append(cond(R))
    return H,S,C
def build(S,C,keep):
    o=[]; i=0
    for s in S:
        if s is None:
            if keep[i]: o.append('#if %s\nint c%d;\n#endif\n'%(C[i],i))
            i+=1
        else: o.append(s)
    return ''.join(o)+'int end;\n'
def syms(p): return ' '.join(sorted(l.split()[-1] for l in subprocess.run(['nm',p],capture_output=True,text=True).stdout.split('\n') if l)) if os.path.exists(p) else None
def job(s):
    R=random.Random(s); d='%s/%d'%(T,s); os.makedirs(d); F=[]; want=[]; res=[]
    H,_,_=source(R); open(d+'/h.h','w').write(H)
    made=[]
    for k in range(4):
        _,S,C=source(R); keep=[True]*len(C)
        for _ in range(12):
            # Conditions that clang refuses go, by the line of its messages.
            t=build(S,C,keep); f='f%d.c'%k; open(d+'/'+f,'w').write(t); p=subprocess.run(['clang','-w','-ferror-limit=0','-c',f,'-o','c.o'],cwd=d,capture_output=True,text=True)
            if p.returncode==0: break
            lines=t.split('\n'); hit=False
            for l in p.stderr.split('\n'):
                q=l.split(':')
                if len(q)>3 and q[0]==f and ' error' in l:
                    n=int(q[1])-1
                    if n<len(lines) and lines[n].startswith('#if') and lines[n+1].startswith('int c'): keep[int(lines[n+1][5:-1])]=False; hit=True
            if not hit: break
        if p.returncode==0: made.append(t); F.append(f); want.append(syms(d+'/c.o'))
    for f,w in zip(F,want):
        p=subprocess.run([B,'-w','-c',f,'-o','a.o'],cwd=d,capture_output=True,text=True); res.append('same' if p.returncode==0 and syms(d+'/a.o')==w else 'refused' if p.returncode else 'other conditions')
        if os.path.exists(d+'/a.o'): os.remove(d+'/a.o')
    if 'refused' not in res and len(F)>1:
        for f in F:
            if os.path.exists(d+'/'+f[:-2]+'.o'): os.remove(d+'/'+f[:-2]+'.o')
        subprocess.run([B,'-w','-c']+F,cwd=d,capture_output=True); res.append('batch same' if [syms(d+'/'+f[:-2]+'.o') for f in F]==want else 'other batch')
    if not set(res)&{'refused','other conditions','other batch'}:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,res+['a condition']*sum(t.count('\nint c') for t in made)
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(4,mp_context=multiprocessing.get_context('fork')) as p:
    for s,r in p.map(job,range(int(sys.argv[2]),int(sys.argv[2])+int(sys.argv[3])),chunksize=8):
        K.update(r)
        for x in set(r)-{'same','batch same','a condition'}: X[x].append(s)
print(dict(K),{k:v[:6] for k,v in X.items()},T if X else '')
if not X: os.rmdir(T)
