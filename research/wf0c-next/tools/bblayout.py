#!/usr/bin/env python3
# bblayout.py BUILD MAPOBJ OUTDIR [SHARE]: cc.blocks (clang's -fbasic-block-sections list) and cc.order for a build whose object with a block address map is MAPOBJ.
# Blocks that at least SHARE of the small processes run come first, by function; then the other blocks that ran; those that never did stay in the cold section.
import os,subprocess,sys,collections,bisect,re,glob
W=os.environ['WF_SCRATCH']; name,obj,out=sys.argv[1:4]; share=float(sys.argv[4]) if len(sys.argv)>4 else 0.25
TB=glob.glob(os.path.expanduser('~/.cache/buster/toolchain/*/llvm-*/bin'))[0]; b=f'{W}/bin/{name}/buster-cc'
addr={}; 
for l in subprocess.run([TB+'/llvm-nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3: addr.setdefault(p[2],int(p[0],16))
F=[]; cur=None  # function: name, [(id, start, size)]
for l in subprocess.run([TB+'/llvm-readobj','--bb-addr-map',obj],capture_output=True,text=True).stdout.split('\n'):
    l=l.strip()
    if l.startswith('Name: '): cur=[l[6:],[]]; F.append(cur)
    elif l.startswith('ID: '): i=int(l[4:])
    elif l.startswith('Offset: '): o=int(l[8:],16)
    elif l.startswith('Size: '): cur[1].append((i,o,int(l[6:],16)))
B=[]
for f,bl in F:
    if f in addr:
        for i,o,z in bl: B.append((addr[f]+o,z,f,i))
B.sort(); S=[x[0] for x in B]
def blocks(path):
    C=collections.Counter()
    for l in open(path):
        p=l.split(); a=int(p[0],16); c=int(p[4]); k=bisect.bisect_right(S,a)-1
        if k>=0 and a<S[k]+max(1,B[k][1]): C[k]=max(C[k],c)
    return C
use=collections.Counter(); n=collections.Counter(); wt=collections.Counter()
P=[(o.split('/')[-1].split('.')[1],o) for o in glob.glob(f'{W}/out/bb/{name}.*')]
for c,o in P: n[c]+=1
for c,o in P:
    for k in blocks(o): use[k]+=1.0/n[c]/len(n)   # each corpus of small processes weighs the same
heat=collections.Counter()
for c in ('shell','sqlite3','ctest220','lua33'):
    C=blocks(f'{W}/out/{name}.{c}'); t=sum(C[k]*B[k][1] for k in C)
    for k in C: heat[k]+=C[k]/t
ran=set(use)|set(heat); G=collections.defaultdict(list)
for k,x in enumerate(B): G[x[2]].append(k)
L=['v1']; sym=[]  # (name, share, heat, size)
tot=[0,0,0]
for f,ks in G.items():
    ks.sort(key=lambda k:B[k][0]); r=[k for k in ks if k in ran]
    if not r or ks[0] not in ran: continue
    core=[k for k in r if use[k]>=share]; rest=[k for k in r if use[k]<share]
    if ks[0] not in core: rest=r; core=[]
    cl=[c for c in (core,rest) if c]
    L.append('f '+f); 
    for q,c in enumerate(cl):
        c.sort(key=lambda k:(k!=ks[0],B[k][0])) if q==0 else None
        L.append('c '+' '.join(str(B[k][3]) for k in c)); z=sum(B[k][1] for k in c)
        sym.append((f if q==0 else f'{f}.__part.{q}',max(use[k] for k in c) if c is core else 0.0,sum(use[k]*B[k][1] for k in c)/max(1,z),sum(heat[k]*B[k][1] for k in c)/max(1,z),z)); tot[0 if c is core else 1]+=z
    tot[2]+=sum(B[k][1] for k in ks if k not in ran)
print('functions %d; core %.0f KB, rest that ran %.0f KB, cold %.0f KB of these functions'%(len(L),tot[0]/1024,tot[1]/1024,tot[2]/1024))
old=[x for x in open(sys.argv[3]+'/cc.order').read().split('\n') if x]; code={s[0] for s in sym}|set(G)
data=[x for x in old if x not in G]  # constants and what has no blocks keep their order
core=sorted((s for s in sym if s[1]>0),key=lambda s:-s[2]); rest=sorted((s for s in sym if s[1]<=0),key=lambda s:(-s[2],-s[3]))
open(out+'/cc.blocks','w').write('\n'.join(L)+'\n'); open(out+'/cc.order','w').write('\n'.join(data[:1]+[s[0] for s in core]+[s[0] for s in rest]+data[1:])+'\n')
