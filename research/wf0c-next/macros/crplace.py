#!/usr/bin/env python3
# crplace.py BASE NEW [HEADER|BATCH] [STEP]: constructs with a carriage return behind padding of every length around 1, 2, 4 and 8 KiB, so that each stands
# at every distance from where the lexer's check of the text goes on. Objects, exit codes and messages of two builds. With HEADER they stand in a header
# that is included twice, with BATCH in one that four files of a process include. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, subprocess, sys
W=os.environ['WF0C']+'/bin/'; M=sys.argv[3] if len(sys.argv)>3 else ''; STEP=int(sys.argv[4]) if len(sys.argv)>4 else 1; T='/dev/shm/crplace.%d'%os.getpid(); os.makedirs(T); FLAGS=os.environ.get('CR_FLAGS','').split()
C={'comment':'/* a\rb */ int l@ = __LINE__;\n','comment crlf':'/* a\r\nb */ int l@ = __LINE__;\n','line comment':'// a\rint l@ = __LINE__;\n','two returns':'int a@;\r\rint l@ = __LINE__;\n','return crlf':'int a@;\r\r\nint l@ = __LINE__;\n',
 'define':'#define X@ 1\r#if X@\rint l@ = __LINE__;\r#endif\r','define crlf':'#define X@ 1\r\n#if X@\r\nint l@ = __LINE__;\r\n#endif\r\n','splice':'int a@ \\\r= 3; int l@ = __LINE__;\n','splice crlf':'int a@ \\\r\n= 3; int l@ = __LINE__;\n','splice blank':'int a@ \\  \r= 3; int l@ = __LINE__;\n',
 'splice in name':'int ab\\\rcd@; int l@ = __LINE__;\n','splice in name crlf':'int ab\\\r\ncd@; int l@ = __LINE__;\n','splice in string':'char s@[] = "ab\\\rcd"; int l@ = __LINE__;\n','splice in string crlf':'char s@[] = "ab\\\r\ncd"; int l@ = __LINE__;\n','return in string':'char s@[] = "ab\rcd"; int l@ = __LINE__;\n',
 'return in character':"int c@ = '\r';\nint l@ = __LINE__;\n",'escaped return':"char s@[] = \"\\r\\\\\"; int l@ = __LINE__;\r",'splice in comment':'// a\\\rb\rint l@ = __LINE__;\n','splice in define':'#define Y@ 1 \\\r + 2\rint a@ = Y@; int l@ = __LINE__;\n','splice in number':'int a@ = 12\\\r34; int l@ = __LINE__;\n',
 'skipped':'#if 0\rint a@ "\r#else\rint b@;\r#endif\rint l@ = __LINE__;\n','skipped comment':'#if 0\r/* \r#endif */\r#endif\rint l@ = __LINE__;\n','skipped crlf':'#if 0\r\n x \\\r\n#endif\r\n#endif\r\nint l@ = __LINE__;\n','stringize':'#define S@(x) #x\rchar s@[] = S@(a\rb\r c); int l@ = __LINE__;\n','call':'#define F@(x, y) x + y\rint a@ = F@(1\r,\r2\r); int l@ = __LINE__;\n',
 'pragma':'#pragma pack(1)\rstruct p@ { char a; int b; };\r#pragma pack()\rint l@ = sizeof(struct p@) + 1000 * __LINE__;\n','error':'int a@ = 1;\rint a@ = b;\r','line':'#line 7 "x.c"\rint l@ = __LINE__; char s@[] = __FILE__;\r','unclosed comment':'int a@; /* a\r b','at the end':'int l@ = __LINE__;\r','splice at the end':'int l@ = __LINE__; \\\r','vertical':'int a@;\v\r\f\rint l@ = __LINE__;\n','slash':'int a@ = 8 /\r2; /\\\r/ x\rint l@ = __LINE__;\n','star':'/* **\\\r/ int l@ = __LINE__;\n','include':'#include "e.h"\rint l@ = __LINE__ + E;\n','quote skipped':"#if 0\rdon't \" \r#endif\rint l@ = __LINE__;\n"}
P={'blanks':lambda n:' '*n,'comment':lambda n:'/*'+'x'*(n-4)+'*/' if n>3 else ' '*n,'lines':lambda n:('\n'*n),'tokens':lambda n:('int;'*(n//4)+' '*(n%4)),'returns':lambda n:'\r'*n,'crlf':lambda n:'\r\n'*(n//2)+' '*(n%2),'names':lambda n:('extern int '+'n'*50+';')*(n//62)+' '*(n%62)}
def run(b,d,a):
    p=subprocess.run([W+b+'/buster-cc','-w']+FLAGS+['-c']+a,cwd=d,capture_output=True); o=[]
    for f in sorted(os.listdir(d)):
        if f.endswith('.o'): o.append((f,open(d+'/'+f,'rb').read())); os.remove(d+'/'+f)
    return p.returncode,o,p.stderr
def job(a):
    i,(c,p,n)=a; d='%s/%d'%(T,i); os.makedirs(d); t=(P[p](n)+C[c]).encode('latin1'); open(d+'/e.h','w').write('#define E 5\n')
    if M: 
        open(d+'/h.h','wb').write(t.replace(b'@',b'NAME')if False else t.replace(b'@',b'1'))
        for k in range(4): open(d+'/f%d.c'%k,'w').write('#include "h.h"\nint last%d = __LINE__;\n'%k)
        args=['f%d.c'%k for k in range(4)] if M=='BATCH' else ['f0.c']
    else: open(d+'/f0.c','wb').write(t.replace(b'@',b'1')+C[c].replace('@','2').encode('latin1')); args=['f0.c']
    r=[run(b,d,args) for b in sys.argv[1:3]]; ok=r[0]==r[1]
    if ok:
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return i,ok,r[1][0],[(x[0],x[2][:100],[len(o[1]) for o in x[1]]) for x in r]
J=[(c,p,n) for c in C for p in P for n in sorted(set(list(range(0,70,STEP))+[x+y for x in (1024,2048,4096,8192) for y in range(-150,40,STEP)])) if n%STEP==0 or STEP==1]
K=collections.Counter(); bad=[]
with cf.ThreadPoolExecutor(int(os.environ.get('JOBS','4'))) as p:
    for i,ok,e,r in p.map(job,enumerate(J),chunksize=1):
        K['same, compiles' if ok and e==0 else 'same, refused' if ok else 'DIFFERENT']+=1
        if not ok: bad.append((J[i],r))
print(dict(K)); S=collections.Counter((b[0][0],b[0][1]) for b in bad); print(S.most_common(12)); [print(b) for b in bad[:4]]
if not bad: os.rmdir(T)
else: print(T)
