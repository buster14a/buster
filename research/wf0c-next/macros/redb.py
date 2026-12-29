# redb.py DIR [crash]: drops files, lines, then bytes of a batch while the two builds still differ (or NEW crashes)
import sys,subprocess,os,shutil,time
d=sys.argv[1];crash=len(sys.argv)>2
W=os.environ['WF0C']+'/bin/';A,B=os.environ.get('BA','DB'),os.environ.get('BB','DN')
T0=time.time();LIM=float(os.environ.get('LIM','75'))
OLD=os.environ.get('OUT','/dev/shm');w='/dev/shm/redb.%d'%os.getpid();shutil.copytree(d,w);os.chdir(w)
names=[f'p{i}.c' for i in range(6) if os.path.exists(f'p{i}.c')]
F={n:open(n,'rb').read() for n in names+['h1.h','h2.h'] if os.path.exists(n)}
def run(x,ns): return subprocess.run([W+x+'/buster-cc','-c']+ns,capture_output=True)
def bad(f):
    if time.time()-T0>LIM: return False
    ns=[n for n in names if n in f]
    if not ns: return False
    for n,t in f.items(): open(n,'wb').write(t)
    r=run(B,ns)
    if crash: return r.returncode<0
    q=run(A,ns)
    if os.environ.get("RC0") and (q.returncode or r.returncode): return False
    o=q.stdout+q.stderr+r.stdout+r.stderr
    return (q.returncode,q.stdout,q.stderr)!=(r.returncode,r.stdout,r.stderr) and b'exhaust' not in o and b'capac' not in o
assert bad(F),'no difference'
for n in list(names):
    G={k:v for k,v in F.items() if k!=n}
    if bad(G): F=G
def cut(n,parts,join):
    global F
    s=max(1,len(parts)//2)
    while s>=1:
        i=0
        while i<len(parts):
            q=parts[:i]+parts[i+s:]
            G=dict(F);G[n]=join.join(q)
            if bad(G): parts=q;F=G
            else: i+=s
        s//=2
for rnd in range(2):
    for n in list(F): cut(n,F[n].split(b'\n'),b'\n')
for n in list(F): 
    if len(F[n])<3000: cut(n,[bytes([c]) for c in F[n]],b'')
bad.__globals__['LIM']=1e9
for n,t in F.items(): open(n,'wb').write(t);print('---',n);print(t.decode('latin1'))
ns=[n for n in names if n in F]
for x in (A,B): r=run(x,ns);print('==',x,r.returncode);print((r.stdout+r.stderr).decode('latin1')[-400:])
shutil.rmtree(sys.argv[1].rstrip('/')+'.red',ignore_errors=True);shutil.move(w,OLD+'/'+os.path.basename(sys.argv[1].rstrip('/'))+'.red')
