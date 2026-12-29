#!/usr/bin/env python3
# image.py BIN CORPUS N: of N units a process each: executed code and constants read, in 64-byte lines, whole functions/objects and 64 KiB windows
import shutil,sys,os,subprocess,bisect,collections
W=os.environ['WF0C']; FIRST=int(os.environ.get('FIRST','1')); b,c,n=sys.argv[1],sys.argv[2],int(sys.argv[3]); r=lambda e:[x.decode() for x in open(f'{W}/args/{c}.{e}','rb').read().split(b'\0')[:-1]]
S=[]
for l in subprocess.run(['nm','-n','-S','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==4 and p[2] in 'tTwWrRdD': S.append((int(p[0],16),int(p[1],16),p[3],p[2]))
A=[s[0] for s in S]
sec={}
for l in subprocess.run(['readelf','-SW',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.replace('[ ','[').split()
    if len(p)>5 and p[0][0]=='[' and p[1].startswith('.'):
        try: sec[p[1]]=(int(p[3],16),int(p[5],16))
        except ValueError: pass
hi=max(a+z for k,(a,z) in sec.items() if k!='.bss' and a>=0x100000); lo=min(a for a,z in sec.values() if a>0x100000)
def where(a):
    for k,(x,z) in sec.items():
        if x<=a<x+z: return k
    return '?'
P=W+'/sde/pinkit/pin -t '+W+'/pin2/obj-intel64/'
U=r('units'); st=len(U)//n; allc=set(); alld=set(); allf=collections.Counter(); per=[]
from concurrent.futures import ThreadPoolExecutor as T
def one(i):
    o=f'/dev/shm/im.{os.getpid()}.{i}'; d=o+'.w'; os.makedirs(d); u=U[i*st+min(FIRST,st-1)]
    subprocess.run((P+f'pmu.so -model 0 -o {o}.c --').split()+[b]+r('flags')+[u],capture_output=True,cwd=d)
    subprocess.run((P+f'lines.so -lo {lo} -hi {hi} -o {o}.d --').split()+[b]+r('flags')+[u],capture_output=True,cwd=d)
    C=set()
    for l in open(o+'.c'):
        q=l.split(); a=int(q[0],16)
        C|=set(range(a>>6,(a+4*int(q[1])>>6)+1))
    D={int(l.split()[0],16)>>6 for l in open(o+'.d')}
    for x in '.c','.d': os.path.exists(o+x) and os.remove(o+x)
    shutil.rmtree(d)
    return C,D
with T(4) as t: R=list(t.map(one,range(n)))
def sy(L):
    s=set()
    for l in L:
        i=bisect.bisect_right(A,(l<<6)+63)-1
        while i>=0 and A[i]+max(1,S[i][1])>l<<6 and len(s)<1e6:
            s.add(i); 
            if A[i]<=l<<6: break
            i-=1
    return s
def show(k,C,D):
    fs=sy(C); ds=sy(D); w={l>>10 for l in C|D}
    print('%-10s code: %4d KiB of lines, %4d functions of %4d KiB, %3d pages; data: %4d KiB of lines, objects of %4d KiB, %3d pages; %2d windows (code %d)'%(k,len(C)>>4,len(fs),sum(S[i][1] for i in fs)>>10,len({l>>6 for l in C}),len(D)>>4,sum(S[i][1] for i in ds)>>10,len({l>>6 for l in D}),len(w),len({l>>10 for l in C})))
for i,(C,D) in enumerate(R[:4]): show('unit %d'%i,C,D)
AC=set().union(*(x[0] for x in R)); AD=set().union(*(x[1] for x in R)); show('all',AC,AD)
print('mean windows %.1f, pages %.1f'%(sum(len({l>>10 for l in C|D}) for C,D in R)/n,sum(len({l>>6 for l in C|D}) for C,D in R)/n))
sc=collections.Counter(where(l<<6) for l in AD); print('data lines by section',dict(sc)); print('largest data:',' '.join('%s:%d'%(S[i][2],S[i][1]) for i in sorted(sy(AD),key=lambda i:-S[i][1])[:24]))
