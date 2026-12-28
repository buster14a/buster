import os,sys,shutil,subprocess
S='/tmp/claude-0/s/744440734721/scratchpad'; c=sys.argv[1]; B=S+'/bundle'; O=f'{S}/orc/{c}'
r=lambda e:open(f'{S}/args_o/{c}.{e}','rb').read().split(b'\0')[:-1]
cmd=[S+'/base/buster-cc']+[x.decode() for x in r('flags')+r('units')]+['-o','/dev/shm/bis.o']; cwd=f'{O}/rad/build'
ok=lambda: subprocess.run(cmd,cwd=cwd,capture_output=True).returncode==0
ch=[]
for a,b in ((B+'/inputs/raddebugger',O+'/rad'),(B+'/hdr',O+'/hdr')):
    for d,_,fs in os.walk(a):
        for f in fs:
            p=d+'/'+f; q=b+d[len(a):]+'/'+f
            if open(p,'rb').read()!=open(q,'rb').read(): ch.append((p,q))
print(len(ch),'files changed; ok now?',ok()); bad=[]
def orig(L): [shutil.copyfile(p,q) for p,q in L]
sav={q:open(q,'rb').read() for _,q in ch}
def new(L): [open(q,'wb').write(sav[q]) for _,q in L]
def find(L):
    # L blanked, everything else original: fails. Find one culprit.
    while len(L)>1:
        h=L[:len(L)//2]; orig(ch); new(h)
        L=h if not ok() else L[len(L)//2:]
    return L[0]
rest=list(ch)
for _ in range(12):
    orig(ch); new(rest)
    if ok(): break
    x=find(rest); orig(ch); new([x]); 
    print('bad',x[0], 'alone fails' if not ok() else 'needs others'); rest.remove(x)
orig(ch); new(rest); print('left blanked',len(rest),'ok',ok())
