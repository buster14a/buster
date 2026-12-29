#!/usr/bin/env python3
# crfuzz.py NEW CORPUS [SEED] [COUNT] [JOBS]: a corpus with other line ends. Each round copies its sources and headers, gives each file its own mix of
# \n, \r\n, \r and \<LF><CR>, stray carriage returns, long comments and __LINE__ uses, and in a third of the units an error, and compiles units with B and
# with NEW: exit code, messages and object have to be the same. Differences stay in /dev/shm/crf/bad
import os,random,subprocess,sys,shutil,re,concurrent.futures as cf
W=os.environ['WF0C']; B=os.environ.get('BASE',W+'/bin/B/buster-cc'); N=f'{W}/bin/{sys.argv[1]}/buster-cc'; C=sys.argv[2]
seed=int(sys.argv[3]) if len(sys.argv)>3 else 1; count=int(sys.argv[4]) if len(sys.argv)>4 else 20; jobs=int(sys.argv[5]) if len(sys.argv)>5 else 3; per=int(os.environ.get('PER','40'))
sys.path.insert(0,W+'/tools'); import spmu
D='/dev/shm/crf'; os.makedirs(D+'/bad',exist_ok=True)
fl,un,cwd=spmu.args(C)
def ends(r):
    k=r.randint(0,9)
    if k<2: return lambda i:b'\r\n'
    if k==2: return lambda i:b'\r'
    if k==3: return lambda i:b'\n'
    if k<6: return lambda i:r.choice([b'\n',b'\r\n',b'\r'])
    if k==6: a=r.randint(1,3000); return lambda i:b'\n' if i<a else b'\r\n'
    if k==7: a=r.randint(1,3000); return lambda i:b'\n' if i<a else r.choice([b'\r\n',b'\r'])
    if k==8: p=r.choice([.001,.01,.1]); return lambda i:b'\r' if r.random()<p else b'\r\n'
    p=r.choice([.0005,.01]); return lambda i:b'\r' if r.random()<p else b'\n'
def change(r,t,unit,big):
    L=t.replace(b'\r\n',b'\n').split(b'\n'); e=ends(r); o=[]; n=len(L); depth=0; more=.02 if not big else .0005; last=n-1
    inside=False; was=False
    for i,l in enumerate(L):
        here=inside or was; q=re.sub(rb'"(\\\\.|[^"\\\\])*"|//.*',b'',l) if not inside else l; a=q.rfind(b'/*'); z=q.rfind(b'*/'); inside=a>z if max(a,z)>=0 else inside
        cont=l.rstrip(b' \t').endswith(b'\\'); was,here=cont,here or was
        if here: o.append(l); o.append((r.choice([b'\n\r',b'\r',b' \r',b'\r\n',b' \t\r\n']) if cont and not inside and r.random()<.3 else e(i)) if i!=last else b''); continue
        if unit and l.rstrip()==b'}' and l[:1]==b'}' and r.random()<more*2:
            nl=lambda:b'\\'+r.choice([b'\r',b'\n',b'\r\n',b' \r\n',b'\n\r',b' \t\r']); w=lambda n:b''.join(b'x%d '%k+(nl() if r.random()<.1 else b'') for k in range(r.choice([5,200,1500,4000]))) 
            o.append(l+e(i)); o.append(b'static const char crf_s%d[] = "'%i+w(0)+b'";'+e(i)+b'#define CRF_%d '%i+w(1)+e(i)+b'enum { crf_l%d = __LINE__ };'%i+e(i)); o.append(b'/*'+b''.join(b' c%d'%k+(e(k) if r.random()<.2 else b'') for k in range(r.choice([9,900,3000])))+b'*/'+r.choice([e(i),e(i)+e(i),b' ',b'']) if r.random()<.5 else b''); continue
        if not cont and l.endswith(b';') and b'//' not in l and r.random()<more: l+=b' /* '+b'x'*r.randint(0,60)+(r.choice([b'\r',b'\r\n',b'\n',b'\\\r',b'\\\n\r',b'*\\\r/ /*'])+b'c'*r.randint(0,99))*r.randint(1,r.choice([3,40,200]))+b' */'
        if not cont and l.startswith(b'}') and l.rstrip()==b'}' and unit and r.random()<more*4: l+=e(i)+b'enum { crf_%d = __LINE__ };'%i
        if l.lstrip().startswith(b'#define') and not cont and b'/*' not in l and b'//' not in l and r.random()<more: l+=b' /* '+b'y\r'*r.randint(1,2000)+b' */'
        o.append(l)
        if i!=last:
            x=e(i)
            if cont and r.random()<.3: x=r.choice([b'\n\r',b'\r',b' \r',b'\r\n',b' \t\r\n'])
            o.append(x)
    t=b''.join(o)
    if unit and r.random()<.33:
        p=r.randrange(len(t)+1); k=r.randint(0,3)
        t=t[:p]+(t[p+1:] if k==0 else r.choice([b'"',b"'",b'/*',b'\r#error x\r',b'@',b')',b'}',b'\\\r',b'\r\r',b'#if 0\r'])+t[p:])
    return t
