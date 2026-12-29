#!/usr/bin/env python3
# cutfuzz.py PRINTER MAINS SEED COUNT: programs whose macro calls are cut: by line ends, by the end of a header, by directives between a name and its `(` or between
# arguments, and by the end of the tile, for which each program is read with eight small --tile-target. PRINTER and MAINS are builds with hook.py's patch. All readings
# have to give the same tokens, and clang's if clang takes the program (clang -E, read by PRINTER); if it doesn't, main's exit code. Differences stay in /dev/shm/cutfuzz.
import collections, concurrent.futures as cf, os, random, re, shutil, subprocess, sys
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; B=W+sys.argv[1]+'/buster-cc'; M=W+sys.argv[2]+'/buster-cc'; SEED=int(sys.argv[3]); COUNT=int(sys.argv[4]); OUT='/dev/shm/cutfuzz'; os.makedirs(OUT,exist_ok=True)
toks=lambda t: re.sub(rb'(?<!\S)\d+:',b'',b' '.join(re.sub(rb'@\d+',b'',t).split())).split()
ODD=[0] # whether the program may have half a pair of parentheses in a macro
def text(R,ps,fns,objs,va):
    o=[]
    for _ in range(R.choice([0,1,1,2,2,3,4,6])):
        r=R.random()
        if ps and r<.34: o.append(R.choice(ps))
        elif r<.50: o.append(R.choice(objs))
        elif r<.64: f,n=R.choice(fns); o.append('%s(%s)'%(f,', '.join(R.choice(ps+objs+['1','']) for _ in range(n))))
        elif r<.70: o.append(R.choice(fns)[0])
        elif r<.76 and ps: o.append('%s(%s)'%(R.choice(ps),R.choice(ps+['1','1','2'])))
        elif r<.80 and ps: o.append('#'+R.choice(ps))
        elif r<.85: o.append('%s ## %s'%(R.choice(ps+objs+['v']),R.choice(ps+objs+['1'])))
        elif r<.89 and va: o.append('__VA_ARGS__')
        elif r<.89+.03*ODD[0]: o.append(R.choice(['(',')','(',',']) )
        else: o.append(R.choice(['+','x','7','"s"','<','2.5','__LINE__','- 1',', x']))
    return ' '.join(o)
def use(R,fns,objs,d=0):
    r=R.random()
    if r<.30: return [R.choice(objs)]
    if r<.85:
        f,n=R.choice(fns); o=[f]
        if R.random()<.08: return o
        o.append('(')
        for i in range(n if R.random()<.995 else n+1):
            if i: o.append(',')
            for _ in range(R.choice([0,1,1,1,2,3])):
                o+=use(R,fns,objs,d+1) if d<3 and R.random()<.45 else [R.choice(['1','y','( 2 , 3 )','+','"t"','( )','z','3.5']+objs)]
        o.append(')')
        if R.random()<.15: o+=['(',R.choice(['1','y',''] ),')']
        return o
    return [R.choice(['+','k','5','( 6 )','"u"',';'])]
