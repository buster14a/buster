#!/usr/bin/env python3
# cmdfuzz.py NEW BASE SEED COUNT [JOBS]: random command lines, right and wrong ones, in a small directory of files with odd names: exit code, standard output and error and every file
# that is there afterwards have to be the same from both builds. DRIVER=buster-opt for the other driver. Each line also runs with an environment, a standard input and a state of the
# outputs of its own.
import os,sys,random,subprocess,shutil,concurrent.futures as cf,collections
W='/root/w'; DR=os.environ.get('DRIVER','buster-cc'); N,B=[f'{W}/bin/{x}/{DR}' for x in sys.argv[1:3]]; SEED,COUNT=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
ROOT=f'/dev/shm/cmf.{os.getpid()}'; LONG='l'*200; FILES={'a.c':'int a(int x) { return x + A_; }\n#ifndef A_\n#define A_ 1\n#endif\nint a2 = 1;\n','b.c':'#include "h.h"\nint b = H;\n','c.c':'#include <s.h>\nint c = S;\n','d.c':'#include "h.h"\n#include <s.h>\nconst char d[] = __FILE__;\nint e = __LINE__ + H + S;\n','ok.c':'int ok(void) { return 3; }\n','empty.c':'','sp ace.c':'int sp;\n','q#$.c':'#include "h h.h"\nint q;\n','err.c':'int e(void) { return x; }\nint f(void) { return y }\n','warn.c':'int w(int a) { int b; return a; }\n','nl\n.c':'int nl;\n','-dash.c':'int dash;\n',LONG+'.c':'int l;\n','x.i':'int i = 1;\n','x.S':'nop\n','x.txt':'int t;\n','noext':'int n;\n','x.h':'int hh;\n','x.o':'junk','i1/h.h':'#define H 1\n','i2/h.h':'#define H 2\n#include "deep.h"\n','i2/deep.h':'\n','i3/s.h':'#define S 3\n','i3/h.h':'#define H 3\n','h h.h':'\n','opts':'-DA_=5 -Ii1\n','opts2':'-c\nok.c\n"-DQ=a b"\n','pre.h':'#define A_ 7\n','date.c':'const char* t = __DATE__;\n','sub/ok.c':'int sub;\n','big.c':'int big[] = {'+','.join(map(str,range(9000)))+'};\n','cr.c':'int cr;\r\nint cs;\r\n','err2.c':'#include "none.h"\n','cond.c':'#if D_ > 1\nint d1 = D_;\n#else\nint d0;\n#endif\n#if __has_include("h.h")\nint hi;\n#endif\n'}
SRC=[f for f in FILES if f.endswith('.c') and '/' not in f]
def value(r,o):
    return {'-I':lambda:r.choice(['i1','i2','i3','.','none','i1/','./i2','i1/../i3','','a.c',os.path.join(ROOT,'none')]),'-isystem':lambda:r.choice(['i1','i2','i3','none']),'-iquote':lambda:r.choice(['i1','i2']),'-idirafter':lambda:r.choice(['i1','i3']),
      '-isystem-after':lambda:'i3','-D':lambda:r.choice(['A_=4','D_=2','D_','A_','X(a)=a','A_=','=1','1x=2','','D_=1 2','A_="s"','__LINE__=3','defined=1']),'-U':lambda:r.choice(['A_','D_','__STDC__','','1']),'-include':lambda:r.choice(['pre.h','i1/h.h','none.h','h h.h','empty.c']),'-imacros':lambda:'pre.h',
      '-o':lambda:r.choice(['out.o','out.o','sub/out.o','missing/out.o','sub','a.c','sp ace.o','-','','/dev/null','ro.o','out']),'-MF':lambda:r.choice(['dep.d','missing/dep.d','sub','-','a b.d','ro.d']),'-MT':lambda:r.choice(['t.o','t$x','a b']),'-MQ':lambda:r.choice(['t.o','t$x','a b','q#']),
      '-x':lambda:r.choice(['c','c','none','c++','assembler','cpp-output','c-header','junk','']),'-MJ':lambda:'j.json','-Xclang':lambda:r.choice(['-foo','-w']),'--param':lambda:'x=1','-target':lambda:r.choice(['x86_64-linux-gnu','x86_64','arm']),'-isysroot':lambda:'sub','-l':lambda:'m','-L':lambda:'.'}[o]()
