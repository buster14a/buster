#!/usr/bin/env python3
# startcases.py BASE NEW THIRD: how a process starts and ends: time zones, environments, closed descriptors, odd inputs and outputs, response files, long command
# lines and limits. Exit code, output, messages and every file that is there afterwards, of three builds. WF0C is the kit's directory.
import subprocess,os,resource,sys,shutil,hashlib,signal
S=os.environ['WF0C']+'/bin/'; B=[b+'/buster-cc' for b in sys.argv[1:4]]; D='/dev/shm/start'; shutil.rmtree(D,ignore_errors=True)
def setup():
    shutil.rmtree(D,ignore_errors=True); os.makedirs(D); w=lambda f,t:open(D+'/'+f,'wb').write(t if isinstance(t,bytes) else t.encode())
    w('a.c','#include <stdio.h>\nint a(void) { return printf("%d", 1); }\n'); w('b.c','int b = 2;\n'); w('t.c','char t[] = __TIME__ " " __DATE__; char u[] = __TIMESTAMP__;\n'); w('e.c',''); w('n.c','int n = 1;'); w('bad.c','int f(void) { return x; }\nint g(void) { return y; }\n'); w('big.c','int big[] = {'+'1,'*400000+'};\n'); w('h.h','int h;\n'); w('i.c','#include "h.h"\nint i;\n'); w('nul.c',b'int z\0 = 1;\n'); w('bom.c',b'\xef\xbb\xbfint z = 1;\n')
    os.symlink('b.c',D+'/link.c'); os.mkdir(D+'/dir'); w('ro.c','int ro;\n'); os.link(D+'/b.c',D+'/hard.c'); w('r1','-c b.c -o "r 1.o"\n'); w('r2','-c\r\nb.c\r\n'); w('r3','@r1\n'); w('r4',''); w('r5',"-DX='a b' -DY=\\\"q\\\" -c n.c"); w('r6','-c n.c -o "x'); w('r7',' '.join(['-DM%d=%d'%(i,i) for i in range(20000)])+' -c n.c'); w('r8','\\'); w('man','-c b.c -o m1.o\n-c n.c -o m2.o\n')
    os.mkfifo(D+'/fifo')
def go(b,args,env=None,stdin=None,pre=None,shell=None,argv0=None):
    setup(); exe=S+b; e={'PATH':'/usr/bin:/bin'} if env is None else env
    try:
        if shell: p=subprocess.run(['bash','-c',shell.replace('CC',exe)],cwd=D,env=e,capture_output=True,timeout=60)
        else: p=subprocess.run([argv0 or exe]+args,executable=exe,cwd=D,env=e,input=stdin,capture_output=True,timeout=60,preexec_fn=pre)
        rc,o,x=p.returncode,p.stdout,p.stderr
    except subprocess.TimeoutExpired: return 'TIMEOUT'
    except OSError as ex: return 'exec: %s'%ex.strerror
    f={}
    for r,ds,fs in os.walk(D):
        for n in fs:
            q=os.path.join(r,n)
            if os.path.islink(q) or not os.path.isfile(q): f[n]='link'; continue
            f[n]=hashlib.md5(open(q,'rb').read()).hexdigest()[:6]
    return rc,o[:300],x[:300].replace(exe.encode(),b'CC'),f
lim=lambda w,v:(lambda:resource.setrlimit(w,(v,v)))
T=[]
def t(n,args=[],**k): T.append((n,args,k))
for z in (None,'','UTC','UTC0','Europe/Madrid','America/New_York','Asia/Kolkata','Nowhere/None',':Europe/Paris',':/etc/localtime','/usr/share/zoneinfo/Asia/Tokyo','EST5EDT','XYZ-3:30:15','<+03>-3','EST5EDT,M3.2.0,M11.1.0','AAA25BBB','../../etc/passwd','A'*5000,'/dev/null','/','CET-1CEST,J60/2,J300/3','\xff\xfe'): 
    e={'PATH':'/usr/bin'}; 
    if z is not None: e['TZ']=z
    t('TZ=%r'%(z if z is None else z[:30]),['-c','t.c'],env=e)
