#!/usr/bin/env python3
# evl.py EVENT ROW[,ROW...] [N] [FUNCTION]: source lines with the most samples of an event (c cycles, misp, stli, imiss, l3), a compile of each row, by the function's own line
import sys,os,subprocess,json,collections,bisect
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import evt
ev=sys.argv[1]; rows=sys.argv[2].split(','); n=int(sys.argv[3]) if len(sys.argv)>3 else 40; fn=sys.argv[4] if len(sys.argv)>4 else None
A,N=evt.syms(); D={r:evt.load(r)[ev] for r in rows}; X=set()
for r in rows:
    for a in D[r]:
        i=bisect.bisect_right(A,a)-1
        if fn is None or N[i]=='wf_'+fn or N[i]==fn: X.add(a)
X=sorted(X); L={}
for k in range(0,len(X),4000):
    o=subprocess.run(['llvm-symbolizer','--obj='+evt.b,'--output-style=JSON']+[hex(a) for a in X[k:k+4000]],capture_output=True,text=True).stdout.strip()
    for a,q in zip(X[k:k+4000],json.loads(o) if o.startswith('[') else [json.loads(z) for z in o.split('\n')]):
        s=q['Symbol']; f=s[-1]; L[a]=(f['FunctionName'].replace('wf_',''),f['FileName'].split('/')[-1],f['Line'],' < '.join('%s:%d'%(z['FunctionName'].replace('wf_',''),z['Line']) for z in s[:-1]))
S=collections.defaultdict(collections.Counter); I=collections.defaultdict(collections.Counter)
for r in rows:
    for a,c in D[r].items():
        if a in L: k=L[a][:3]; S[k][r]+=c; I[k][L[a][3]]+=c
tot={r:sum(D[r].values()) for r in rows}
print('%-58s'%ev,' '.join('%12s'%r for r in rows)); print('%-58s'%'all',' '.join('%12.0f'%tot[r] for r in rows))
src={}
for k in sorted(S,key=lambda k:-sum(S[k][r]/max(1,tot[r]) for r in rows))[:n]:
    f=k[1]; p='/dev/shm/v.m3/src/buster/compiler/'+f
    if f not in src: src[f]=open(p).read().split('\n') if os.path.exists(p) else []
    t=src[f][k[2]-1].strip()[:70] if k[2] and k[2]<=len(src[f]) else ''
    print('%-58s'%('%s %s:%d'%(k[0],f,k[2])),' '.join('%12.0f'%S[k][r] for r in rows),' ',t,'|',' ; '.join(x for x,_ in I[k].most_common(1))[:90])
