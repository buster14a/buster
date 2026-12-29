#!/usr/bin/env python3
# byline.py BUILD PMUFILE FUNC [N] [DIV]: a function's instructions by source line (the innermost), from a build with line tables
import sys,os,re,subprocess,collections,json
W=os.environ['WF_SCRATCH']; b,pf,fn=sys.argv[1:4]; N=int(sys.argv[4]) if len(sys.argv)>4 else 40; D=float(sys.argv[5]) if len(sys.argv)>5 else 1; exe=f'{W}/bin/{b}/buster-cc'
dis=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--disassemble-symbols='+fn,exe],capture_output=True,text=True).stdout
A=[int(m.group(1),16) for m in re.finditer(r'^\s*([0-9a-f]+):\s',dis,re.M)]; I={a:i for i,a in enumerate(A)}; ex=collections.Counter()
for l in open(pf):
    p=l.split(); a=int(p[0],16)
    if a in I:
        for j in range(I[a],min(len(A),I[a]+int(p[1]))): ex[A[j]]+=int(p[4])
q=subprocess.run(['llvm-symbolizer','--obj='+exe,'--output-style=JSON']+[hex(a) for a in A if ex[a]],capture_output=True,text=True).stdout.strip(); q=json.loads(q) if q.startswith('[') else [json.loads(z) for z in q.split('\n')]
C=collections.Counter(); src={}; T=sum(ex.values())
for a,z in zip([a for a in A if ex[a]],q):
    g=z['Symbol'][0]; k=(g['FileName'],g['Line']) 
    if 'include' in g['FileName'] and len(z['Symbol'])>1: g=z['Symbol'][1]; k=(g['FileName'],g['Line'])
    C[k]+=ex[a]
print(fn,'%.0f instructions'%(T/D))
for (f,l),v in sorted(C.items(),key=lambda x:-x[1])[:N]:
    if f not in src: src[f]=open(f).read().split('\n') if os.path.exists(f) else []
    print('%7.1f %s:%d %s'%(v/D,f.split('/')[-1],l,src[f][l-1].strip()[:120] if 0<l<=len(src[f]) else ''))