def program(R,d):
    ODD[0]=R.random()<.12
    objs=['A','B','D','E1','N','q']; fns=[('F',1),('G',1),('H',2),('I',2),('Z',0),('L',3),('V',1)]; o=[]
    for f,n in fns:
        ps=['p','r','s'][:n]; va=f=='V'; o.append('#define %s(%s) %s\n'%(f,', '.join(ps+(['...'] if va else [])),text(R,ps,fns,objs,va) if f!='V' or R.random()<.5 else ', p'))
    for x in objs[:-1]: o.append('#define %s %s\n'%(x,R.choice(['F','G','1','','q']+(['( 1','F ( 2','H ( 3 ,'] if ODD[0] or R.random()<.05 else ['H'])+[text(R,[],fns,objs,False),text(R,[],fns,objs,False)])))
    if R.random()<.35: o.append('#undef G\n#define G(p) , p\n')
    if R.random()<.35: o.append('#undef F\n#define F(p) %s\n'%R.choice(['p','p 1','( p )','p , p','x','p p']))
    if R.random()<.25: o=[R.choice(['\n','int w ;\n'])]+o
    u=[]
    for _ in range(R.randrange(2,14)):
        u+=use(R,fns,objs)
        if R.random()<.25: u+=['G','(',R.choice('123'),')']*R.randrange(1,40 if R.random()<.1 else 6)
        if R.random()<.4: u.append(';')
    # The cuts: 0 none, a line end, a directive on a line of its own, the end of a header.
    hs=0; cur=[]; line=[]; main=[]; k=R.choice([0,.02,.08,.3]); kd=R.choice([0,.02,.06]); kh=R.choice([0,0,.03,.08]); depth=0; at=[]
    for t in u:
        line.append(t)
        if R.random()<k: line.append('\n'*R.choice([1,1,1,2,5]))
        if R.random()<kd: line.append('\n'+R.choice(['#define UN%d 1'%R.randrange(9),'#if 1\n#endif','#if 0\nF ( G (\n#else\n#endif','#undef UN','#ifdef F\n#endif','#','#line %d'%R.randrange(1,99),'/* a\n b */','#if F ( 1 ) + 1\n#endif' if R.random()<.05 else '#ifndef F\n)\n#endif'])+'\n')
        if R.random()<kh and hs<6:
            open('%s/h%d.h'%(d,hs),'w').write(' '.join(line)+R.choice(['','\n','\n\n',' // c'])); line=['\n#include "h%d.h"\n'%hs]; hs+=1
            if hs>1 and R.random()<.5: # what is in front of it goes to the main file
                pass
            main.append(' '.join(line)); line=[]
    main.append(' '.join(line)); return ''.join(o)+' '.join(main)+'\n;\n'
def run(b,d,f,*a):
    try: r=subprocess.run([b,'-c',*a,f],cwd=d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return 'timeout',[],b''
    return r.returncode,toks(r.stdout),r.stderr
def job(i):
    R=random.Random(SEED*1000003+i); d='/dev/shm/cf.%d'%os.getpid(); shutil.rmtree(d,ignore_errors=True); os.makedirs(d); open(d+'/t.c','w').write(program(R,d))
    def keep(k): z='%s/%d_%d.%s'%(OUT,SEED,i,k); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return z
    try: c,g=[subprocess.run([cc,'-w','-E','t.c'],cwd=d,capture_output=True,timeout=10) for cc in ('clang','gcc')]
    except subprocess.TimeoutExpired: return i,'clang takes too long',''
    a=run(B,d,'t.c')
    for t in [R.randrange(16,24) for _ in range(3)]+[R.randrange(16,81) for _ in range(4)]+[R.randrange(80,400)]:
        x=run(B,d,'t.c','--tile-target',str(t))
        if x[0]!=a[0] or (a[0]==0 and x[1]!=a[1]):
            open(d+'/tile','w').write(str(t))
            if c.returncode: return i,'refused by clang, other at a tile target',keep('badtile')
            return i,'tile',keep('tile')
    if c.returncode:
        m=run(M,d,'t.c'); return (i,'refused by clang, as main','') if m[0]==a[0] else (i,'refused by clang, main says %s and we %s'%(m[0],a[0]),keep('exit'))
    open(d+'/clang.c','wb').write(c.stdout); w=run(B,d,'clang.c')
    if a[0]!=0: return i,'we refuse, clang takes',keep('refused')
    if a[1]!=w[1]:
        # In a call over several lines __LINE__ is the first one for gcc, and the last one for clang.
        n=w[1]
        if g.returncode==0: open(d+'/gcc.c','wb').write(g.stdout); n=run(B,d,'gcc.c')[1]
        if len(a[1])!=len(w[1]) or len(n)!=len(w[1]) or not all(x==y or x==z or (x.isdigit() and y.isdigit()) for x,y,z in zip(a[1],w[1],n)): return i,'tokens',keep('tokens')
        return i,'right but for a line',''
    return i,'right',''
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as x:
    for i,k,z in x.map(job,range(COUNT),chunksize=16): K[k]+=1; X[k]+=[z] if z else []
print(dict(K)); [print(k,*v[:8]) for k,v in X.items() if v]