def run(b,args,d,out):
    if os.path.exists(out): os.remove(out)
    try: p=subprocess.run([b]+args+['-o',out],cwd=d,capture_output=True,timeout=60); x=(p.returncode,p.stdout,p.stderr)
    except subprocess.TimeoutExpired: x=('timeout',b'',b'')
    return x+(open(out,'rb').read() if os.path.exists(out) else None,)
def one(s):
    r=random.Random(s); root=os.path.commonpath([os.path.dirname(os.path.normpath(os.path.join(cwd,u))) for u in un]+[os.path.normpath(cwd)]) if cwd else os.path.dirname(un[0])
    d=f'{D}/{C}.{s}'; shutil.rmtree(d,ignore_errors=True); bad=[]
    U=[os.path.relpath(os.path.join(cwd or root,u),root) for u in un]; pick=r.sample(U,min(per,len(U)))
    for dp,dn,fn in os.walk(root):
        if '/.git' in dp: continue
        rd=os.path.relpath(dp,root); os.makedirs(os.path.join(d,rd),exist_ok=True)
        for f in fn:
            q=os.path.join(rd,f) if rd!='.' else f
            if f.endswith(('.c','.h','.inc','.def')) and (not f.endswith('.c') or cwd or q in pick):
                t=open(os.path.join(dp,f),'rb').read(); open(os.path.join(d,q),'wb').write(change(r,t,os.path.normpath(q) in [os.path.normpath(x) for x in pick],len(t)>500000))
    F=[x.replace(root,d) if root!='/' else x for x in fl]; cd=(cwd or root).replace(root,d); st=[0,0]
    for u in pick:
        p=os.path.relpath(os.path.join(d,u),cd); a=run(B,F+[p],cd,d+'/o.o'); b=run(N,F+[p],cd,d+'/o.o'); st[a[0]!=0]+=1
        if a!=b: a=run(B,F+[p],cd,d+'/o.o'); b=run(N,F+[p],cd,d+'/o.o') # a __TIME__ can fall between two seconds
        if a!=b: bad.append((u,a[0],b[0],a[1:3]==b[1:3],a[3]==b[3],b' '.join((a[2]+b'|'+b[2])[:400].split())))
    if bad: shutil.rmtree(f'{D}/bad/{C}.{s}',ignore_errors=True); shutil.move(d,f'{D}/bad/{C}.{s}')
    else: shutil.rmtree(d,ignore_errors=True)
    return s,st,bad
if __name__=='__main__':
    T=[0,0]; n=0
    with cf.ProcessPoolExecutor(jobs) as ex:
        for s,st,bad in ex.map(one,range(seed,seed+count)):
            T[0]+=st[0]; T[1]+=st[1]; n+=len(bad)
            for x in bad[:4]: print(s,x)
    print(f'{C}: {T[0]} compiled, {T[1]} refused, {n} differ')
