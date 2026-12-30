#!/usr/bin/env python3
# separators.py PRINTER [MAINS]: every combination of a call that is only made of what another one left, and a macro that stands for a `)`, a `(` or a `,` in its arguments or
# behind it. PRINTER, a build with hook.py's patch, has to print clang's tokens wherever clang takes the program. Random programs hardly ever make these.
import collections, os, re, subprocess, sys, tempfile
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; N=sys.argv[1]; M=sys.argv[2] if len(sys.argv)>2 else None; T=tempfile.mkdtemp(dir='/dev/shm')
def dump(b,f): p=subprocess.run([W+b+'/buster-cc','-w','-c',f],cwd=T,capture_output=True); return p.returncode,re.sub(rb'@\d+',b'',p.stdout).split()
H='''#define P(a,b) a##b
#define I(n) n
#define NIL
#define CALL(f,x) f(x)
#define CALL2(f,x,y) f(x,y)
#define TWICE(f,x) f(x) f(x)
#define T(f) f(1)
#define C(x) <x>
#define Cd(x,...) [__VA_ARGS__]
#define Cz() z
#define D(x,...)
#define D1(x)
#define D2(x,y) y
#define G(x,y) [y]
#define S(x) x x
#define K C
#define N D
#define qb )
#define qc ,
#define qe (
#define qf 1
#define qg C
#define qh(x) )
#define qi(x) (x
#define qj(x) , x
#define qk(x) x )
#define q1 ( 1
#define q2 1 )
#define q3 1 , 2
'''
behind=['I(C)(1 %s)','I(C)(%s) )','P(C,)(1 %s)','P(C,d)(1 %s)','P(C,d)(1 %s 3)','C##d(1 %s)','I(Cd)(1 , %s)','I(I(C))(1 %s) )','I(K)(1 %s)','( I(C)(1 %s) )','T(I)(1 %s)','CALL(I,C)(1 %s)','I(C) (I(%s))',
        'I(C)(I(C)(%s))','P(C,d)(P(C,d)(1 %s) , %s)','I(C) NIL (1 %s)','I(Cz)(%s)','I(%s C)(1 %s)','I(C)(1)(%s)','C##d(1 , I(C)(%s))','x##1(1 %s)','1 I(C %s (2))']
made=['P(q,b)','P(q,c)','P(q,f)','P(q,g)','P(q,h)(1)','2 P(q,b)','P(q,b) 3','P(q,c) P(q,b)','qb','qh(1)','P(q,e) 1 P(q,b)','CALL(P(q,h),1)','P(q,i)(2) P(q,b)','CALL(P(q,i),1) qb','P(q,g)(3)','P(q,g) (P(q,b)']
texts=[w%b for t in behind for b in [t.replace('%s',m) for m in ('qb','qc','qe','q1','q2','q3','P(q,1)','P(q,b)','I(qb)','1')] for w in ('#define A %s\nA ;','#define A(x) %s\nA(C) ;','#define A %s\nI(A) ;','#define A ( %s\nA ;')]
texts+=[w%(f,a) for f in ('D','D1','D2','C','G','N','S') for a in made for w in ('#define A CALL(%s,%s)\nA ;','#define A(x) CALL(%s,%s)\nA() ;','#define A CALL(%s,%s) z\nI(A) ;','#define A TWICE(%s,%s)\nA ;','#define A CALL2(%s,%s,1)\nA ;','#define A CALL2(%s,1,%s)\nA ;')]
# a parameter that is called, or stands alone, in what is called later
texts+=[f'#define A(x) {w}\n{u}' for f in ('D','D1','D2','C','Cd','G','N','S') for a in ('x(1)','x()','2 x(1)','x(1) 2','x','I(x)(1)','x(x(1))','I(x(1))') for w in (f'CALL({f},{a})',f'TWICE({f},{a})',f'CALL2({f},{a},1)',f'CALL2({f},1,{a})',f'I({f})({a})',f'P({f},)({a})')
        for q in ('qh','qi','qj','qk','I','qb') for u in (f'A({q}) ;',f'I(A({q})) ;')]
K=collections.Counter()
for t in texts:
    open(T+'/a.c','w').write(H+t+'\n'); e=subprocess.run(['clang','-E','-P','-w','a.c'],cwd=T,capture_output=True)
    if e.returncode: K['refused by clang']+=1; continue
    open(T+'/e.c','wb').write(e.stdout); x,y=dump(N,'e.c'),dump(N,'a.c'); K['right' if x==y else 'WRONG']+=1
    if M: K['main '+('right' if dump(M,'a.c')==x else 'wrong')]+=1
    if x!=y: print(t.replace('\n',' | '),'| clang',b' '.join(x[1]).decode(),'| new',y[0],b' '.join(y[1]).decode())
subprocess.run(['rm','-r',T]); print(len(texts),'programs',dict(K)); sys.exit(1 if K['WRONG'] or not K['right'] else 0)
