#!/usr/bin/env python3
# tablefuzz.py NEW SEED COUNT: small files that fill the tables of members, arrays, enumerators, signatures and cases to random points, with records that
# are read only when their size is asked for. What the file computes about them has to be what clang computes. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, random, subprocess, sys
B=os.environ['WF0C']+'/bin/'+sys.argv[1]+'/buster-cc'; T='/dev/shm/tablefuzz.%d'%os.getpid(); os.makedirs(T)
S=['char','short','int','long','unsigned char','float','double','void*','int*','_Bool','unsigned','long long']
def program(s):
    R=random.Random(s); o=[R.choice(['','','','#include <stddef.h>\n','#include <stdio.h>\n#include <string.h>\n'])+'typedef __SIZE_TYPE__ usize;\n']; recs=[]; arrs=[]; ens=[]; fns=[]; tds=[]; q=[]
    big=R.choice([3,8,20,40,40])
    for i in range(R.randrange(3,R.choice([8,25,60]))):
        r=R.random()
        if r<.42 or not recs:
            n=R.randrange(1,big+1); m=[]; names=[]
            for j in range(n):
                k=R.random(); nm='m%d_%d'%(i,j)
                if recs and (k<.16 or (j==0 and R.random()<.5)): m.append('struct r%d %s%s;'%(R.choice(recs)[0],nm,R.choice(['','','[%d]'%R.randrange(1,5)])))
                elif recs and k<.2: m.append('struct r%d* %s;'%(R.choice(recs)[0],nm))
                elif tds and k<.27: m.append('%s %s;'%(R.choice(tds),nm))
                elif k<.33: m.append('%s %s[%d]%s;'%(R.choice(S),nm,R.randrange(1,9),R.choice(['','[%d]'%R.randrange(1,4)])))
                elif k<.37: m.append('%s { int a%s; char b%s; } %s;'%(R.choice(['struct','union']),nm,nm,nm))
                elif k<.41: m.append('unsigned %s : %d;'%(nm,R.randrange(1,20))); continue
                elif k<.44: m.append('int (*%s)(%s);'%(nm,R.choice(['void','int, long','struct r%d'%(recs[0][0] if recs else i)])))
                else: m.append('%s %s;'%(R.choice(S),nm))
                names.append(nm)
            o.append('struct r%d { %s }%s;\n'%(i,(R.choice([' ',' ','\n    '])).join(m),R.choice(['','','','',' __attribute__((packed))']))); recs.append((i,names))
        elif r<.56: o.append('extern %s v%d[%d]%s;\n'%(R.choice(S+['struct r%d'%R.choice(recs)[0]]),i,R.randrange(1,40),R.choice(['','[%d]'%R.randrange(1,9),'[2][%d]'%R.randrange(1,9)]))); arrs.append(i)
        elif r<.66:
            n=R.randrange(1,30); o.append('enum e%d { %s };\n'%(i,', '.join('E%d_%d%s'%(i,j,' = %d'%R.randrange(-9,99) if R.random()<.2 else '') for j in range(n)))); ens.append((i,n))
        elif r<.76: o.append('typedef %s t%d%s;\n'%(R.choice(S+['struct r%d'%R.choice(recs)[0]]),i,R.choice(['','','[%d]'%R.randrange(1,6)]))); tds.append('t%d'%i)
        elif r<.9: 
            ps=[R.choice(S+['struct r%d*'%R.choice(recs)[0],'struct r%d'%R.choice(recs)[0]]) for _ in range(R.randrange(0,9))]; o.append('%s f%d(%s);\n'%(R.choice(S),i,', '.join(ps) or 'void')); fns.append(i)
        else: o.append('long long c%d(int n) { switch (n) { %s default: return %d; } }\n'%(i,' '.join('case %d: return 0x%xLL;'%(1000*j+R.randrange(1000),R.getrandbits(50)) for j in range(R.randrange(1,24))) ,i)); 
    for i,names in R.sample(recs,min(len(recs),R.randrange(1,12))):
        q.append('sizeof(struct r%d)'%i)
        for nm in R.sample(names,min(len(names),5)): q.append('__builtin_offsetof(struct r%d, %s)'%(i,nm)); q.append('sizeof(((struct r%d*)0)->%s)'%(i,nm))
    q+=['sizeof v%d'%i for i in arrs]+['sizeof v%d[0]'%i for i in arrs]+['(usize)E%d_%d'%(i,R.randrange(n)) for i,n in ens]+['sizeof(%s)'%t for t in tds]+['sizeof(f%d) * 0 + sizeof(*&f%d)'%(i,i) for i in fns[:0]]
    R.shuffle(q); w=R.randrange(1,4); h=max(1,len(q)//w)
    for k in range(w): o.insert(len(o) if k==0 or R.random()<.5 else R.randrange(len(o)//2+1,len(o)+1),'') ; o.append('usize q%d[] = { %s };\n'%(k,', '.join(q[k*h:(k+1)*h] or ['1'])))
    return ''.join(o)
def data(p):
    n=subprocess.run(['objcopy','-O','binary','-j','.data',p,p+'.bin'],capture_output=True); return open(p+'.bin','rb').read() if os.path.exists(p+'.bin') else b''
def values(d,c,o):
    # The arrays q0, q1 ... by a program that prints them: each compiler lays its .data out in its own way.
    p=subprocess.run(c+['-w','-c','f.c','-o',o],cwd=d,capture_output=True)
    if p.returncode: return p.returncode,p.stderr[:160]
    s=subprocess.run(['nm','-S',o],cwd=d,capture_output=True,text=True).stdout; sec=data(d+'/'+o); r=[]
    for l in s.split('\n'):
        w=l.split()
        if len(w)==4 and w[3][0]=='q' and w[3][1:].isdigit(): r.append((w[3],sec[int(w[0],16):int(w[0],16)+int(w[1],16)]))
    return 0,sorted(r)
def job(s):
    d='%s/%d'%(T,s); os.makedirs(d); open(d+'/f.c','w').write(program(s)); a=values(d,['clang','-fno-common'],'a.o'); b=values(d,[B],'b.o')
    if a[0]: r='clang refuses'+('' if b[0] else ', we do not')
    else: r='same' if a==b else 'refused' if b[0]>0 else 'CRASH' if b[0]<0 else 'OTHER VALUES'
    if r in('same','clang refuses'):
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,r,b[1] if b[0] else ''
K=collections.Counter(); X={}
with cf.ThreadPoolExecutor(4) as p:
    for s,r,t in p.map(job,range(int(sys.argv[2]),int(sys.argv[2])+int(sys.argv[3]))):
        K[r]+=1; X.setdefault(r,(s,t))
bad={k:v for k,v in X.items() if k not in('same','clang refuses')}
print(dict(K),bad,T if bad else '')
if not bad: os.rmdir(T)
