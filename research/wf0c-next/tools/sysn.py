#!/usr/bin/env python3
# sysn.py BUILD...: system calls a process, by name, for the rows with a process a file and the single files
import os,subprocess,re,collections,sys
W=os.environ['WF_SCRATCH']
for c,n in (('musl1336',53),('ctest220',9),('lua33',5),('shell',1),('radbin',1)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or None
    for b in sys.argv[1:]:
        T=collections.Counter(); k=0
        for u in un[::n]:
            r=subprocess.run(['strace','-f',f'{W}/bin/{b}/buster-cc']+fl+[u,'-o','/dev/shm/st.o'],capture_output=True,text=True,cwd=cwd).stderr; k+=1
            for l in r.split('\n'):
                m=re.match(r'(?:\[pid \d+\] )?(\w+)\(.*= (-?\w+)',l)
                if m: T[m.group(1)+(' FAIL' if m.group(2).startswith('-') else '')]+=1
        print('%-9s %-5s'%(c,b),', '.join('%s %.1f'%(a,x/k) for a,x in T.most_common(12)))
