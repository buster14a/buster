#!/usr/bin/env python3
# bigfuzz.py BASE NEW COUNT SEED: files with thousands of names, so that the tables of names grow, sets are full and a batch loses its identifiers; objects, messages and exit codes of two builds
import sys,os,random,collections,time,concurrent.futures as cf
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import namefuzz as F
A='abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'; D=A+'0123456789_'
def names(r,n,prof):
    s=set(); out=[]
    while len(out)<n:
        k=r.random(); l=r.choice([3,4,5,6,7,8]) if k<prof[0] else r.choice([9,10,12,16,20,23,24]) if k<prof[1] else r.choice([25,26,31,32,33,40,55,56,57,63,64,65,90])
        x=r.choice(A)+''.join(r.choices(D,k=l-1))
        if x not in s and x not in F.KW and x not in F.PRE: s.add(x); out.append(x)
    return out
def unit(r,pool,prof,size):
    new=names(r,size,prof); old=r.sample(pool,min(len(pool),size//3)) if pool else []; N=list(dict.fromkeys(new+old)); r.shuffle(N); pool+=new; o=[]; V=[]; m=r.random()*r.choice([0,.3,.9]); once=r.random()<.5
    for i,n in enumerate(N):
        k=r.random()
        if k<m*.6: o.append('#define %s %d'%(n,i)); V.append(n)
        elif k<m*.7: o.append('#ifdef %s\nint e%d_;\n#endif'%(n,i))
        else: o.append('int %s = %d;'%(n,i%977) if r.random()<.6 else 'extern int %s;'%n); V.append(n)
        if i%16==15: o.append('int s%d_(void) { return %s; }'%(i,' + '.join(r.choice(V if once else V[-40:]) for _ in range(12))))
    return '\n'.join(o)+'\n'
def one(a):
    B,N,i,F1=a; r=random.Random(i); d='%s/%d'%(F.W,os.getpid()); os.makedirs(d,exist_ok=True); pool=[]; fs=[]; prof=r.choice([(.9,1),(.1,.9),(.1,.2),(.4,.8),(.0,.0),(1,1)])
    nb=r.choice([1,1,1,2,5,9]); big=nb>1 and r.random()<.5
    for j in range(nb): open('%s/t%d.c'%(d,j),'w').write(unit(r,pool,prof,r.choice([300,1500,3000,6000,14000]) if not big else r.choice([9000,22000,30000]))); fs.append('%s/t%d.c'%(d,j))
    b=F.run(N,F1,fs,d+'/b')
    if B=='-': bad=b[0]<0 or b'Sanitizer' in b[1] or b'runtime error' in b[1]; a=b
    else: a=F.run(B,F1,fs,d+'/a'); bad=a!=b
    if bad:
        k='%s/diff/big%d'%(F.W,i); os.makedirs(k,exist_ok=True); [os.replace(f,k+'/'+os.path.basename(f)) for f in fs]; return (i,a[0],b[0],a[1][:200],b[1][:300],k)
    return ('ok' if a[0]==0 else 'refused' if a[0]>0 else 'crash of both')+(' batch' if nb>1 else '')+(' big' if big else '')
if __name__=='__main__':
    B,N=[x if x=='-' or '/' in x else os.environ.get('WF0C','')+'/bin/%s/buster-cc'%x for x in sys.argv[1:3]]; n,s=int(sys.argv[3]),int(sys.argv[4]); C=collections.Counter(); F1=os.environ.get('FLAGS','').split(); os.makedirs(F.W+'/diff',exist_ok=True)
    end=time.time()+float(os.environ.get('SECONDS_MAX','1e9')); x=cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))); at=0
    while at<n and time.time()<end:
        for v in x.map(one,[(B,N,s*1000000+i,F1) for i in range(at,min(n,at+16))]):
            if isinstance(v,tuple):
                C['DIFFERENT']+=1
                if C['DIFFERENT']<6: print(v,flush=True)
            else: C[v]+=1
        at+=16
    x.shutdown(); print(N,F1,dict(C),flush=True)
