#!/usr/bin/env python3
# ccs.py SLOTS OUT FUNCTION...: for each function, the instructions of sqlite3, lnk and radbin with preserve_none on it alone (against none)
import sys,os,re,glob,subprocess,shutil,concurrent.futures as cf,queue
W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu
slots=sys.argv[1].split(','); out=sys.argv[2]; Q=queue.Queue(); [Q.put(s) for s in slots]; T='/home/user/buster/research/wf0c-next/tools'
def edit(d,names):
    n=0
    for f in glob.glob(d+'/src/buster/compiler/*.c'):
        s=o=open(f).read()
        for x in names:
            s,k=re.subn(r'(?m)^(static (?:inline )?)((?:const )?(?:struct )?[\w]+ \**)('+x+r'\()',r'\1__attribute__((preserve_none)) \2\3',s); n+=k
        if s!=o: open(f,'w').write(s)
    return n
def count(b,r):
    fl,un,cwd=spmu.args(r); d=f'/dev/shm/ccs.{os.path.basename(b)}.{r}'; os.makedirs(d,exist_ok=True); o=d+'/o.txt'
    if os.path.exists(o): os.remove(o)
    subprocess.run([W+'/sde/pinkit/pin','-t',W+'/pin/obj-intel64/pmu.so','-model','0','-o',o,'--',f'{b}/buster-cc']+fl+un+['-o',d+'/x.o'],cwd=cwd or d,capture_output=True)
    n=sum(int(l.split()[1])*int(l.split()[4]) for l in open(o)); shutil.rmtree(d); return n
def one(names):
    s=Q.get()
    try:
        d=f'{W}/{s}'; shutil.rmtree(d+'/src'); shutil.copytree('/root/wf0c/snap/src',d+'/src',symlinks=True); k=edit(d,names); b=f'{W}/bin/ccs_{s}'; e=dict(os.environ); e['EXTRA']='-g0 -Wno-backend-plugin'
        r=subprocess.run([T+'/build.sh',d,b],capture_output=True,text=True,env=e)
        if 'cc ok' not in r.stdout: return names,k,None
        return names,k,[count(b,x) for x in ('sqlite3','lnk','radbin')]
    finally: Q.put(s)
if __name__=='__main__':
    F=[x.split('+') for x in sys.argv[3:]]; base=one([])[2]
    with open(out,'a') as f: f.write('base %s\n'%base)
    with cf.ThreadPoolExecutor(len(slots)) as x:
        for r in cf.as_completed([x.submit(one,n) for n in F]):
            n,k,c=r.result(); l='%-60s %d places  %s'%('+'.join(n),k,'failed' if c is None else '  '.join('%+.3f%%'%(100*(a/b-1)) for a,b in zip(c,base)))
            with open(out,'a') as f: f.write(l+'\n')
