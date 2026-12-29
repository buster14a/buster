#!/usr/bin/env python3
# constfuzz.py BASE NEW COUNT SEED [JOBS]: conditions whose operands are constants that don't fit an instruction (64-bit, floating, pointers, 128-bit) under casts, signs and
# operators, among ones that aren't constant: which arms are left out decides the object. Exit codes, messages and objects of two builds; differences stay in /dev/shm/constfuzz.
import os,sys,random,subprocess,collections,concurrent.futures as cf
W=os.environ['WF0C']; B,N=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
D='/dev/shm/constfuzz'; os.makedirs(D+'/diff',exist_ok=True)
IT=['int','unsigned','long','unsigned long','long long','unsigned long long','short','unsigned char','_Bool','char','__int128','unsigned __int128','const long','volatile unsigned long','size','enum e']
FT=['double','float','long double','_Float16']; PT=['void *','char *','int *','const char *','struct s *','long **','fp']
C=['5000000000','5000000000u','5000000000ul','0x100000000','0xffffffffffffffff','0x8000000000000000','9223372036854775807','4294967296','4294967295','2147483648','0x80000000','0','1','2','-1','7','0ull','1.5','0.0','1.5f','0.0f','2.5L','0.0L','1e300','0x1p-1','(void *)0',"'a'",'K','BIG','sizeof(long)','(char *)5000000000','(void *)0x100000000','2.0i']
V=['x','l','u','d','p','s.a','*p','a[1]','g()','G','fl','!x','x++']
def e(r,d):
    k=r.random()
    if d<=0 or k<.28: return r.choice(C) if r.random()<.78 else r.choice(V)
    if k<.55: return f'({r.choice(IT if (q:=r.random())<.62 else PT if q<.82 else FT)})'+(f'({e(r,d-1)})' if r.random()<.55 else r.choice(C))
    if k<.66: return r.choice(['!','-','~','+','!!','- -'])+f'({e(r,d-1)})'
    if k<.80: return f'({e(r,d-1)} {r.choice(["+","-","*","/","%","&","|","^","<<",">>","==","!=","<",">","<=",">="])} {e(r,d-1)})'
    if k<.90: return f'({e(r,d-1)} {r.choice(["&&","||"])} {e(r,d-1)})'
    if k<.95: return f'({e(r,d-1)} ? {e(r,d-1)} : {e(r,d-1)})'
    return r.choice(['(x, %s)','({ %s; })','__builtin_expect(%s, 1)','(%s)','__extension__ (%s)','_Generic(0, int: %s)','__builtin_choose_expr(1, %s, 0)'])%e(r,d-1)
def stmt(r,d):
    c=e(r,r.randint(1,3)); k=r.randint(0,11); b=lambda: '{ '+stmt(r,d-1)+' }' if d>0 and r.random()<.35 else r.choice(['l = h(1);','x += 2;','return x;','d = 2;','h(l);',';'])
    return {0:lambda:f'if ({c}) {b()}',1:lambda:f'if ({c}) {b()} else {b()}',2:lambda:f'while ({c}) {{ {b()} break; }}',3:lambda:f'do {{ {b()} }} while ({c} && x--);',4:lambda:f'for (; {c}; ) {{ {b()} break; }}',
        5:lambda:f'l = ({c}) || x;',6:lambda:f'x = ({c}) && h(x);',7:lambda:f'l = ({c}) ? h(1) : h(2);',8:lambda:f'h(!({c}));',9:lambda:f'd = {c};',10:lambda:f'l = (long)({c});',11:lambda:f'x = !!({c}) + ({e(r,1)} ? 1 : x);'}[k]()
def prog(r):
    o='typedef unsigned long size; typedef int (*fp)(void); enum e { K = 3 }; struct s { long a; }; extern int G; int g(void); int h(long);\n#define BIG 0x123456789abc\n'
    for i in range(r.randint(1,3)): o+=f'int f{i}(int x, long l, unsigned long u, double d, int *p, int *a, struct s s, float fl)\n{{\n'+''.join('    '+stmt(r,2)+'\n' for _ in range(r.randint(1,5)))+'    return x + (int)l + (int)d;\n}\n'
    return ('#pragma STDC FENV_ACCESS ON\n' if r.random()<.08 else '')+o
def run(b,c,o):
    if os.path.exists(o): os.unlink(o)
    q=subprocess.run([b,'-w','-c',c,'-o',o],capture_output=True); return q.returncode,q.stderr+q.stdout,open(o,'rb').read() if os.path.exists(o) else b''
def one(i):
    t=prog(random.Random(SEED*1000003+i)); f=f'{D}/{os.getpid()}.c'; open(f,'w').write(t); a=run(B,f,f[:-1]+'a.o'); b=run(N,f,f[:-1]+'b.o')
    if a!=b: k=f'{D}/diff/{SEED}_{i}.c'; open(k,'w').write(t); return 'DIFFERENT',(i,a[0],b[0],'message' if a[1]!=b[1] else 'object',k)
    return ('ok' if a[0]==0 else 'refused' if a[0]==1 else 'crash of both',None)
K=collections.Counter()
with cf.ProcessPoolExecutor(JOBS) as x:
    for k,v in x.map(one,range(COUNT),chunksize=32):
        K[k]+=1
        if v and K[k]<=10: print(*v)
print(dict(K))
