#!/usr/bin/env python3
# kline.py BUILD ROW KIND FUNC [N]: a function's cost while it handles one kind of directive line, by the innermost source line of its blocks, a line of that kind
import os,sys,bisect,importlib.util,collections,subprocess,json,re
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,r,kind,fn=sys.argv[1:5]; NN=int(sys.argv[5]) if len(sys.argv)>5 else 50; exe=f'{W}/bin/{b}/buster-cc'; A,N=m.syms(exe); B={}; on=False; n=1
for l in open(f'{W}/out/kinds.{r}'):
    p=l.split()
    if p[0]=='K': on=p[1]==kind; n=int(p[2]) if on else n; continue
    if on and N[bisect.bisect_right(A,int(p[0],16))-1]==fn: B[int(p[0],16)]=[int(x) for x in p[1:]]
dis=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--disassemble-symbols='+fn,exe],capture_output=True,text=True).stdout; I=[int(x.group(1),16) for x in re.finditer(r'^\s*([0-9a-f]+):\s',dis,re.M)]; X={a:i for i,a in enumerate(I)}
# a block's instructions: executions times length; the length is unknown here, so find it from the next block that starts or a branch
T=re.findall(r'^\s*([0-9a-f]+):\s+(\S+)',dis,re.M); ins=collections.Counter(); mis=collections.Counter(); im=collections.Counter()
for a,(c,bm,l1) in B.items():
    i=X.get(a)
    if i is None: continue
    j=i
    while j<len(T)-1 and not (T[j][1].startswith('j') or T[j][1].startswith('ret') or T[j][1].startswith('call')): j+=1
    k=j-i+1; e=c/k
    for q in range(i,j+1): ins[I[q]]+=e
    mis[I[j]]+=bm; im[a]+=l1
P=sorted(set(ins)|set(mis)|set(im)); q=subprocess.run(['llvm-symbolizer','--obj='+exe,'--output-style=JSON']+[hex(a) for a in P],capture_output=True,text=True).stdout.strip(); q=json.loads(q) if q.startswith('[') else [json.loads(z) for z in q.split('\n')]
C=collections.defaultdict(lambda:[0,0,0]); src={}
for a,z in zip(P,q):
    g=z['Symbol'][0]; g=z['Symbol'][1] if 'include' in g['FileName'] and len(z['Symbol'])>1 else g; k=(g['FileName'],g['Line']); C[k][0]+=ins[a]; C[k][1]+=mis[a]; C[k][2]+=im[a]
print('%s, %s in %s: %.0f instructions, %.2f mispredictions a line'%(fn,kind,r,sum(v[0] for v in C.values())/n,sum(v[1] for v in C.values())/n))
for (f,l),v in sorted(C.items(),key=lambda x:-(.235*x[1][0]+29.4*x[1][1]+10.5*x[1][2]))[:NN]:
    if f not in src: src[f]=open(f).read().split('\n') if os.path.exists(f) else []
    print('%6.1f cy %6.1f ins %6.3f misp  %s:%d %s'%((.235*v[0]+29.4*v[1]+10.5*v[2])/n,v[0]/n,v[1]/n,f.split('/')[-1],l,src[f][l-1].strip()[:130] if 0<l<=len(src[f]) else ''))
