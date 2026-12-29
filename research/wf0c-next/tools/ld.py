#!/usr/bin/env python3
# ld.py DIR BUILD MODE ROW...: loads.sh's samples in Mcycles or thousands a compile. MODE fn: by function (load, wait, empty, cycles, loads beyond L2); line FUNC: the lines of one function; ip FUNC: its instructions
import os,sys,bisect,collections,subprocess,json
W=os.environ['WF_SCRATCH']; d,b,mode=sys.argv[1:4]; b=f'{W}/bin/{b}/buster-cc'; P={'load':20011,'wait':40009,'empty':20011,'l3':2003,'cycles':100003}
rest=sys.argv[4:]; fn=None
if mode in('line','ip'): fn=rest.pop(0)
S=[]
for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3 and p[1] in 'tTwWiI': S.append((int(p[0],16),p[2]))
A=[a for a,_ in S]; N=[n for _,n in S]
def name(a): i=bisect.bisect_right(A,a)-1; return N[i].replace('wf_','') if i>=0 else '?'
def read(row):
    r=row.replace(':','_'); n=2*sum(1 for _ in open(f'{W}/bp/prof/{d}/{r}.runs')); D=collections.defaultdict(collections.Counter)
    for l in open(f'{W}/bp/prof/{d}/{r}.ev'):
        e,c,a=l.split(); e=e.split('/')[0].split(':')[0]; a=int(a,16)
        if a<1<<47: D[e][a]+=int(c)*P[e]/n
    return D
E=['load','empty','wait','l3']
for row in rest:
    D=read(row); T={e:sum(D[e].values()) for e in P}
    print('%s: %.2fM user cycles; waits for a load %.1f%%, nothing there %.1f%%, waits for another %.1f%%, %.0fK loads beyond L2'%(row,T['cycles']/1e6,100*T['load']/T['cycles'],100*T['empty']/T['cycles'],100*T['wait']/T['cycles'],T['l3']/1e3))
    if mode=='fn':
        F=collections.defaultdict(collections.Counter)
        for e in P:
            for a,c in D[e].items(): F[name(a)][e]+=c
        print('%-34s %7s %7s | %6s %6s %6s %7s'%('function, in % of all user cycles','load','l3 K','cycles','empty','wait','load/own'))
        for f in sorted(F,key=lambda f:-F[f]['load'])[:int(os.environ.get('N','30'))]:
            v=F[f]; print('%-34s %7.2f %7.1f | %6.2f %6.2f %6.2f %6.0f%%'%(f,100*v['load']/T['cycles'],v['l3']/1e3,100*v['cycles']/T['cycles'],100*v['empty']/T['cycles'],100*v['wait']/T['cycles'],100*v['load']/max(1,v['cycles'])))
    else:
        X=sorted({a for e in P for a in D[e] if name(a)==fn}); L={}
        if mode=='line':
            for k in range(0,len(X),4000):
                o=subprocess.run(['llvm-symbolizer','--obj='+b,'--output-style=JSON']+[hex(a) for a in X[k:k+4000]],capture_output=True,text=True).stdout.strip()
                for a,q in zip(X[k:k+4000],json.loads(o) if o.startswith('[') else [json.loads(z) for z in o.split('\n')]):
                    s=q['Symbol']; L[a]=(s[-1]['Line'],' < '.join('%s:%d'%(z['FunctionName'].replace('wf_',''),z['Line']) for z in s[:-1]))
        else:
            for a in X: L[a]=(a,'')
        G=collections.defaultdict(collections.Counter)
        for e in P:
            for a,c in D[e].items():
                if a in L: G[L[a]][e]+=c
        for k in sorted(sorted(G,key=lambda k:-G[k]['load'])[:int(os.environ.get('N','30'))]):
            v=G[k]; print('%-10s load %5.2f%% l3 %6.1fK cycles %5.2f%% empty %5.2f%% wait %5.2f%%  %s'%(k[0] if mode=='line' else hex(k[0]),100*v['load']/T['cycles'],v['l3']/1e3,100*v['cycles']/T['cycles'],100*v['empty']/T['cycles'],100*v['wait']/T['cycles'],k[1][:150]))
