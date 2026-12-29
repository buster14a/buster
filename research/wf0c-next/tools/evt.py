#!/usr/bin/env python3
# evt.py ROW [N]: the 9700X's samples by function, a compile (all files of the row): user cycles, mispredictions, failed store forwards, L1I misses, loads from beyond L2
import sys,os,bisect,subprocess,collections
W=os.environ['WF_SCRATCH']; b=W+'/bin/'+os.environ.get('EVT_BIN','m3g')+'/buster-cc'; LD=os.environ.get('EVT_L','L1'); ED=os.environ.get('EVT_E','E1'); P={'c':int(os.environ.get('EVT_P','100003')),'misp':5003,'stli':2003,'imiss':5003,'l3':2003}
def syms():
    S=[]
    for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
        p=l.split()
        if len(p)==3 and p[1] in 'tTwWiI': S.append((int(p[0],16),p[2]))
    return [a for a,_ in S],[n for _,n in S]
def load(row):
    r=row.replace(':','_'); D=collections.defaultdict(collections.Counter)
    n=2*sum(1 for _ in open(f'{W}/bp/prof/{LD}/{r}.runs')); 
    for l in open(f'{W}/bp/prof/{LD}/{r}.ip'):
        c,a=l.split(); a=int(a,16)
        if a<1<<47: D['c'][a]+=int(c)*P['c']/n
    n=2*sum(1 for _ in open(f'{W}/bp/prof/{ED}/{r}.runs'))
    for l in open(f'{W}/bp/prof/{ED}/{r}.ev'):
        e,c,a=l.split(); a=int(a,16)
        if a<1<<47: D[e.split('/')[0].rstrip(':')][a]+=int(c)*P.get(e.split('/')[0].rstrip(':'),1)/n
    return D
if __name__=='__main__':
    A,N=syms(); row=sys.argv[1]; D=load(row); F=collections.defaultdict(collections.Counter); T=collections.Counter()
    for e in D:
        for a,c in D[e].items():
            i=bisect.bisect_right(A,a)-1; F[N[i] if i>=0 else '?'][e]+=c; T[e]+=c
    print(row,'a compile: user %.2fM cycles, %.0fK mispredictions, %.0fK failed forwards, %.0fK L1I misses, %.0fK loads beyond L2'%(T['c']/1e6,T['misp']/1e3,T['stli']/1e3,T['imiss']/1e3,T['l3']/1e3)); print('%-36s %6s %8s %7s %7s %7s %7s'%('function','%','Kcycles','misp K','stli K','L1I K','L3 K'))
    for f in sorted(F,key=lambda f:-F[f]['c'])[:int(sys.argv[2]) if len(sys.argv)>2 else 40]:
        v=F[f]; print('%-36s %6.2f %8.0f %7.1f %7.1f %7.1f %7.1f'%(f.replace('wf_',''),100*v['c']/T['c'],v['c']/1e3,v['misp']/1e3,v['stli']/1e3,v['imiss']/1e3,v['l3']/1e3))
