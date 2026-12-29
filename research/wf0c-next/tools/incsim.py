#!/usr/bin/env python3
# incsim.py BUILD: the look-ups of headers that each unit makes, by strace, and what rules for the search would cost for them
import subprocess,sys,re,os,collections,pickle
W=os.environ['WF_SCRATCH']; CC=f'{W}/bin/{sys.argv[1]}/buster-cc'
R={}
for c,n in (('musl1336',19),('ctest220',5),('lua33',3)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '/'
    dirs=[x[2:] for x in fl if x.startswith('-I')]; dirs=dirs or ['/usr/lib/clang/23/include','/usr/local/include','/usr/include/x86_64-linux-gnu','/usr/include']
    U=[]
    for u in un[::n]:
        r=subprocess.run(['strace','-f','-y','-e','trace=openat',CC]+fl+[u,'-o','/dev/shm/is.o'],capture_output=True,text=True,cwd=cwd).stderr; L=[]
        for d,name,res in re.findall(r'openat\((?:AT_FDCWD<[^>]*>|\d+<([^>]*)>), "([^"]+)"[^)]*\)\s*= (-?\d+)',r):
            if int(res)<0 or not d: continue
            k=[i for i,x in enumerate(dirs) if os.path.realpath(x)==os.path.realpath(d)]
            if k and not name.startswith('..'): L.append((name,k[0]))
        U.append(L)
    R[c]=(dirs,U)
pickle.dump(R,open(W+'/out/incsim.pkl','wb'))
for c,(dirs,U) in R.items():
    print(c,len(U),'units, look-ups a unit %.1f, with a / %.1f'%(sum(map(len,U))/len(U),sum(sum('/' in n for n,_ in L) for L in U)/len(U)),'misses by directory if nothing is listed:',[round(sum(sum(d>i for _,d in L) for L in U)/len(U),1) for i in range(len(dirs))])
