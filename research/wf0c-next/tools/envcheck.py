#!/usr/bin/env python3
# envcheck.py NEW BASE: compiles in unusual surroundings (closed descriptors, no working directory, pipes, FIFOs, files in /proc, read-only places, a file that grows): both builds
# have to end alike and leave the same files.
import subprocess,sys,os,shutil,hashlib
W='/root/w'; b=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]
T='''closed stdin|$CC -c a.c -o o.o <&-
closed stdout|$CC -c a.c -o o.o >&-
closed stderr|$CC -c a.c -o o.o 2>&-
all closed|$CC -c a.c -o o.o <&- >&- 2>&-
closed stderr and an error|$CC -c err.c -o o.o 2>&-
all closed, two files|$CC -c a.c b.c <&- >&- 2>&-
all closed, one file missing|$CC -c a.c none.c <&- >&- 2>&-
stderr is full|$CC -c err.c -o o.o 2>/dev/full
stderr is a closed pipe|($CC -c err.c -o o.o 2>&1; echo $? > rc) | true; cat rc
no working directory|mkdir gone; cd gone; rmdir ../gone; $CC -c $D/a.c -o $D/o.o
no working directory, relative|mkdir gone; cd gone; rmdir ../gone; $CC -c a.c
no working directory, depfile|mkdir gone; cd gone; rmdir ../gone; $CC -c -MD $D/b.c -I$D/i -o $D/o.o
stdin is a pipe|cat b.c | $CC -Ii -xc -c - -o o.o
stdin is a file|$CC -Ii -xc -c - -o o.o < b.c
stdin at its middle|(head -c 3 >/dev/null; $CC -xc -c - -o o.o) < a.c
stdin is empty|$CC -xc -c - -o o.o < /dev/null
stdin twice|echo 'int a;' | $CC -xc -c - - 
a FIFO|mkfifo f.c; (cat a.c > f.c &) ; $CC -c f.c -o o.o
a FIFO that is written slowly|mkfifo f.c; ( (head -c 9 a.c; sleep 0.2; tail -c +10 a.c) > f.c &) ; $CC -c f.c -o o.o
a header that is a FIFO|mkfifo i/ff.h; (echo '#define F 5' > i/ff.h &); printf '#include "ff.h"\\nint f = F;\\n' > ff.c; $CC -Ii -c ff.c -o o.o
/dev/null|$CC -xc -c /dev/null -o o.o
a file in /proc|$CC -xc -c /proc/sys/kernel/ostype -o o.o
/dev/fd|$CC -xc -c /dev/fd/3 -o o.o 3< a.c
output to /dev/null|$CC -c a.c -o /dev/null
output to a FIFO|mkfifo o.f; (cat o.f > got &); $CC -c a.c -o o.f; sleep 0.05
output to /dev/full|$CC -c a.c -o /dev/full
output to /dev/stdout|$CC -c a.c -o /dev/stdout | cat > got
output over the input|$CC -c a.c -o a.c
output over its header|$CC -Ii -c b.c -o i/h.h
output is a hard link|echo x > x1; ln x1 o.o; $CC -c a.c -o o.o; cmp x1 o.o
output is a symbolic link|echo x > x1; ln -s x1 o.o; $CC -c a.c -o o.o; ls -l o.o | cut -c1; cat x1 | wc -c
output is executable|echo x > o.o; chmod 755 o.o; $CC -c a.c -o o.o; stat -c %a o.o
umask 077|umask 077; $CC -c a.c -o o.o; stat -c %a o.o
umask 777|umask 777; $CC -c a.c -o o.o; stat -c %a o.o
longer output before|head -c 100000 /dev/zero > o.o; $CC -c a.c -o o.o
sparse input|truncate -s 100000 s.c; $CC -c s.c -o o.o
sparse input behind code|cp a.c s.c; truncate -s 5000000 s.c; $CC -c s.c -o o.o
input of 4096 bytes|printf 'int a;%4090s' ' ' > s.c; $CC -c s.c -o o.o
input of 65536 bytes|printf 'int a;%65530s' ' ' > s.c; $CC -c s.c -o o.o
input of 65535 bytes, no newline|printf '%65529sint a;' ' ' > s.c; $CC -c s.c -o o.o
input of 2 MiB|printf 'int a;%2097146s' ' ' > s.c; $CC -c s.c -o o.o
the file as its own header|printf '#ifndef X\\n#define X\\n#include "me.c"\\nint me;\\n#endif\\n' > me.c; $CC -c me.c -o o.o
includes itself for ever|printf '#include "me.c"\\n' > me.c; $CC -c me.c -o o.o
a header that is a directory|mkdir i/dd.h; printf '#include "dd.h"\\n' > ff.c; $CC -Ii -c ff.c -o o.o
an unreadable directory of headers|chmod 000 i; $CC -Ii -c b.c -o o.o; chmod 755 i
no environment|env -i $CC -c a.c -o o.o
argv[0] is empty|bash -c 'exec -a "" $CC -c a.c -o o.o'
argv[0] has a path|bash -c 'exec -a /x/y/z $CC -c err.c -o o.o'
200,000 bytes of arguments|$CC -c a.c -o o.o $(for i in $(seq 9000); do echo -n "-DM$i=$i "; done)
3,000 include directories|$CC -c b.c -o o.o $(for i in $(seq 3000); do echo -n "-Inone$i "; done) -Ii
the same file 50 times|$CC -c $(for i in $(seq 50); do echo -n "a.c "; done)
two files of one name|mkdir s; echo 'int s;' > s/a.c; $CC -c a.c s/a.c; $CC -c s/a.c a.c
an output that is a later input|echo 'int z;' > z.o; $CC -Ii -c a.c b.c -xc a.o
LD_PRELOAD|LD_PRELOAD=/lib/x86_64-linux-gnu/libm.so.6 $CC -c a.c -o o.o
SIGPIPE ignored|trap '' PIPE; $CC -c err.c -o o.o 2>&1 | true
under nice and a new session|setsid -w nice $CC -c a.c -o o.o
time zone|for z in UTC Asia/Tokyo EST5EDT none :America/New_York '<+14>-14' ; do echo 'const char d[] = __DATE__;' > t.c; TZ=$z $CC -c t.c -o o.$RANDOM.o; done; cat o.*.o | wc -c; rm -f o.*.o'''
bad=0
for l in T.split('\n'):
    n,c=l.split('|',1); R=[]
    for x in b:
        d='/dev/shm/envc'; subprocess.run(['chmod','-R','755',d],capture_output=True); shutil.rmtree(d,ignore_errors=True); os.makedirs(d+'/i')
        open(d+'/a.c','w').write('int a(int x) { return x + 1; }\n'); open(d+'/b.c','w').write('#include "h.h"\nint b = H;\n'); open(d+'/i/h.h','w').write('#define H 4\n'); open(d+'/err.c','w').write('int e(void) { return x; }\n')
        try: q=subprocess.run(['bash','-c',c],cwd=d,env={'PATH':'/usr/bin:/bin','CC':x,'D':d},capture_output=True,timeout=25); r=(q.returncode,q.stdout.decode('latin1'),q.stderr.decode('latin1').replace(x,'CC'))
        except subprocess.TimeoutExpired: r=('timeout','','')
        subprocess.run(['chmod','-R','u+rwX',d]); s={}
        for p,ds,fs in os.walk(d):
            for f in fs:
                g=os.path.join(p,f)
                if not os.path.islink(g) and os.path.isfile(g): s[os.path.relpath(g,d)]=hashlib.sha256(open(g,'rb').read()).hexdigest()[:10]
        R.append(r+(s,))
    if R[0]!=R[1]:
        bad+=1; print('DIFF',n); 
        for i,m in enumerate(('exit','stdout','stderr','files')):
            if R[0][i]!=R[1][i]: print('   ',m,'new',str(R[0][i] if i<3 else {k:v for k,v in R[0][3].items() if R[1][3].get(k)!=v})[:230],'| base',str(R[1][i] if i<3 else {k:v for k,v in R[1][3].items() if R[0][3].get(k)!=v})[:230])
    elif R[0][0]=='timeout': print('both hang:',n)
print(len(T.split('\n')),'surroundings,',bad,'differ')