JOIN=['-I','-D','-U','-o','-MF','-MT','-MQ','-x','-l','-L','-isystem','-iquote','-include']
FLAGS=['-c']*4+['-w','-O0','-O','-O1','-O2','-O3','-Os','-Oz','-Og','-Ofast','-O7','-Ojunk','-g','-g0','-g3','-ggdb','-gdwarf-5','-std=c17','-std=gnu17','-std=c99','-std=c11','-std=gnu11','-std=c23','-std=c89','-std=gnu89','-std=junk','-std=','-std=iso9899:2017','-MD','-MMD','-MP','-M','-MM','-MG','-E','-S','-P','-Wall','-Wextra','-Werror','-Wno-junk','-Werror=foo','-W','-Wa,-x','-Wp,-DA_=3','-Wp,-MD,wp.d','-Wl,-x','-pedantic','-pedantic-errors','-fPIC','-fpic','-fno-pic','-fPIE','-fno-common','-fcommon','-fno-builtin','-fno-builtin-printf','-ffreestanding','-fvisibility=hidden','-fvisibility=default','-fvisibility=junk','-fno-strict-aliasing','-fwrapv','-ftrapv','-funsigned-char','-fsigned-char','-fjunk','-fno-junk','-fshort-enums','-fdata-sections','-ffunction-sections','-fno-asynchronous-unwind-tables','-fno-unwind-tables','-fexceptions','-fno-stack-protector','-fstack-protector-strong','-flto','-fsyntax-only','-fmessage-length=0','-fdiagnostics-color=always','-fno-ident','-fdebug-prefix-map=a=b','-fmacro-prefix-map=./=x','-ffast-math','-fno-math-errno','-m64','-m32','-mcx16','-mno-cx16','-march=x86-64','-march=native','-march=znver5','-march=junk','-mtune=generic','-mavx2','-msse4.2','-mno-sse','-mjunk','-pipe','-pthread','-nostdinc','-nostdlib','-shared','-static','-v','-###','--version','-dumpversion','-dumpmachine','--help','-print-search-dirs','-save-temps','-undef','-trigraphs','-ansi','--','-','-I-','-Qunused-arguments','--sysroot=sub','--target=x86_64-linux-gnu','--target=x86_64-pc-windows-msvc','--param=x=1','--lanes=1','--lanes','--tile-target','-D','-I','-U','-o','-include','-isystem','-x','-MF','','@opts','@opts','@opts2','@none','@','--manifest=m','-Xclang','-','-c','-c']
WITH=['-I','-I','-I','-D','-D','-U','-include','-isystem','-iquote','-idirafter','-o','-o','-MF','-MT','-MQ','-x','-MJ','-Xclang','--param','-target','-isysroot','-l','-L','-imacros','-isystem-after']
def line(r):
    a=[]; mild=r.random()<.85; FL=GOOD if mild and r.random()<.93 else FLAGS
    for _ in range(r.choice([0,1,1,2,3,4,6]) if mild else r.randint(0,9)):
        if r.random()<(.62 if mild else .45):
            o=r.choice(WITH if FL is FLAGS else ['-I','-I','-D','-U','-include','-isystem','-iquote','-idirafter','-o','-MF','-MT','-MQ','-x','-imacros']); v=value(r,o);
            if FL is not FLAGS and (v in ('','=1','1x=2','defined=1','__LINE__=3','__STDC__','1','none.h','junk','sub','missing/out.o','missing/dep.d','a.c','-','c++','assembler','c-header','cpp-output','ro.o','ro.d') and r.random()<.95): continue
            a+=[o+v] if o in JOIN and r.random()<.55 else [o,v]
        else: a.append(r.choice(FL))
    if mild and '-c' not in a: a.insert(r.randint(0,len(a)) if r.random()<.2 else 0,'-c')
    fs=[(r.choice(SRC) if r.random()<.3 else r.choice(['a.c','ok.c','c.c','b.c','d.c','cond.c','sp ace.c','empty.c','-dash.c' if False else 'ok.c','date.c','cr.c','big.c'])) if r.random()<(.985 if mild else .87) else r.choice(['none.c','x.i','x.S','x.txt','noext','x.h','x.o','sub','dir.c','sub/ok.c','./a.c','../'+'w/a.c','/dev/null','fifo.c','a.c','i1/h.h',ROOT+'/none.c','5'*5000+'.c']) for _ in range(r.choice([1,1,1,1,2,3,0,5]))]
    for f in fs: a.insert(r.randint(0,len(a)) if r.random()<.15 else len(a),f)
    env={'PATH':'/usr/bin'}
    if r.random()<.2: env.update(r.choice([{'SOURCE_DATE_EPOCH':'86400'},{'SOURCE_DATE_EPOCH':'junk'},{'CPATH':'i1'},{'C_INCLUDE_PATH':'i3'},{'TZ':'Asia/Tokyo'},{'LANG':'de_DE.UTF-8'},{'TMPDIR':'none'},{'BIG':'x'*100000},{'DEPENDENCIES_OUTPUT':'do.d'},{'SUNPRO_DEPENDENCIES':'sp.d'},{'LD_LIBRARY_PATH':'.'},{'COLUMNS':'20'}]))
    if r.random()<.03: env={}
    return a,env,r.choice([None,None,None,'int in;\n','#include "h.h"\nint in = H;\n','']),r.choice(['','','','old','ro','link'])
