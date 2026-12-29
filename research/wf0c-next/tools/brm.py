#!/usr/bin/env python3
# brm.py BUILD ROW [N] [FUNC,...]: the most mispredicted branches by the model with their source; BUILD needs line tables, its row counted
import sys,os,collections,importlib.util,bisect,subprocess,json
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
bn,row=sys.argv[1:3]; n=int(sys.argv[3]) if len(sys.argv)>3 else 40; fn=set('wf_'+x for x in sys.argv[4].split(',')) if len(sys.argv)>4 else None
b=f'{W}/bin/{bn}/buster-cc'; A,N=m.syms(b); S=collections.Counter(); X=collections.Counter(); Z={}
for l in open(f'{W}/out/{bn}.{row}'):
    a,k,nl,ns,cc,bm,im,dm,l2=l.split(); a=int(a,16); S[a]+=int(bm); X[a]+=int(cc); Z[a]=int(k)
f=lambda a:N[bisect.bisect_right(A,a)-1]
T=sum(S.values()); C=[(a,c) for a,c in S.most_common() if fn is None or f(a) in fn]; print('%s %s: %.1fK of %.1fK'%(bn,row,sum(c for _,c in C)/1e3,T/1e3))
R=[]
for a,_ in C[:n]:
    o=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--start-address=%d'%a,'--stop-address=%d'%(a+500),b],capture_output=True,text=True).stdout.split('\n')
    I=[l for l in o if l.startswith(' ') and ':' in l][:Z[a]]; R.append((a,int(I[-1].split(':')[0],16),I[-1].split('\t')[1].strip() if '\t' in I[-1] else ''))
q=subprocess.run(['llvm-symbolizer','--obj='+b,'--output-style=JSON']+[hex(x[1]) for x in R],capture_output=True,text=True).stdout.strip(); q=json.loads(q) if q.startswith('[') else [json.loads(z) for z in q.split('\n')]; src={}
for (a,e,ins),z in zip(R,q):
    s=z['Symbol']; g=s[0]; p=g['FileName']
    if p not in src: src[p]=open(p).read().split('\n') if os.path.exists(p) else []
    t=src[p][g['Line']-1].strip()[:120] if 0<g['Line']<=len(src[p]) else ''
    print('%6.2fK of %6.1fK (%2d%%) %-5s %s:%d %s | %s'%(S[a]/1e3,X[a]/1e3,100*S[a]/max(1,X[a]),ins[:5],p.split('/')[-1],g['Line'],s[-1]['FunctionName'].replace('wf_','')[:22] if fn is None or len(fn)>1 else '',t))
