#!/usr/bin/env python3
# oddone.py BASE NEW SEED COUNT [CHECKED]: lists of plain members, parameters, prototypes, enumerators and objects with one or two odd ones at any place: a
# repeated name, a type that is none, an attribute, a bit-field, a qualifier in an unusual place, a typedef's name with another meaning. Two builds have to
# agree in object, exit code and messages, and clang's verdict and the sizes that the file computes are asked too. WF0C is the kit's directory. With
# ODD_TILE=N two buster-wf at that tile target. With ODD_BATCH=1 NEW compiles four files whose typedefs have the same names and other meanings alone and
# in one process.
import collections, concurrent.futures as cf, os, random, subprocess, sys
W=os.environ['WF0C']+'/bin/'; BUILDS=[sys.argv[1],sys.argv[2]]+sys.argv[5:6]; T='/dev/shm/oddone.%d'%os.getpid(); os.makedirs(T); FLAGS=os.environ.get('ODD_FLAGS','').split()
HEAD='''typedef int I; typedef unsigned char u8; typedef struct S0 { int a; } S0; typedef S0* P0; typedef const int CI; typedef int A3[3]; typedef int F(int); typedef void V; typedef _Bool B; typedef float V4 __attribute__((vector_size(16)));
typedef _Atomic int AI; typedef int al16 __attribute__((aligned(16))); typedef int unal __attribute__((aligned(1))); typedef long double LD; typedef __int128 I128; typedef const char* STR; typedef char** PP; typedef int* const IPC; typedef _Float16 HF; typedef volatile int VI;
struct S1 { char c; long l; }; union U1 { int i; double d; }; enum E1 { E1A, E1B = 7 }; struct open; struct bits { int f : 3; };
'''
TYPES=['int','char','short','long','unsigned','unsigned int','unsigned long','_Bool','float','double','I','u8','S0','struct S0','struct S1','union U1','B','long long']
PTR=['','','*','*','**','* const ','*restrict ','***']
ODD=['CI','A3','V4','AI','al16','unal','LD','I128','STR','PP','IPC','HF','VI','P0','void','V','F','struct open','union S1','struct U1','struct nowhere','enum E1','enum nowhere','signed','signed char','long int','int long','long unsigned','unsigned long long int','short unsigned int','_Complex float','long double','_Float16','__int128','unsigned __int128','char signed','int int','long long long','short long','unsigned float','int unsigned','const int','int const','volatile int','const volatile int','_Atomic int','_Atomic(int)','int volatile','const','unsigned const','const I','I const','const P0','P0 const','register int','static int','extern int','typedef int','inline int','_Alignas(8) int','__extension__ int','__attribute__((aligned(8))) int','int __attribute__((aligned(8)))','struct { int z; }','struct S1 const','typeof(int)','__typeof__(1.0)','notatype','S1','E1','int*','restrict int','_Noreturn int','auto int','_Thread_local int','1','','const const int','B unsigned','I int','int I','unsigned u8','u8 *','struct S0 S0','char const *','float *','double _Complex']
SUF=['']*12+['[2]','[]','[0]','(int)','(void)',' : 3',' : 0',' : 40','[2][3]',' __attribute__((packed))',' __attribute__((aligned(32)))',' __attribute__((unused))',' = 1',', zz',', *zz','[-1]','[n0]','()',' __asm__("x")']
ODDPTR=['* volatile ','*const*','* *','*const *const ','*restrict *','* const restrict ','(*','&','*__attribute__((aligned(4)))','********','* _Atomic ','*unsigned ','***const ','const *','const']
class Gen:
    def __init__(s,R): s.R=R; s.k=0
    def name(s,used):
        R=s.R; r=R.random()
        if used and r<.012: return R.choice(used)
        if r<.03: return R.choice(['I','u8','S0','P0','A3','E1A','S1','int','a','zz'])
        s.k+=1; return 'n%d'%s.k
    def item(s,used,odd,named=True):
        R=s.R; t=R.choice(TYPES); q=R.choice(['']*6+['const ']); p=R.choice(PTR); f=''
        if odd:
            r=R.random()
            if r<.5: t=R.choice(ODD)
            elif r<.7: p=R.choice(ODDPTR)
            elif r<.95: f=R.choice(SUF)
            else: t='';q='const '
        n=s.name(used) if named and R.random()<(.985 if odd else 1) else ''
        if p=='(*': f=R.choice([')(int)',')[3]',')',')(void)']) 
        if n: used.append(n)
        return ('%s%s %s%s%s'%(q,t,p,n,f)).strip()
    def list(s,sep,n,named=True):
        R=s.R; used=[]; at=set(R.sample(range(n),min(n,R.choice([0,0,1,1,1,2])))) if n else set(); return sep.join(s.item(used,i in at,named) for i in range(n)),used
    def decl(s,i):
        R=s.R; r=R.random(); n=R.choice([0,1,2,3,4,5,6,7,8,9,10,15,16,17,18,24,33]) if R.random()<.7 else R.randrange(1,9)
        if r<.34:
            l,u=s.list('; ',max(n,1)); a=R.choice(['']*9+['__attribute__((packed)) ']); t='%s r%d'%(R.choice(['struct','struct','struct','union']),i)
            e='%s%s { %s; };\n'%(t.split()[0]+' '+a,t.split()[1],l) if R.random()<.93 else '%s { %s };\n'%(t,l)
            return R.choice(['']*9+['#pragma pack(2)\n'])+e+R.choice(['',''])+'__SIZE_TYPE__ sz%d = sizeof(%s) + 1000 * _Alignof(%s)%s;\n'%(i,t,t,' + 100000 * __builtin_offsetof(%s, %s)'%(t,R.choice(u)) if u and R.random()<.7 and all(x.isalnum() for x in u) else '')
        if r<.56:
            l,_=s.list(', ',n,R.random()<.8); return '%s%s %sf%d(%s)%s\n'%(R.choice(['','','extern ','static ','static inline ']),R.choice(TYPES+['void','void']),R.choice(['','','*']),i,l+(', ...' if n and R.random()<.06 else ''),R.choice([';',';',' { return 0; }',' {}']))
        if r<.66:
            m=max(n,1); it=[]; at=R.randrange(m)
            for j in range(m):
                s.k+=1; x='e%d'%s.k; v=R.choice(['','','',' = %d'%R.randrange(-5,300)])
                if j==at and R.random()<.7: v=R.choice([' = 2147483647',' = 0xffffffff',' = -2147483648',' = 5000000000',' = 1.5',' = e%d'%(s.k-1),' = 1 + 1',' = (3)',' =',' = 1u',"= 'a'",' = I',' = 0x7fffffff',' __attribute__((unused))',' = -1',' = 077',' = 1ll',' = 1 2']); x=R.choice([x,x,x,x,'I','e%d'%max(1,s.k-1),'int','S0'])
                it.append(x+v)
            return 'enum %s{ %s%s };\n'%(R.choice(['','t%d '%i]),', '.join(it),R.choice(['',',']))+'long ev%d = %s + sizeof(e%d) * 4096;\n'%(i,'e%d'%s.k,s.k)
        if r<.86:
            # A run of file-scope phrases of one form.
            o=[]
            f=R.choice(['extern %s %s%s;','%s %s%s(int);','%s %s%s(void);','typedef %s %s%s;','extern %s %s%s[];','extern %s %s%s(const char *, ...);','%s %s%s(int a, char* b);']); at=R.randrange(max(n,1)); u=[]
            for j in range(max(n,1)):
                t=R.choice(TYPES); p=R.choice(PTR[:6]); x=s.name(u)
                if j==at and R.random()<.8: 
                    if R.random()<.7: t=R.choice(ODD)
                    else: p=R.choice(ODDPTR[:8])
                u.append(x); o.append(f%(t,p,x))
            return R.choice([' ','\n']).join(o)+'\n'
        l,_=s.list('; ',max(n,1)); return 'long g%d(int n0) { %s; return sizeof(int) + n0; }\n'%(i,l)
