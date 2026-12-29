#!/usr/bin/env python3
# specorder.py BASE NEW [OPTION...]: every order of the words of every type, with a qualifier or a storage class among them, in locals with sixteen
# initializers, for loops, casts, sizeof, parameters, members and objects: two builds have to write the same object or refuse with the same words. A name is a
# build of buster-cc, or NAME/buster-opt. WF0C is the kit's directory.
import subprocess,itertools,os,sys,collections,concurrent.futures as cf
W=os.environ['WF0C']+'/bin/'; A,B=sys.argv[1:3]; X=sys.argv[3:]; D='/dev/shm/so.%d'%os.getpid(); os.makedirs(D)
base=['int','long','short','char','unsigned','signed','long long','long int','short int','unsigned int','signed int','unsigned long','unsigned short','unsigned char','signed char','unsigned long int','unsigned long long','unsigned long long int','long long int','unsigned short int','signed long','signed long long int','float','double','long double','_Bool','__int128','unsigned __int128','T','struct S']
P=set()
for b in base:
    for q in ('','const','volatile','static','register','const volatile','_Alignas(16)','__attribute__((unused))','extern','const const','restrict'):
        w=[x for x in (b.split() if b!='struct S' else [b])]+([q] if q.startswith('_') else q.split())
        for p in set(itertools.permutations(w)): P.add(' '.join(p))
P=sorted(P); I=['0','1','-1','l','i','u','c','d','i + 1','l * 2','l > 3','g(l)','5000000000','p[1]','(char)l','i ? l : 1']
F=['int f%d(long l, int i, unsigned u, char c, double d, long* p) { %s v = %s; return (int)v; }','int f%d(long l, int i, unsigned u, char c, double d, long* p) { %s w = 3, v = %s; return (int)v + (int)w; }','int f%d(long l, int i, unsigned u, char c, double d, long* p) { for (%s v = %s; ; ) return (int)v; }','int f%d(long l, int i, unsigned u, char c, double d, long* p) { %s *q = 0, v; v = %s; return (int)v + !q; }']
C=[]
for t in P:
    # One file a type and place: an order that is no C drops out with its file, not with others.
    for k,f in enumerate(F): C.append((t,k,'typedef long T; struct S { int a; }; long g(long);\n'+'\n'.join(f%(n,t,x) for n,x in enumerate(I))+'\n'))
    C.append((t,'type','typedef long T; struct S { int a; }; long g(long);\n%s x; %s f(%s a, %s); struct m { %s a; }; int s = sizeof(%s); int u(long l) { return (int)sizeof((%s)l) + (int)sizeof(struct m); }\n'%((t,)*7))); C.append((t,'cast','typedef long T; long g(long);\nlong u(long l, double d) { return (long)(%s)l + (long)(%s)d; }\n'%(t,t))); C.append((t,'object','typedef long T; struct S { int a; };\n%s x; %s *y; extern %s z[3];\nvoid* h(void) { return &x; }\n'%(t,t,t)))
A,B=[x+'/buster-cc' for x in (A,B)] if '/' not in A else (A,B)
def one(a):
    i,(t,k,c)=a; f='%s/%d.c'%(D,i); open(f,'w').write(c); r=[]
    for n,b in enumerate((A,B)):
        o='%s/%d.%d.o'%(D,i,n); p=subprocess.run([W+b]+X+['-w','-c',f,'-o',o],capture_output=True); r.append((p.returncode,open(o,'rb').read() if p.returncode==0 else p.stderr))
        if p.returncode==0: os.remove(o)
    os.remove(f); return (t,k),r
K=collections.Counter(); S=collections.Counter()
with cf.ThreadPoolExecutor(4) as p:
    for j,r in p.map(one,enumerate(C)):
        K['same, compiles' if r[0]==r[1] and r[0][0]==0 else 'same, refused' if r[0]==r[1] else 'other message' if r[0][0]==r[1][0]==1 else 'DIFFERENT']+=1
        if r[0]!=r[1]: S[j]+=1
print(len(P),'orders,',len(C),'files',dict(K)); print(len(S),list(S)[:12])
