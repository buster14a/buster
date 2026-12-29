import subprocess,os,random,sys
W='/root/w'; rd=lambda c,e:open(f'{W}/args/{c}.{e}','rb').read(); b=sys.argv[1]; want=sys.argv[2].encode() if len(sys.argv)>2 else b'unterminated'
fl=[x.decode() for x in rd('musl1336','flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('musl1336','units').split(b'\0')[:-1]]; cwd=rd('musl1336','cwd').decode() or '/dev/shm/two'
def bad(o):
    q=subprocess.run([W+'/bin/'+b+'/buster-cc']+fl+o,cwd=cwd,capture_output=True); return q.returncode!=0 and want in q.stderr, q.stderr
seen=set()
for s in range(int(sys.argv[3]) if len(sys.argv)>3 else 400):
    r=random.Random(s); k=r.choice([2,3,5,20,200]); o=r.sample(un,k); f,e=bad(o)
    if not f: continue
    n=2
    while len(o)>=2:
        c=max(1,len(o)//n); done=False
        for i in range(0,len(o),c):
            p=o[:i]+o[i+c:]
            if p and bad(p)[0]: o=p; done=True; n=max(2,n-1); break
        if not done:
            if c==1: break
            n=min(len(o),n*2)
    key=tuple(x.split('/src/')[-1] for x in o)
    if key in seen: continue
    seen.add(key); print('seed',s,'files',k,'->',key,bad(o)[1].decode(errors='replace').strip()[-80:],flush=True)
