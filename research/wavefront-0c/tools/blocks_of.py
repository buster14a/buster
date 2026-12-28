#!/usr/bin/env python3
# blocks_of.py BIN OUT FUNC [n]: the blocks of one function by instructions, with their source lines.
import sys,subprocess,bisect
b,o,f=sys.argv[1:4]; top=int(sys.argv[4]) if len(sys.argv)>4 else 25
A=[];N=[]
for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3 and p[1] in 'tTwW': A.append(int(p[0],16)); N.append(p[2])
i=N.index(f); lo=A[i]; hi=A[i+1]
R=[]; tot=0; calls=0
for l in open(o):
    a,n,nl,ns,c,bm,im,dm,l2=l.split(); a=int(a,16); c=int(c); n=int(n)
    if lo<=a<hi: R.append((n*c,n,c,a,int(bm))); tot+=n*c; calls+=c if a==lo else 0
print(f,'ins',tot/1e6,'M; first block runs',calls)
R.sort(reverse=True)
L='/root/.cache/buster/toolchain/4444af0bee44de2d/llvm-23.1.4/bin/llvm-objdump'
for t,n,c,a,bm in R[:top]: print('%8.3fM  ins %3d x %8d misp %6d  at +0x%x'%(t/1e6,n,c,bm,a-lo),hex(a))
