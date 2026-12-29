#!/usr/bin/env python3
# zerofuzz.py NEW SEED COUNT: static objects with values that turn out to be zero (`9 * 0`, `7 - 7`) among ones with implied zeros: each object's bytes against clang's, alone and as the second
# file of a batch, whose object has to be the one alone, padding too. Differences stay in /dev/shm/zerofuzz.
import collections, concurrent.futures as cf, os, random, re, shutil, subprocess, sys
B=os.environ.get('WF0C','/root/wf0c')+'/bin/'+sys.argv[1]+'/buster-cc'; SEED=int(sys.argv[2]); COUNT=int(sys.argv[3]); OUT='/dev/shm/zerofuzz'; os.makedirs(OUT,exist_ok=True)
T=['int','char','short','long','unsigned char','double','float','long long','struct S','struct T','union U','_Bool']
PRE='struct S { char c; int i; short s; long l; };\nstruct T { int a[3]; struct S s; char t[5]; };\nunion U { char c; long l; int a[4]; };\n#define LN __LINE__\n#define Z(x) ((x) - (x))\n'
def val(R):
    r=R.random(); n=R.choice([1,7,9,100,0x7f,255])
    return R.choice(['%d * 0'%n,'%d - %d'%(n,n),'Z(%d)'%n,'LN * 0','LN - LN','0 & %d'%n,'%d >> 9'%n,'!%d'%n,'%d == 3'%n,'0']) if r<.55 else R.choice(['%d'%n,'%d + 1'%n,'-%d'%n,'LN','sizeof(int)','(%d)'%n])
def init(R,t,d=0):
    if t=='struct S': return '{ %s }'%', '.join(R.choice(['','.i = ','.l = ','.s = '])+val(R) for _ in range(R.randrange(1,3)))
    if t=='struct T': return R.choice(['{ { %s }, { %s } }'%(val(R),val(R)),'{ .s = { .l = %s } }'%val(R),'{ .a[1] = %s }'%val(R),'{ .t = "ab" }','{ .t = { [2] = %s } }'%val(R),'{ %s, %s }'%(val(R),val(R))])
    if t=='union U': return R.choice(['{ %s }','{ .l = %s }','{ .a = { %s } }','{ .a = { [2] = %s } }'])%val(R)
    return val(R)
def source(R,p):
    o=[PRE]
    for i in range(R.randrange(2,12)):
        t=R.choice(T); q=R.choice(['','','','const ','_Thread_local ','static ','volatile ']); a=R.random(); n='%s%d'%(p,i); al=R.choice(['','','','','_Alignas(%d) '%R.choice([16,32,64])])
        if a<.35: d='%s = %s'%(n,init(R,t))
        elif a<.65: d='%s[] = { %s }'%(n,', '.join(R.choice(['','','','[%d] = '%R.randrange(6)])+init(R,t) for _ in range(R.randrange(1,6))))
        elif a<.85: d='%s[%d] = { %s }'%(n,R.choice([3,8,17,40]),', '.join(R.choice(['','','[%d] = '%R.randrange(3)])+init(R,t) for _ in range(R.randrange(1,3))))
        else: d='%s[2][3] = { { %s }, { %s } }'%(n,init(R,t),init(R,t))
        o.append(al+q+t+' '+d+';\n'); o.append('const volatile void* k%s = &%s;\n'%(n,n) if q=='static ' else '')
    return ''.join(o)
def symbols(f):
    S={}; H={}
    for l in subprocess.run(['readelf','-SW',f],capture_output=True,text=True).stdout.split('\n'):
        m=re.match(r'\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+\S+\s+(\S+)\s+(\S+)',l)
        if m: H[m[1]]=(m[2],m[3],int(m[4],16),int(m[5],16))
    raw=open(f,'rb').read()
    for l in subprocess.run(['readelf','-sW',f],capture_output=True,text=True).stdout.split('\n'):
        q=l.split()
        if len(q)==8 and q[3] in('OBJECT','TLS') and q[6] in H and re.match(r'[ab]\d',q[7]):
            n,t,o,z=H[q[6]]; v=int(q[1],16); s=int(q[2],0); S[q[7]]=bytes(s) if t=='NOBITS' else raw[o+v:o+v+s]
    return S
def job(i):
    R=random.Random(SEED*1000003+i); d='/dev/shm/zf.%d'%os.getpid(); shutil.rmtree(d,ignore_errors=True); os.makedirs(d+'/o'); os.makedirs(d+'/p')
    for p in 'ab': open('%s/%s.c'%(d,p),'w').write(source(R,p))
    def keep(k): z='%s/%d_%d.%s'%(OUT,SEED,i,k); shutil.rmtree(z,ignore_errors=True); shutil.copytree(d,z); return z
    for p in 'ab':
        c=subprocess.run(['clang','-w','-fno-common','-c',p+'.c','-o','c%s.o'%p],cwd=d,capture_output=True)
        if c.returncode: return i,'clang refuses it',''
        r=subprocess.run([B,'-c','../%s.c'%p],cwd=d+'/o',capture_output=True)
        if r.returncode: return i,'we refuse it',keep('refused')
        x,y=symbols('%s/c%s.o'%(d,p)),symbols('%s/o/%s.o'%(d,p))
        if x!=y: open(d+'/what','w').write(' '.join(k for k in x if x[k]!=y.get(k))); return i,'values',keep('values')
    r=subprocess.run([B,'-c','../a.c','../b.c'],cwd=d+'/p',capture_output=True)
    if open(d+'/o/b.o','rb').read()!=open(d+'/p/b.o','rb').read():
        k='batch' if symbols(d+'/o/b.o')==symbols(d+'/p/b.o') else 'WRONG'; return i,'batch, padding' if k=='batch' else 'batch, VALUES',keep(k)
    return i,'right',''
K=collections.Counter(); X=collections.defaultdict(list)
with cf.ProcessPoolExecutor(4) as x:
    for i,k,z in x.map(job,range(COUNT),chunksize=8): K[k]+=1; X[k]+=[z] if z else []
print(dict(K)); [print(k,*v[:6]) for k,v in X.items() if v]