def program(s):
    R=random.Random(s); g=Gen(R); g.k=0; return HEAD+''.join(g.decl(i) for i in range(R.choice([1,1,2,3,6])))
def run(b,d,o):
    p=subprocess.run(([W+b+'/buster-wf','--tile-target',os.environ['ODD_TILE'],'-w'] if 'ODD_TILE' in os.environ else [W+b+'/buster-cc','-w'])+FLAGS+['-c','f.c','-o',o],cwd=d,capture_output=True)
    return p.returncode,(open(d+'/'+o,'rb').read() if p.returncode==0 else p.stderr)
def other_head(R):
    # The typedefs' names go round among their types.
    N=['I','u8','CI','B','AI','al16','unal','LD','I128','STR','PP','IPC','HF','VI','P0']; t=['int','unsigned char','const int','_Bool','_Atomic int','long','short','long double','__int128','const char*','char**','int* const','_Float16','volatile int','struct S0*','double','struct S0','unsigned long']
    return '#include "h.h"\n'+''.join('typedef %s %s;\n'%(R.choice(t),n) for n in N)+'typedef struct S0 S0; typedef int A3[%d]; typedef %s F(int); typedef void V; typedef float V4 __attribute__((vector_size(16)));\n'%(R.randrange(1,9),R.choice(['int','long','char*']))
