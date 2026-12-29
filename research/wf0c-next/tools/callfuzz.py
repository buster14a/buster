#!/usr/bin/env python3
# callfuzz.py BASE NEW COUNT SEED: direct calls with every mix of arguments that fit their parameters, a few broken: exit codes, messages and objects of two builds
import random,sys,os,collections,concurrent.futures as cf; sys.dont_write_bytecode=True; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import declfuzz as F
B,N=['/root/wf0c/bin/%s/buster-cc'%x for x in sys.argv[1:3]]; OUT='/dev/shm/declfuzz/diff'
I1=['a','b','l','u','c','G','K1','1','0','200000',"'x'",'7u','3L','d','ch','vol']; I3=['q->m','q->n','q->bf','q->c','GP->m','st->m','q->d']
IE=['a + b','-1','*p','q->next->m','arr[a]','(a)','f0()','(char)a','a ? b : l','!a','a++','(a, b)','sizeof a','q->ar[a]','arr[b]','q->inner.z','s.m','a = b','(int)l','q->ar[(a, b)]','({ a; })']
P1=['p','arr','sarr','0']; P3=['q->ar','st->ar']; PE=['&a','p + 1','&arr[1]','a ? p : arr','(int *)q','&q->m','(p)','(int[2]){ a, 2 }']
S1=['q','st','GP','0']; S3=['q->next','st->next','GP->next']; SE=['&s','q + 1','q->next->next','(struct S *)p','(q)']
C1=['"s"','"abc"','0']; CE=['"x" "y"','(char *)p','"s" + a','(void *)0']; V1=P1+S1+C1; V3=P3+S3; VE=PE+SE+CE
BAD=['und','s','p->m','s->m','q->zz','{ 1 }','','pp','a b','q->']
KINDS={'i':(I1,I3,IE),'p':(P1,P3,PE),'s':(S1,S3,SE),'c':(C1,None,CE),'v':(V1,V3,VE)}
def arg(r,t):
    o,m,e=KINDS[t]; k=r.random(); return r.choice(BAD) if k<.004 else r.choice(o) if k<.62 or (m is None and k<.8) else r.choice(m) if k<.80 else r.choice(e)
def one(i):
    r=random.Random(i); P=[('int','i')]*5+[('long','i')]*3+[('unsigned','i'),('unsigned long','i'),('int *','p'),('int *','p'),('struct S *','s'),('struct S *','s'),('const char *','c'),('void *','v'),('long long','i')]+([('char','i'),('short','i'),('_Bool','i'),('double','i')] if r.random()<.25 else [])
    np=[[]]+[[r.choice(P) for _ in range(r.choice([1,1,2,2,3,3,4,5,6,7,8]))] for _ in range(6)]; o='enum { K1 = 5 }; struct S { int m; long n; struct S *next; int ar[3]; int bf : 3; char c; double d; struct { int z; } inner; }; int G; struct S *GP; static int sarr[4];\n'
    for f,n in enumerate(np): o+='%s f%d(%s);\n'%(r.choice(['int','int','long','char','double','unsigned']) if f else 'int',f,', '.join(t for t,_ in n) or 'void')
    o+='int g(int a, int b, long l, int *p, struct S *q, char c, unsigned u, struct S s, struct S *st) { int arr[5]; double d = 1; int **pp = &p; char ch = 1; volatile int vol = 2;\n'
    for _ in range(r.randrange(3,14)):
        f=r.randrange(7); n=np[f]; A=[arg(r,t) for _,t in n]; A=A if r.random()<.995 else A+['1']
        c='f%d(%s)'%(f,', '.join(A)); 
        if r.random()<.01: T=F.TOK.findall(c); j=r.randrange(len(T)); T[j]=r.choice(['',',',')','(','a','->',T[j]*2]); c=''.join(T)
        o+=r.choice(['%s;','%s;','%s;','(void)%s;','a = (int)%s;','if (%s) a = 1;','l += %s;','a = b + %s * 2;','a = b * l + (c - %s);','arr[a] = %s;','return %s;'])%c+'\n'
    o+='return a; }\n'; c='/dev/shm/declfuzz/k%d'%os.getpid(); open(c+'.c','w').write(o); a=F.run(B,c+'.c',c+'.a'); b=F.run(N,c+'.c',c+'.b')
    if a!=b: k='%s/k%d.c'%(OUT,i); open(k,'w').write(o); return (i,a[0],b[0],k)
    return 'ok' if a[0]==0 else 'refused' if a[0]>0 else 'crash of both'
if __name__=='__main__':
    n,s=int(sys.argv[3]),int(sys.argv[4]); C=collections.Counter()
    with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as x:
        for v in x.map(one,range(s*1000000,s*1000000+n),chunksize=100):
            if isinstance(v,tuple): C['DIFFERENT']+=1; print(v) if C['DIFFERENT']<8 else 0
            else: C[v]+=1
    print(dict(C))
