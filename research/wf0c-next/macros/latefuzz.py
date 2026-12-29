#!/usr/bin/env python3
# latefuzz.py BASE NEW SEED COUNT [TILE]: a header whose #defines wait for their names' first use, and a file that meets these names in every way: as
# parameters, in other macros' texts, by # and ##, in conditions, #undef, push_macro and pop_macro, defined again with the same text or another. The
# object, exit code and first message of two builds, and clang's verdict and strings where they differ. With TILE, two buster-wf at that tile target.
import collections, concurrent.futures as cf, os, random, subprocess, sys
W=os.environ['WF0C']+'/bin/'; TILE=sys.argv[5:6]; D='buster-wf' if TILE else 'buster-cc'; T='/dev/shm/late.%d'%os.getpid(); os.makedirs(T)
STRICT=os.environ.get('LATE_FLAGS','').split()
def names(R):
    P=['a','B','x1','ab','NAME','T_9','_q','word_of_8','eight_ch','nine_char','a_name_of_twenty_four_ch','a_name_of_twenty_five_chr','int32','LONG_'+'N'*R.randrange(20,30),'Z'*R.randrange(28,56),'q'*R.randrange(57,64),'FILE','size_t','printf','main_1','L','u8','defined1','__under','$dollar']
    return R.sample(P,R.randrange(3,9))
def text(R,N,ps):
    t=[]
    for _ in range(R.randrange(0,6)):
        r=R.random()
        t.append(R.choice(N+ps*2) if r<.6 else R.choice(['1','2','+','-','(3)','"s"',"'c'",'0x10','1.5','.','L"w"','int','if']) if r<.85 else '%s(%s)'%(R.choice(N),R.choice(N+ps+['1','']))) 
        if ps and R.random()<.12: t[-1]='#'+R.choice(ps)
        elif R.random()<.1: t+=['##',R.choice(N+ps+['1'])]
    return ' '.join(t) if not (t and t[0]=='##') else '1 '+' '.join(t)
def define(R,N,n=None):
    n=n or R.choice(N); s=R.choice([' ',' ','\t','  '])
    if R.random()<.4:
        ps=R.sample(N+['p','r'],R.randrange(0,3)); v=R.random()<.15
        return '#%sdefine%s%s(%s)%s%s\n'%(R.choice(['','',' ']),s,n,', '.join(ps+(['...'] if v else [])),s,text(R,N,ps))
    return '#define%s%s%s%s%s\n'%(s,n,s,text(R,N,[]),R.choice(['','',' // '+R.choice(N),' /* c */',' \\\n  '+R.choice(N)]))
def use(R,N,k):
    r=R.random(); n=R.choice(N); m=R.choice(N)
    e=R.choice(['%s'%n,'%s %s'%(n,m),'%s(%s)'%(n,m),'%s(%s, %s)'%(n,m,R.choice(N)),'%s()'%n,'%s (1)'%n,'%s(%s(%s))'%(n,m,R.choice(N)),'P2(%s, %s)'%(n,m),'P2(%s, 1)'%n])
    if r<.5: return 'const char s%d[] = X2(%s);\n'%(k,e)
    if r<.6: return 'const char s%d[] = X1(%s);\n'%(k,e)
    if r<.7: return '#if%s %s\nint d%d;\n#endif\n'%(R.choice(['def','ndef']),n,k)
    if r<.8: return '#if defined(%s) %s defined %s\nint d%d;\n#endif\n'%(n,R.choice(['&&','||']),m,k)
    if r<.88: return '#if %s %s %s\nint d%d;\n#endif\n'%(n,R.choice(['+','==','||','&&']),R.choice([m,'1']),k)
    return 'struct t%d { int m%d; };\n'%(k,k)
def change(R,N,H):
    n=R.choice(N); r=R.random()
    if r<.3: return '#undef %s\n'%n+(define(R,N,n) if R.random()<.7 else '')
    if r<.5: return '#pragma push_macro("%s")\n#undef %s\n%s'%(n,n,define(R,N,n) if R.random()<.7 else '')
    if r<.7: return '#pragma pop_macro("%s")\n'%n
    if r<.85 and H: return R.choice(H)
    return define(R,N,n)
def program(s):
    R=random.Random(s); N=names(R); H=[define(R,N) for _ in range(R.randrange(2,14))]; seen=set(); K=[]
    for h in H:
        n=h.replace('\t',' ').split('define',1)[1].split('(')[0].split()[0]
        if n not in seen or R.random()<.05: K.append(h)
        seen.add(n)
    if R.random()<.3: K.insert(R.randrange(len(K)+1),'#ifdef %s\n%s#endif\n'%(R.choice(N),define(R,N)))
    if R.random()<.3: K.insert(R.randrange(len(K)+1),'#undef %s\n'%R.choice(N))
    if R.random()<.2: K.insert(R.randrange(len(K)+1),'extern int e_%s;\n'%'x'*R.randrange(1,3))
    B=['#include "h.h"\n','#define X1(...) #__VA_ARGS__\n','#define X2(...) X1(__VA_ARGS__)\n','#define P1(a, b) a##b\n','#define P2(a, b) P1(a, b)\n']
    for k in range(R.randrange(4,20)): B.append(use(R,N,k) if R.random()<.62 else change(R,N,K))
    return ''.join(K),''.join(B)
def run(b,d,o):
    p=subprocess.run([W+b+'/'+D]+(['--tile-target',TILE[0]] if TILE else [])+['-w']+STRICT+['-c','f.c','-o',o],cwd=d,capture_output=True)
    return (p.returncode,open(d+'/'+o,'rb').read() if p.returncode==0 else p.stderr.split(b'\n')[0].replace(b'fatal ',b''))
def job(s):
    d='%s/%d'%(T,s); os.makedirs(d); h,b=program(s); open(d+'/h.h','w').write(h); open(d+'/f.c','w').write(b)
    x,y=run(sys.argv[1],d,'x.o'),run(sys.argv[2],d,'y.o'); same=x==y
    if same:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d); return s,'same ok' if x[0]==0 else 'same refused',''
    return s,'DIFFERENT',str((x[0],y[0],(x[1] if x[0] else b'')[:90],(y[1] if y[0] else b'')[:90],'clang %d'%subprocess.run(['clang','-w']+STRICT+['-fsyntax-only','f.c'],cwd=d,capture_output=True).returncode))
K=collections.Counter(); X=[]
with cf.ThreadPoolExecutor(4) as p:
    for s,r,t in p.map(job,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
        K[r]+=1; X+=[(s,t)] if t else []
print(dict(K)); print('\n'.join('%d %s'%x for x in X[:8]),T if X else '')
if not X: os.rmdir(T)