def setup(d,state):
    shutil.rmtree(d,ignore_errors=True); os.makedirs(d); os.chdir('/')
    for f,t in FILES.items():
        p=f'{d}/{f}'; os.path.dirname(f) and os.makedirs(os.path.dirname(p),exist_ok=True); open(p,'w').write(t)
    os.makedirs(d+'/dir.c')
    if state=='old':
        for f in ('out.o','a.o','ok.o','dep.d','a.d'): open(f'{d}/{f}','w').write('old '*500)
    if state=='link': os.symlink('a.c',d+'/ok.o'); os.symlink('nowhere',d+'/out.o')
def snap(d):
    s={}
    for r_,ds,fs in os.walk(d):
        for f in fs+ds:
            p=os.path.join(r_,f); k=os.path.relpath(p,d)
            s[k]='->'+os.readlink(p) if os.path.islink(p) else 'dir' if os.path.isdir(p) else open(p,'rb').read()
    return s
def run(b,a,env,inp,state,d):
    setup(d,state); before=snap(d)
    try: q=subprocess.run([b]+a,cwd=d,env=env,input=inp.encode() if inp is not None else None,stdin=subprocess.DEVNULL if inp is None else None,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return ('timeout',b'',b'',{})
    return q.returncode,q.stdout,q.stderr,{k:v for k,v in snap(d).items() if before.get(k)!=v}
GOOD=[]
def probe():
    for f in sorted(set(FLAGS)):
        if f in('-','-o','-D','-I','-U','-x','-MF','-include','-isystem','--lanes','--tile-target','-Xclang','@','@none','--'): continue
        q=run(B,['-c',f,'ok.c'],{'PATH':'/usr/bin'},None,'',f'{ROOT}/p/w')
        if q[0]==0: GOOD.append(f)
def one(k):
    r=random.Random(SEED*1000003+k); l=line(r); d=f'{ROOT}/{k}/w'
    if 'fifo.c' in l[0] : l=([x for x in l[0] if x!='fifo.c'],)+l[1:]
    x=run(B,*l,d); y=run(N,*l,d); shutil.rmtree(f'{ROOT}/{k}',ignore_errors=True); return k,l,x,y
probe(); print(len(GOOD),'of',len(set(FLAGS)),'options are taken alone'); C=collections.Counter(); K=collections.Counter(); shown=collections.Counter()
with cf.ThreadPoolExecutor(JOBS) as ex:
    for k,l,x,y in ex.map(one,range(COUNT)):
        C['exit %s'%x[0]]+=1
        if x!=y:
            w='+'.join(n for n,i in (('exit',0),('stdout',1),('stderr',2),('files',3)) if x[i]!=y[i]); K[w]+=1; shown[w]+=1
            if shown[w]<=5:
                print('==',w,k,l[0][:14],{a:b[:20] for a,b in l[1].items() if a!='PATH'},'stdin' if l[2] is not None else '',l[3])
                for n,i in (('exit',0),('stdout',1),('stderr',2)):
                    if x[i]!=y[i]: print('   ',n,'base',str(x[i])[:200],'| new',str(y[i])[:200])
                if x[3]!=y[3]: print('    files',[(f,len(x[3].get(f,b'')) if f in x[3] else None,len(y[3].get(f,b'')) if f in y[3] else None) for f in set(x[3])|set(y[3]) if x[3].get(f)!=y[3].get(f)][:5])
shutil.rmtree(ROOT,ignore_errors=True); print(COUNT,'command lines',dict(C)); print('differences',dict(K))
