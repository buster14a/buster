# red.py DIR [FILE]: drops lines, then bytes, of FILE (p0.c) while the two builds still differ
import sys,subprocess,os,shutil
d=sys.argv[1];f=sys.argv[2] if len(sys.argv)>2 else 'p0.c'
W=os.environ['WF0C']+'/bin/';A,B=os.environ.get('BA','DB'),os.environ.get('BB','DN')
w='/dev/shm/red.%d'%os.getpid();shutil.copytree(d,w);os.chdir(w)
fs=sorted(x for x in os.listdir('.') if x.startswith('p') and x.endswith('.c'))
def bad(t):
    open(f,'wb').write(t)
    r=[subprocess.run([W+x+'/buster-cc','-c']+fs,capture_output=True) for x in (A,B)]
    return (r[0].returncode,r[0].stdout,r[0].stderr)!=(r[1].returncode,r[1].stdout,r[1].stderr) and b'exhaust' not in r[0].stderr+r[1].stderr+r[0].stdout+r[1].stdout
t=open(f,'rb').read()
assert bad(t),'no difference'
def cut(parts,join):
    n=max(1,len(parts)//2)
    while n>=1:
        i=0
        while i<len(parts):
            q=parts[:i]+parts[i+n:]
            if bad(join.join(q)): parts=q
            else: i+=n
        n//=2
    return parts
t=b'\n'.join(cut(t.split(b'\n'),b'\n'))
if len(t)<6000: t=bytes(b''.join(cut([bytes([c]) for c in t],b'')))
bad(t);print(t.decode('latin1'))
for x in (A,B): print('--',x);print(subprocess.run([W+x+'/buster-cc','-c']+fs,capture_output=True).stdout.decode('latin1')[-600:])
shutil.rmtree(w)
