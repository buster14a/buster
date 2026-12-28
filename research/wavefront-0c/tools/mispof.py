#!/usr/bin/env python3
# mispof.py BIN OUT FUNC [n]: the blocks of a function that end in the most mispredicts, with the source line of each (needs -g in BIN for lines)
import sys,subprocess
b,o,f=sys.argv[1:4]; top=int(sys.argv[4]) if len(sys.argv)>4 else 16
A=[];N=[]
for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3 and p[1] in 'tTwW': A.append(int(p[0],16)); N.append(p[2])
i=N.index(f); lo,hi=A[i],A[i+1]; R=[]
for l in open(o):
    a,n,nl,ns,c,bm,im,dm,l2=l.split(); a=int(a,16)
    if lo<=a<hi: R.append((int(bm),a,int(n),int(c),int(im)))
R.sort(reverse=True); print(f,'mispredicts',sum(r[0] for r in R),'l1i',sum(r[4] for r in R))
D='addr2line'
for bm,a,n,c,im in R[:top]:
    s=subprocess.run([D,'-e',b,'-i',hex(a+0)],capture_output=True,text=True).stdout.split('\n'); print('%7d of %8d  %3d ins  +0x%x  %s'%(bm,c,n,a-lo,' < '.join(x.split('/')[-1] for x in s if x)[:110]))
