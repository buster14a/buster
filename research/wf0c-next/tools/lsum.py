#!/usr/bin/env python3
# lsum.py BIN OUT FUNC [N]: a function's instructions by source line of its own file (the outermost frame), from a build with -gline-tables-only
import sys,importlib.util,os,subprocess,json,collections,bisect
sp=importlib.util.spec_from_file_location('spmu',os.path.dirname(os.path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,o,want=sys.argv[1:4]; top=int(sys.argv[4]) if len(sys.argv)>4 else 40
A,N=m.syms(b); i=N.index(want); lo,hi=A[i],A[i+1]
D=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--start-address=%d'%lo,'--stop-address=%d'%hi,b],capture_output=True,text=True).stdout
I=sorted(int(l.split(':')[0],16) for l in D.split('\n') if ':' in l and l.startswith('  ') and l.split(':')[0].strip().isalnum())
C=collections.Counter(); X=collections.Counter()
for l in open(o):
    p=l.split(); x=int(p[0],16)
    if lo<=x<hi:
        k=bisect.bisect_left(I,x)
        for a in I[k:k+int(p[1])]: C[a]+=int(p[4])
        X[I[min(k+int(p[1])-1,len(I)-1)]]+=int(p[5])
r=subprocess.run(['llvm-symbolizer','--obj='+b,'--output-style=JSON']+[hex(a) for a in C],capture_output=True,text=True).stdout.strip()
r=json.loads(r) if r.startswith('[') else [json.loads(x) for x in r.split('\n')]
L=collections.Counter(); Y=collections.Counter(); W=collections.defaultdict(set)
for a,l in zip(C,r):
    s=l['Symbol']; f=s[-1]; k=(f['FileName'],f['Line']); L[k]+=C[a]; Y[k]+=X[a]; W[k].add(s[0]['FunctionName'])
T=sum(L.values()); print(want,'%.2fM instructions, %.1fK mispredicts'%(T/1e6,sum(Y.values())/1e3)); cache={}
for (f,l),x in L.most_common(top):
    if f not in cache:
        try: cache[f]=open(f).read().split('\n')
        except OSError: cache[f]=[]
    t=cache[f][l-1].strip()[:120] if 0<l<=len(cache[f]) else ''
    print('%7.0fK %4.1f%% %5.1fK %s:%d %s'%(x/1e3,100*x/T,Y[f,l]/1e3,os.path.basename(f),l,t))
