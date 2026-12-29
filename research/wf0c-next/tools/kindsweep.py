#!/usr/bin/env python3
# kindsweep.py OUT NEW BASE [JOBS]: what kindsweep left in OUT: the programs that differ between the builds, by message, and of those that NEW takes the ones that
# clang refuses, by seed and clang's error, with an example and whether BASE takes them, too. Programs that clang refuses for another reason than their tokens
# (types, names, constants) are counted apart: the words are put anywhere.
import sys,os,re,glob,subprocess,collections,concurrent.futures as cf,tempfile
out,new,base=sys.argv[1:4]; jobs=int(sys.argv[4]) if len(sys.argv)>4 else 4
norm=lambda m: re.sub(r'^(?:t\.c:\d+: error: |fatal error: wavefront compile failed \(t\.c\): )','',m)
D=collections.defaultdict(list)
for f in glob.glob(out+'/diff.*.txt'):
    for l in open(f,encoding='latin-1'):
        p=l.rstrip('\n').split('\t'); 
        if len(p)<6: continue
        a,b=norm(p[4]),norm(p[5])
        if p[3].split('/')[0]!=p[3].split('/')[1]: k='EXIT %s: %s | %s'%(p[3],a,b)
        elif a==b: k='same first message, or object'if p[3]!='0/0' else 'OBJECT'
        else: k='message: %s | %s'%(a,b)
        D[re.sub(r"'[^']*'","'.'",k)].append((p[0],p[1],p[2]))
print('== differ',sum(map(len,D.values())))
for k,v in sorted(D.items(),key=lambda x:-len(x[1])): print(len(v),k[:230],'  ',v[0][0],v[0][1].split('/')[-1],v[0][2])
P={}
for f in glob.glob(out+'/taken.*'):
    for r in open(f,'rb').read().split(b'\0'):
        n,_,t=r.partition(b'\n')
        if t: P.setdefault(b' '.join(t.split()),(n.decode(),t))
print('== taken',len(P)); T=tempfile.mkdtemp(dir='/dev/shm')
def ask(a):
    i,(n,t)=a; f='%s/%d.c'%(T,i); open(f,'wb').write(t); r=subprocess.run(['clang','-w','-std=gnu17','-fsyntax-only','-ferror-limit=1',f],capture_output=True); os.unlink(f)
    e=[l for l in r.stderr.decode('latin-1').split('\n') if 'error:' in l]; return (n,t,re.sub(r'^.*?error: ','',e[0]) if e else '') 
R=collections.defaultdict(list)
with cf.ThreadPoolExecutor(jobs) as x:
    for n,t,e in x.map(ask,enumerate(P.values()),chunksize=32):
        if e: R[re.sub(r"'[^']*'","'.'",e)].append((n,t))
print('== clang refuses',sum(map(len,R.values())))
for e,v in sorted(R.items(),key=lambda x:-len(x[1])):
    s=collections.Counter(n for n,_ in v); d=T+'/b.c'; open(d,'wb').write(v[0][1]); m=subprocess.run([base,'-c',d,'-o',T+'/b.o'],capture_output=True).returncode
    print(len(v),e[:150],'| base',m,'|',dict(s.most_common(3))); open(out+'/clang.%s.c'%re.sub(r'\W+','_',e)[:60],'wb').write(b'\n'.join(t for _,t in v[:40]))
