import os,sys
W=os.environ['WF_SCRATCH']; os.chdir(W+'/out')
rd=lambda c,e:open(f'{W}/args/{c}.{e}','rb').read()
c=sys.argv[1]; fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd(c,'units').split(b'\0')[:-1]]
cw=rd(c,'cwd').decode()
if cw: os.chdir(cw)
def one(n,u,env):
    b=f'{W}/bin/{n}/buster-cc'; pid=os.posix_spawn(b,[b]+fl+[u,'-o','/dev/shm/flt.o'],env); _,st,ru=os.wait4(pid,0); return ru.ru_minflt
L=sys.argv[3:]
for i in [int(x) for x in sys.argv[2].split(',')]: print(i,os.path.basename(un[i]),*['%s=%s'%(n,[one(n,un[i],os.environ) for _ in range(3)]) for n in L])
