#!/usr/bin/env python3
# crlong.py COUNT SEED [TILE]: strings, comments, directives, skipped groups, macro arguments and runs of blanks of up to 20 KiB, longer than the lexer's check
# of the text runs ahead, with carriage returns anywhere in them, in files and headers. CRB names the three builds to compare, as `M27 R1 RC`; WF0C is the
# kit's directory.
import subprocess,os,collections,random,sys,concurrent.futures as cf
W=os.environ['WF0C']+'/bin/'; T='/dev/shm/crlong.%d'%os.getpid(); os.makedirs(T); TILE=sys.argv[3] if len(sys.argv)>3 else ''
R=random.Random(int(sys.argv[2])); N=int(sys.argv[1])
CRS=['\r','\r\n','\\\r','\\\r\n','\r\r\n','\\ \r','\n\r','\\\n\r','\\\r\r']
def body(R,n,ch,cr,k):
    # n characters with k carriage returns of the kinds cr at random places
    s=[ch(i) for i in range(n)]
    for _ in range(k): s[R.randrange(n)]=R.choice(cr)
    return ''.join(s)
def big(R): return R.choice([R.randrange(3900,4300),R.randrange(8000,8400),R.randrange(100,3000),R.randrange(5000,20000),R.randrange(12200,12400)])
def piece(R,i):
    n=big(R); k=R.choice([1,1,2,5,40]); SP=['\\\r','\\\r\n','\\ \r','\\\n','\\\t\r\n']; w=lambda j:'abcdefg hi,'[j%11] ; x=lambda j:'x'; r=R.randrange(17); cr=R.sample(CRS,R.choice([1,1,2,4]))
    if r==0: return '/*'+body(R,n,w,cr,k)+'*/ int l%d = __LINE__;\n'%i
    if r==1: return '//'+body(R,n,w,SP,k)+'\r int l%d = __LINE__;\n'%i
    if r==2: return 'char s%d[] = "%s"; int l%d = __LINE__;\n'%(i,body(R,n,x,SP,k),i)
    if r==3: return '#define D%d %s\rint l%d = __LINE__;\n'%(i,body(R,n,lambda j:'a+ '[j%3],SP,k),i)
    if r==4: return '#if 0\r%s\r#endif\rint l%d = __LINE__;\n'%(body(R,n,w,cr+['\r#if 1\r#endif\r','\r#else\r','\n#if 0\n#endif\n'][:R.randrange(4)],k),i)
    if r==5: return '#define F%d(...) #__VA_ARGS__\rchar s%d[] = F%d(%s); int l%d = __LINE__;\n'%(i,i,i,body(R,n,w,['\r','\r\n','\n'],k),i)
    if r==6: return 'int a%d \\%s\r = 1; int l%d = __LINE__;\n'%(i,' '*n,i)
    if r==7: return 'int a%d = %s1; int l%d = __LINE__;\n'%(i,body(R,n,lambda j:' ',['\r','\r\n','\n','\r\r'],k),i)
    if r==8: return 'int %s_%d; int l%d = __LINE__;\n'%(body(R,min(n,900),x,SP,min(k,9)),i,i)
    if r==9: return '\r'*R.randrange(1,n)+'int l%d = __LINE__;\n'%i
    if r==10: return ''.join('int v%d_%d;%s'%(i,j,R.choice(['\r','\n','\r\n'])) for j in range(n//14))+'int l%d = __LINE__;\n'%i
    if r==11: return '#pragma omp %s\rint l%d = __LINE__;\n'%(body(R,n,w,SP,k),i)
    if r==12: return '#line %d "n%d.c"\rint l%d = __LINE__; char f%d[] = __FILE__;\r'%(R.randrange(1,9999),i,i,i)
    if r==13: return '#include "%s"\rint l%d = __LINE__;\r'%(R.choice(['a.h','b.h']),i)
    if r==14: return '#if 1 %s\rint l%d = __LINE__;\r#endif\r'%(body(R,n,lambda j:' ',SP,k),i)
    if r==15: return '#if 1 /*%s*/ + 1\rint l%d = __LINE__;\r#endif\r'%(body(R,n,x,cr,k),i)
    return "char c%d = 'a'; /**/ // %s\nint l%d = __LINE__;\n"%(i,'y'*n,i)
def text(R,m,b=0): return R.choice(['','','\r','int first;\r','\n'*R.randrange(5000),'/*'+'z'*R.randrange(9000)+'*/'])+''.join(piece(R,b+i) for i in range(m))
def job(s):
    R=random.Random(s); d='%s/%d'%(T,s); os.makedirs(d); w=lambda f,t:open(d+'/'+f,'wb').write(t.encode('latin1'))
    w('a.h','extern int ah;\r'+text(R,R.randrange(3),100).replace('#include "a.h"','').replace('#include "b.h"','')); w('b.h','#pragma once\r\n'+text(R,2,200).replace('#include "a.h"','').replace('#include "b.h"',''))
    n=R.choice([1,1,3]); 
    for i in range(n): w('f%d.c'%i,text(R,R.randrange(1,6)))
    r=[]
    for b in tuple(os.environ['CRB'].split()):
        p=subprocess.run([W+b+('/buster-wf' if TILE and b!='RC' else '/buster-cc'),'-w']+(['--tile-target',TILE] if TILE and b!='RC' else [])+['-c']+['f%d.c'%i for i in range(n)],cwd=d,capture_output=True,timeout=20); o=[]
        for f in sorted(os.listdir(d)):
            if f.endswith('.o'): o.append((f,open(d+'/'+f,'rb').read())); os.remove(d+'/'+f)
        r.append((p.returncode,o,p.stderr if not(TILE) else b''))
    ok=r[0]==r[1]==r[2] if not TILE else r[0]==r[1]
    if ok:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,ok,r[1][0],[(x[0],x[2][:110]) for x in r]
K=collections.Counter()
with cf.ThreadPoolExecutor(3) as p:
    for s,ok,e,r in p.map(job,range(int(sys.argv[2]),int(sys.argv[2])+N)):
        K[('same','compiles' if e==0 else 'refused') if ok else 'DIFFERENT']+=1
        if not ok and K['DIFFERENT']<6: print(s,r)
print(dict(K),T if K['DIFFERENT'] else '')