for v in ('0','1','1700000000','-1','x','99999999999999999999','253402300799'): t('SOURCE_DATE_EPOCH='+v,['-c','t.c'],env={'SOURCE_DATE_EPOCH':v})
t('TZDIR',['-c','t.c'],env={'TZ':'Asia/Tokyo','TZDIR':'/nonexistent'}); t('empty env',['-c','a.c'],env={}); t('big env',['-c','a.c'],env={'X%d'%i:'y'*100000 for i in range(15)}); t('odd env',['-c','a.c'],env={'':'x','CPATH':'/x','C_INCLUDE_PATH':'.','LC_ALL':'de_DE.UTF-8','GLIBC_TUNABLES':'glibc.malloc.check=3','MALLOC_ARENA_MAX':'x','LD_PRELOAD':'/x'})
t('no arguments'); t('no argv',argv0=''); t('only -c',['-c']); t('--help',['--help']); t('--version',['--version']); t('-v',['-v']); t('unknown',['-c','--nope','b.c']); t('two outputs',['-c','b.c','n.c','-o','x.o']); t('-o alone',['-c','b.c','-o']); t('empty name',['-c','']); t('empty output',['-c','b.c','-o','']); t('dashdash',['-c','--','b.c'])
for f in ('a.c','e.c','n.c','bad.c','big.c','nul.c','bom.c','link.c','hard.c','dir','missing.c','ro.c','i.c','h.h','./b.c','.//b.c','dir/../b.c','/dev/null'): t('input '+f,['-c',f]); t('input %s -o'%f,['-c',f,'-o','o.o'])
for o in ('b.c','link.c','hard.c','./b.c','dir','dir/x.o','no/x.o','/dev/null','/dev/full','/dev/stdout','fifo2','-','/proc/self/fd/1'): t('output '+o,['-c','b.c','-o',o])
t('output is header',['-c','i.c','-o','h.h']); t('output is response',['@r1','-o','r1']); t('batch output is input',['-c','b.c','n.c','b.c'])
t('stdin -',['-c','-','-o','x.o'],stdin=b'int s;\n'); t('stdin - x',['-x','c','-c','-','-o','x.o'],stdin=b'int s;\n'); t('/dev/stdin',['-c','/dev/stdin','-o','x.o'],stdin=b'int s;\n'); t('/dev/stdin large',['-c','/dev/stdin','-o','x.o'],stdin=b'int s;\n'*200000); t('/dev/stdin empty',['-c','/dev/stdin','-o','x.o'],stdin=b''); t('/dev/stdin default output',['-c','/dev/stdin'],stdin=b'int s;'); t('/dev/stdin twice',['-c','/dev/stdin','/dev/stdin'],stdin=b'int s;')
for sh in ('CC -c b.c <&-','CC -c b.c >&-','CC -c b.c 2>&-','CC -c b.c <&- >&- 2>&-','CC -c bad.c 2>&-','CC -c bad.c <&- >&- 2>&-','CC -c b.c n.c <&- >&- 2>&-','CC -c i.c <&-','CC -c i.c <&- 2>&-','CC -c bad.c 2>/dev/full','CC -c b.c -o /dev/stdout >&-','CC -c bad.c 2>&1 | true','CC --help | head -1','CC -c b.c -MD -MF /dev/full','CC -c b.c -MD','CC -c i.c -MD -MF b.c','CC -c b.c -o x.o & wait','cat b.c > fifo & CC -c fifo -o x.o; wait','CC -c b.c -o fifo & cat fifo | wc -c; wait','CC -c b.c; CC -c b.c; cat b.o | wc -c','chmod 444 b.c; touch b.o; chmod 444 b.o; CC -c b.c; ls -l b.o | cut -c1-10','umask 077; CC -c b.c; ls -l b.o | cut -c1-10','umask 0; CC -c b.c; ls -l b.o | cut -c1-10','echo old > keep; ln keep x.o; CC -c b.c -o x.o; cat keep | wc -c; ls -l x.o | cut -c1-14','echo old > keep; ln -s keep x.o; CC -c b.c -o x.o; cat keep | wc -c; ls -l x.o | cut -c1-10','echo old > x.o; CC -c bad.c -o x.o; cat x.o','cd dir; rmdir ../dir; CC -c ../b.c; CC -c ../b.c -o ../x.o','(exec -a "" CC -c b.c)','exec 3<b.c; CC -c /dev/fd/3 -o x.o','CC -c b.c -o x.o 3>&1 4>&1 5>&1','head -c 100000000 /dev/zero > z.c; CC -c z.c','trap "" PIPE; CC -c bad.c 2>&1 | true','CC -c $(yes b.c | head -30000 | tr "\\n" " ")','CC $(seq -f "-DV%g" 1 60000) -c n.c','CC -D$(head -c 120000 /dev/zero | tr "\\0" x)=1 -c n.c','CC -I$(head -c 100000 /dev/zero | tr "\\0" x) -c i.c','CC -c $(head -c 5000 /dev/zero | tr "\\0" x).c','CC -c b.c -o $(head -c 5000 /dev/zero | tr "\\0" x)'): t('sh: '+sh,shell=sh)
for r in ('r1','r2','r3','r4','r5','r6','r7','r8','missing','dir','/dev/null','man',''): t('response @'+r,['@'+r]); t('response -c @'+r,['-c','n.c','@'+r])
t('manifest',['--manifest','man']); 
for n,w,vs in (('stack',resource.RLIMIT_STACK,(16384,65536,1<<20,8<<20,1<<30)),('files',resource.RLIMIT_NOFILE,(0,3,4,5,8)),('fsize',resource.RLIMIT_FSIZE,(0,10,4096)),('cpu',resource.RLIMIT_CPU,(5,)),('data',resource.RLIMIT_DATA,(1<<20,1<<30)),('as',resource.RLIMIT_AS,(2<<30,)),('memlock',resource.RLIMIT_MEMLOCK,(0,))):
    for v in vs:
        for a in (['-c','a.c'],['-c','a.c','b.c','n.c'],['-c','big.c']): t('%s=%d %s'%(n,v,a[1:]),a,pre=lim(w,v))
bad=0
for n,a,k in T:
    r=[go(b,a,**k) for b in B]
    if n.startswith('TZ') or n.startswith('SOURCE') or n=='TZDIR':
        r=[go(b,a,**k) for b in B] if not r[0]==r[1]==r[2] else r
    if not (r[0]==r[1]==r[2]):
        bad+=1; f=[{x:y for x,y in q[3].items() if any(not isinstance(z,tuple) or z[3].get(x)!=y for z in r)} if isinstance(q,tuple) else q for q in r]; print('* %s'%n[:150]); [print('     ',b.split('/')[0],q[:3] if isinstance(q,tuple) else q,g) for b,q,g in zip(B,r,f)]
print(len(T),'cases,',bad,'differ')
