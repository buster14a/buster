#!/usr/bin/env python3
# linefuzz.py CORPUS SEED COUNT JOBS CLANG NEW...: breakfuzz.py's broken sources; how the line of each build's first error compares with that of clang's first one
import os,sys,re,random,subprocess,shutil,collections,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; corpus,seed,count,jobs,CL=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]),int(sys.argv[4]),sys.argv[5]; NEW=sys.argv[6:]
src=open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'breakfuzz.py')).read(); src=src[:src.index('def run(b,src')]; argv=sys.argv; sys.argv=['x','x','x',corpus,'1','1']; exec(src); sys.argv=argv; seed,count,jobs=int(argv[2]),int(argv[3]),int(argv[4])
def first(e,base):
    m=re.search(re.escape(base).encode()+rb':(\d+)(?::\d+)?: (?:fatal )?error:',e); return int(m.group(1)) if m else (0 if b'error' in e else None)
def one(s):
    r=random.Random(s); u=un[r.randrange(len(un))]; u=u if os.path.isabs(u) else os.path.join(cwd,u); d=f'{D}/{s}'; os.makedirs(d); t=change(open(u,'rb').read(),r); b=os.path.basename(u); f=f'{d}/{b}'; open(f,'wb').write(t); I=['-I'+os.path.dirname(u)]
    c=subprocess.run([CL,'-w','-fsyntax-only','-ferror-limit=0']+[x for x in fl if x!='-c']+I+[f],cwd=cwd or d,capture_output=True); want=first(c.stderr,b); all={int(x) for x in re.findall(re.escape(b).encode()+rb':(\d+):\d+: (?:fatal )?error:',c.stderr)}; R=[]
    for n in NEW:
        q=subprocess.run([f'{W}/bin/{n}/buster-cc']+fl+I+[f,'-c','-o',f'{d}/o'],cwd=cwd or d,capture_output=True); R.append((first(q.stderr,b),sorted({int(x) for x in re.findall(re.escape(b).encode()+rb':(\d+): error:',q.stderr)})))
    shutil.rmtree(d); return s,want,all,R
T={n:collections.Counter() for n in NEW}; W2={n:[] for n in NEW}; F={n:[0,0] for n in NEW}; bad=0
with cf.ThreadPoolExecutor(jobs) as ex:
    for s,want,all,R in ex.map(one,range(seed,seed+count)):
        if want is None or want==0: continue
        bad+=1
        for n,(g,L) in zip(NEW,R):
            k='accepts it' if g is None else 'no line' if g==0 else 'same line' if g==want else 'an error of clang\'s' if g in all else 'within 3' if min(abs(g-x) for x in all)<=3 else 'elsewhere'
            T[n][k]+=1; F[n][0]+=len(L); F[n][1]+=sum(min(abs(l-x) for x in all)<=3 for l in L)
            if k=='elsewhere': W2[n].append(s)
print(f'{corpus}: {bad} programs with an error in the file for clang')
for n in NEW: print('  %-6s'%n,dict(T[n].most_common()),'| lines named %d, near one of clang\'s %d'%tuple(F[n]),'| elsewhere:',W2[n][:12])
shutil.rmtree(D,ignore_errors=True)