COMMON='struct S0 { int a; }; struct S1 { char c; long l; }; union U1 { int i; double d; }; enum E1 { E1A, E1B = 7 }; struct open; struct bits { int f : 3; };\nextern struct S0* common(int a, const struct S1* b, char* c); static inline int inl(struct S0* p, int n) { return p->a + n; }\n'
def batch(s):
    d='%s/%d'%(T,s); os.makedirs(d); open(d+'/h.h','w').write(COMMON); F=[]; R=random.Random(s)
    for i in range(12):
        f='f%d.c'%i; open(d+'/'+f,'w').write(other_head(R)+program(s*100+i)[len(HEAD):]); p=subprocess.run([W+BUILDS[1]+'/buster-cc','-w']+FLAGS+['-c',f,'-o','a%d.o'%i],cwd=d,capture_output=True)
        if p.returncode==0: F.append(i)
    p=subprocess.run([W+BUILDS[1]+'/buster-cc','-w']+FLAGS+['-c']+['f%d.c'%i for i in F],cwd=d,capture_output=True) if F else None
    bad=[i for i in F if not os.path.exists(d+'/f%d.o'%i) or open(d+'/f%d.o'%i,'rb').read()!=open(d+'/a%d.o'%i,'rb').read()]
    if not bad:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,'agree, files %d'%len(F) if not bad else 'DIFFERENT IN A BATCH',bad,p.stderr[:200] if p else ''
def job(s):
    if 'ODD_BATCH' in os.environ: return batch(s)
    d='%s/%d'%(T,s); os.makedirs(d); open(d+'/f.c','w').write(program(s)); r=[run(b,d,'o%d.o'%i) for i,b in enumerate(BUILDS)]
    c=subprocess.run(['clang','-w']+FLAGS+['-fsyntax-only','f.c'],cwd=d,capture_output=True).returncode
    k='agree' if all(x==r[0] for x in r) else 'OTHER MESSAGE' if all(x[0]==1 for x in r) else 'DIFFERENT'
    v='' if (r[1][0]==0)==(c==0) else ', clang takes it' if c==0 else ', clang refuses it'
    if k=='agree':
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,k+(' valid' if r[1][0]==0 else ' refused')+v,[x[0] for x in r],[x[1][:110] if x[0] else '' for x in r]
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ThreadPoolExecutor(int(os.environ.get('JOBS','4'))) as p:
    for s,k,a,m in p.map(job,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
        K[k]+=1
        if len(X[k])<4: X[k].append((s,a,m))
print(dict(K))
for k,v in X.items():
    if not k.startswith('agree'): print(k,*v,sep='\n   ')
if not any(not k.startswith('agree') for k in K): os.rmdir(T)
else: print(T)
