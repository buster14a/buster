#!/usr/bin/env python3
# exprfuzz.py BASE NEW COUNT SEED: operands that are only typed (sizeof, typeof, _Generic, __auto_type) full of operators, brackets, casts and `?:`, right and
# broken ones: exit codes, messages and objects of two builds. Differences are kept in /dev/shm/declfuzz/diff
import random,sys,os,collections,concurrent.futures as cf; sys.dont_write_bytecode=True; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import declfuzz as F
B,N=['/root/wf0c/bin/%s/buster-cc'%x for x in sys.argv[1:3]]; OUT='/dev/shm/declfuzz/diff'; os.makedirs(OUT,exist_ok=True)
def e(r,d=0):
    k=r.random()
    if d>4 or k<.3: return r.choice(['a','b','p','s.m','q->m','1','2u','3L','1.5','c','p[1]','arr[a]','f(a)','f(a, b)','(a)','-a','!a','++a','a++','*p','&a','(int)b','(char)1','(T)a','(T *)p','sizeof a','sizeof(T)','(int[2]){1, 2}','(struct S){1}','"xy"'])
    if k<.62: return e(r,d+1)+r.choice([' + ',' - ',' * ',' / ',' & ',' | ',' ^ ',' && ',' || ',' == ',' < ',' << ',' >> ',', ',' = ',' += ',' % ',' >= '])+e(r,d+1)
    if k<.72: return e(r,d+1)+' ? '+e(r,d+1)+' : '+e(r,d+1)
    if k<.82: return '('+e(r,d+1)+')'
    if k<.88: return '('+r.choice(['int','char','T','unsigned long','T *','float','struct S','int (*)[2]'])+')'+e(r,d+1)
    if k<.93: return 'arr['+e(r,d+1)+']'
    if k<.96: return '({ int z = '+e(r,d+1)+'; z; })'
    return r.choice(['-','~','!','*','&','++'])+e(r,d+1)
def one(i):
    r=random.Random(i); o='typedef long T; struct S { int m; }; int f(); void g(int a, int b, char c, T *p, struct S s, struct S *q) { int arr[5]; '
    x=e(r); m=r.choice([0,0,1,1,2,3])
    if m:
        T=F.TOK.findall(x)
        for _ in range(m):
            j=r.randrange(len(T)); k=r.random()
            if k<.35: T[j]=''
            elif k<.75: T[j]=T[j]+r.choice(['(',')','[',']','[','{','}','?',':',','])
            else: h=r.randrange(len(T)); T[j],T[h]=T[h],T[j]
        x=''.join(T)
    o+=r.choice(['a = sizeof(%s);','a = sizeof %s;','__typeof__(%s) v;','a = _Generic(%s, int: 1, long: 2, default: 3);','a = sizeof(%s) + 1;','__auto_type v = %s;','a = __builtin_choose_expr(1, sizeof(%s), 2);','struct S w = { sizeof(%s) };','int w[sizeof(%s)];'])%x+' }\nint h(int a) { return a; }\n'
    c='/dev/shm/declfuzz/e%d'%os.getpid(); open(c+'.c','w').write(o); a=F.run(B,c+'.c',c+'.a'); b=F.run(N,c+'.c',c+'.b')
    if a!=b: k='%s/e%d.c'%(OUT,i); open(k,'w').write(o); return (i,a[0],b[0],k)
    return 'ok' if a[0]==0 else 'refused' if a[0]>0 else 'crash of both'
if __name__=='__main__':
    n,s=int(sys.argv[3]),int(sys.argv[4]); C=collections.Counter()
    with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','3'))) as x:
        for v in x.map(one,range(s*1000000,s*1000000+n),chunksize=100):
            if isinstance(v,tuple): C['DIFFERENT']+=1; print(v) if C['DIFFERENT']<8 else 0
            else: C[v]+=1
    print(dict(C))
