import sys,os,subprocess,hashlib,shutil
W='/root/w'; b1,b2,src=sys.argv[1:4]; d='/dev/shm/dfr'; shutil.rmtree(d,ignore_errors=True); shutil.copytree(src,d); fl=open(d+'/flags').read().split()
def run(b):
    p=d+'/o.o'
    if os.path.exists(p): os.unlink(p)
    q=subprocess.run([f'{W}/bin/{b}/buster-cc']+fl+['-c','m.c','-o','o.o'],cwd=d,capture_output=True); return q.returncode,q.stderr,hashlib.sha256(open(p,'rb').read()).hexdigest() if os.path.exists(p) else ''
want=int(os.environ.get('RC','-1'))
def ok():
    a=run(b1); b=run(b2); return a!=b and (want<0 or a[0]==want)
assert ok(); fs=[f for f in sorted(os.listdir(d)) if f.endswith(('.c','.h'))]; ch=True
import re
while ch:
    ch=False
    for f in fs:
        L=re.findall(rb'[^\r\n]*(?:\r\n|\n\r|\r|\n)|[^\r\n]+',open(d+'/'+f,'rb').read()); n=max(1,len(L)//2)
        while True:
            i=0
            while i<len(L):
                M=L[:i]+L[i+n:]; open(d+'/'+f,'wb').write(b''.join(M))
                if ok(): L=M; ch=True
                else: i+=n
            open(d+'/'+f,'wb').write(b''.join(L))
            if n==1: break
            n//=2
for f in fs:
    t=open(d+'/'+f,'rb').read()
    if t: print(f,repr(t)[:600])
print(fl,'\n  ',b1,run(b1)[:2],'\n  ',b2,run(b2)[:2])
