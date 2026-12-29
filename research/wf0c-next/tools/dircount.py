import os,subprocess
W=os.environ['WF_SCRATCH']
for c,n in (('shell',0),('sqlite3',0),('radbin',0),('lnk',0),('raddbg',0),('lua33',12),('musl1336',334),('ctest220',55)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '.'
    for u in (un[:1] if not n else un[::n]):
        r=subprocess.run([W+'/bin/kdir/buster-cc']+fl+[u,'-o','/dev/shm/kd.o'],capture_output=True,text=True,cwd=cwd if cwd!='.' else None)
        print(c,os.path.basename(u),[l for l in r.stderr.split('\n') if l.startswith('SKIP')])
