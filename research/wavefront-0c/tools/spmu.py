#!/usr/bin/env python3
# Software PMU runs: spmu.py run BIN CORPUS OUT [batch|each[:N]] [model]   -> OUT (raw blocks)
#                    spmu.py sum BIN OUT [top]                             -> totals and by function
#                    spmu.py diff BIN0 OUT0 BIN1 OUT1 [top]                -> by function, second minus first
import sys,os,subprocess,bisect,collections
S='/tmp/claude-0/s/744440734721/scratchpad'
def args(c):
    A=os.environ.get('SPMU_ARGS',S+'/args')
    r=lambda e:open(f'{A}/{c}.{e}','rb').read()
    return [x.decode() for x in r('flags').split(b'\0')[:-1]],[x.decode() for x in r('units').split(b'\0')[:-1]],r('cwd').decode()
def run(b,c,out,mode='batch',model='1'):
    fl,un,cwd=args(c); d=f'/dev/shm/spmu.{os.path.basename(out)}'; os.makedirs(d,exist_ok=True)
    if os.path.exists(out): os.remove(out)
    pin=[S+'/sde/kit/pinkit/pin','-t',S+'/pmu/obj-intel64/pmu.so','-model',model,'-o',out,'--',b]
    n=int(mode.split(':')[1]) if ':' in mode else len(un); step=max(1,len(un)//n)
    for u in ([un] if mode=='batch' else [[x] for x in un[::step][:n]]):
        r=subprocess.run(pin+fl+u+(['-o',d+'/out.o'] if cwd else []),cwd=cwd or d,capture_output=True)
        if r.returncode: sys.exit('exit %d: %s'%(r.returncode,(r.stdout+r.stderr)[-600:].decode(errors='replace')))
def syms(b):
    s=[]
    for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
        p=l.split()
        if len(p)==3 and p[1] in 'tTwW': s.append((int(p[0],16),p[2]))
    return [x[0] for x in s],[x[1] for x in s]
F=['ins','ld','st','exec','misp','l1i','l1d','l2']
def load(b,o):
    A,N=syms(b); f=collections.defaultdict(lambda:[0]*8); t=[0]*8
    for l in open(o):
        a,n,nl,ns,c,bm,im,dm,l2=l.split(); c=int(c); a=int(a,16); i=bisect.bisect_right(A,a)-1
        v=[int(n)*c,int(nl)*c,int(ns)*c,c,int(bm),int(im),int(dm),int(l2)]; g=f[N[i] if i>=0 else '?']
        for k in range(8): g[k]+=v[k]; t[k]+=v[k]
    return f,t
def cost(v): return v[0]*0.17+v[4]*26+v[5]*8  # the records' price rule, in cycles: a rough user-cycle model
if __name__=='__main__':
    m=sys.argv[1]
    if m=='run': run(*sys.argv[2:])
    elif m=='sum':
        f,t=load(sys.argv[2],sys.argv[3]); top=int(sys.argv[4]) if len(sys.argv)>4 else 25
        print('total ins %.2fM ld %.2fM st %.2fM blocks %.2fM misp %.1fK l1i %.1fK l1d %.1fK l2 %.1fK model %.2fMcy'%(t[0]/1e6,t[1]/1e6,t[2]/1e6,t[3]/1e6,t[4]/1e3,t[5]/1e3,t[6]/1e3,t[7]/1e3,cost(t)/1e6))
        for n,v in sorted(f.items(),key=lambda x:-cost(x[1]))[:top]: print('%5.2f%% cy %5.2f%% ins %8.3fM misp %7.1fK l1i %7.1fK l1d %7.1fK  %s'%(100*cost(v)/cost(t),100*v[0]/t[0],v[0]/1e6,v[4]/1e3,v[5]/1e3,v[6]/1e3,n))
    elif m=='diff':
        f,t=load(sys.argv[2],sys.argv[3]); g,u=load(sys.argv[4],sys.argv[5]); top=int(sys.argv[6]) if len(sys.argv)>6 else 25
        for a,x in (('base',t),('head',u)): print('%s ins %.3fM ld %.2fM st %.2fM misp %.1fK l1i %.1fK l1d %.1fK l2 %.1fK model %.2fMcy'%(a,x[0]/1e6,x[1]/1e6,x[2]/1e6,x[4]/1e3,x[5]/1e3,x[6]/1e3,x[7]/1e3,cost(x)/1e6))
        print('ratio ins %.4f misp %.4f model %.4f'%(u[0]/t[0],u[4]/max(1,t[4]),cost(u)/cost(t)))
        d={n:[g.get(n,[0]*8)[k]-f.get(n,[0]*8)[k] for k in range(8)] for n in set(f)|set(g)}
        for n,v in sorted(d.items(),key=lambda x:-abs(cost(x[1])))[:top]: print('%+8.3fMcy ins %+8.3fM misp %+7.1fK l1i %+7.1fK l1d %+7.1fK  %s'%(cost(v)/1e6,v[0]/1e6,v[4]/1e3,v[5]/1e3,v[6]/1e3,n))
