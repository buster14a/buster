#!/usr/bin/env python3
# hwline.py LINESBUILD ROW FUNC[,FUNC] [N]: the 9700X's samples (EVT_L, EVT_E) of a function by the innermost source line: share of the row's user cycles, and mispredictions
import os,sys,bisect,collections,importlib.util,subprocess,json,re
W=os.environ['WF_SCRATCH']; lb,row,fns=sys.argv[1:4]; NN=int(sys.argv[4]) if len(sys.argv)>4 else 40; os.environ['EVT_BIN']=lb; a=sys.argv; sys.argv=['x',row]
sp=importlib.util.spec_from_file_location('evt',W+'/tools/evt.py'); e=importlib.util.module_from_spec(sp); sp.loader.exec_module(e); A,N=e.syms(); D=e.load(row); T=sum(D['c'].values()); src={}
exe=f'{W}/bin/{lb}/buster-cc'
for fn in fns.split(','):
    f='wf_'+fn if not fn.startswith('wf_') else fn; P={x for ev in D for x in D[ev] if N[bisect.bisect_right(A,x)-1]==f}; P=sorted(P)
    if not P: print(fn,'no samples'); continue
    q=subprocess.run(['llvm-symbolizer','--obj='+exe,'--output-style=JSON']+[hex(x) for x in P],capture_output=True,text=True).stdout.strip(); q=json.loads(q) if q.startswith('[') else [json.loads(z) for z in q.split('\n')]
    C=collections.defaultdict(lambda:[0,0])
    for x,z in zip(P,q):
        g=z['Symbol'][0]; g=z['Symbol'][1] if 'include' in g['FileName'] and len(z['Symbol'])>1 else g; k=(g['FileName'],g['Line']); C[k][0]+=D['c'].get(x,0); C[k][1]+=D['misp'].get(x,0)
    print('%s in %s: %.2f%% of the user cycles, %.1fK mispredictions'%(fn,row,100*sum(v[0] for v in C.values())/T,sum(v[1] for v in C.values())/1e3))
    for (p,l),v in sorted(C.items(),key=lambda x:-x[1][0])[:NN]:
        if p not in src: src[p]=open(p).read().split('\n') if os.path.exists(p) else []
        print('  %5.2f%% %6.2fK  %s:%d %s'%(100*v[0]/T,v[1]/1e3,p.split('/')[-1],l,src[p][l-1].strip()[:125] if 0<l<=len(src[p]) else ''))
