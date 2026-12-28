#!/usr/bin/env python3
# shufcmp.py NEW BASE ROUNDS CORPUS...: each round compiles a random subset of a corpus in a random order with both compilers and compares
# the objects, the messages and the exit codes.
import sys,os,random,subprocess,shutil,filecmp
S=os.environ['WF_SCRATCH']
new,base,rounds=os.path.abspath(sys.argv[1]),os.path.abspath(sys.argv[2]),int(sys.argv[3])
r=random.Random(12345); bad=0; total=0
for c in sys.argv[4:]:
    fl=open(f'{S}/args/{c}.flags','rb').read().split(b'\0')[:-1]; un=open(f'{S}/args/{c}.units','rb').read().split(b'\0')[:-1]
    diffs=[]; n=0
    for k in range(rounds):
        u=un[:]; r.shuffle(u); u=u[:r.choice([len(u),len(u),max(2,len(u)//2),max(2,len(u)//5),max(2,len(u)//20)])]
        out=[]
        for t,b in (('n',new),('b',base)):
            d=f'/dev/shm/shuf.{os.getpid()}.{t}'; shutil.rmtree(d,ignore_errors=True); os.mkdir(d)
            p=subprocess.run([b.encode()]+fl+u,cwd=d,capture_output=True); out.append((d,p.returncode,p.stderr))
        a,b=sorted(os.listdir(out[0][0])),sorted(os.listdir(out[1][0]))
        if a!=b or out[0][1:]!=out[1][1:]: diffs.append((k,'files, messages or exit code'))
        for f in a:
            n+=1
            if f in b and not filecmp.cmp(out[0][0]+'/'+f,out[1][0]+'/'+f,False): diffs.append((k,f))
        for d,_,_ in out: shutil.rmtree(d)
    print(f'{c}: {rounds} orders, {n} objects, {len(diffs)} differ',diffs[:8]); bad+=len(diffs); total+=n
print('total',total,'objects,',bad,'differ')
