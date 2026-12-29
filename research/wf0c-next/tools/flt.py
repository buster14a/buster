#!/usr/bin/env python3
# flt.py BUILD...: minor faults of a process: singles, and the mean over units one process a file
import os,sys,subprocess,resource
W=os.environ['WF_SCRATCH']
rd=lambda c,e:open(f'{W}/args/{c}.{e}','rb').read()
def one(b,fl,u,cwd):
    pid=os.posix_spawn(b,[b]+fl+[u,'-o','/dev/shm/flt.%d.o'%os.getpid()],os.environ,file_actions=[(os.POSIX_SPAWN_OPEN,1,'/dev/null',os.O_WRONLY,0),(os.POSIX_SPAWN_OPEN,2,'/dev/null',os.O_WRONLY,0)]) if True else 0
    _,st,ru=os.wait4(pid,0); return ru.ru_minflt
R=[('shell',None),('sqlite3',None),('radbin',None),('lnk',None),('raddbg',None),('lua33',1),('musl1336',20),('ctest220',7)]
print('%-10s'%'',' '.join('%9s'%c+(':1' if s else '') for c,s in R))
for n in sys.argv[1:]:
    b=f'{W}/bin/{n}/buster-cc'; o=[]
    for c,s in R:
        fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd(c,'units').split(b'\0')[:-1]]; cwd=rd(c,'cwd').decode() or '.'
        os.chdir(cwd) if cwd!='.' else os.chdir(W+'/out')
        U=un[::s] if s else un[:1]; F=[one(b,fl,u,cwd) for u in U]; o.append(sum(F)/len(F))
    print('%-10s'%n,' '.join('%9.1f'%x+('  ' if R[i][1] else '') for i,x in enumerate(o)))
