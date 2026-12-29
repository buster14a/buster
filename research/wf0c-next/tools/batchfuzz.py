#!/usr/bin/env python3
# batchfuzz.py NAME CORPUS SEED COUNT [JOBS]: random subsets of a corpus in random orders as one batch: exit code 0 and every object that of the file compiled alone (by the same build)
import subprocess,os,random,sys,hashlib,shutil,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; n,c,seed,count=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4]); jobs=int(sys.argv[5]) if len(sys.argv)>5 else 3
b=f'{W}/bin/{n}/buster-cc'; rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read(); fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]
D=f'/dev/shm/bz.{n}.{c}'; shutil.rmtree(D,ignore_errors=True); os.makedirs(D+'/a'); H=lambda p:hashlib.sha256(open(p,'rb').read()).hexdigest() if os.path.exists(p) else None
def alone(u):
    o='%s/a/%s.o'%(D,hashlib.md5(u.encode()).hexdigest()); r=subprocess.run([b]+fl+[u,'-o',o],capture_output=True); h=H(o); return u,(r.returncode,h)
with cf.ThreadPoolExecutor(jobs) as ex: A=dict(ex.map(alone,un))
un=[u for u in un if A[u][0]==0]
def one(s):
    r=random.Random(s); k=min(len(un),r.choice([2,2,3,4,6,10,30,100])); o=[]; names=set()
    for u in r.sample(un,k):
        m=os.path.basename(u)
        if m not in names: names.add(m); o.append(u)
    d=f'{D}/{s}'; os.makedirs(d); q=subprocess.run([b]+fl+o,cwd=d,capture_output=True); bad=[]
    if q.returncode: bad=['exit %d %s'%(q.returncode,q.stderr[-150:])]
    else: bad=[u for u in o if H(d+'/'+os.path.basename(u)[:-1]+'o')!=A[u][1]]
    shutil.rmtree(d); return s,o,bad
k=0
with cf.ThreadPoolExecutor(jobs) as ex:
    for s,o,bad in ex.map(one,range(seed,seed+count)):
        if bad:
            k+=1
            if k<=5: print(s,len(o),'files:',[x.split('/')[-1] if x.endswith('.c') else x for x in bad[:4]],[os.path.basename(x) for x in o[:4]])
print(f'{n} {c}: {count} batches of {len(un)} files, {k} differ')
