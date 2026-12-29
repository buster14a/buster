#!/usr/bin/env python3
# declshrink.py BASE NEW FILE [STEP...]: the smallest program of FILE's tokens on which two builds still differ in the same way, and the first of the STEPs that differs
import sys; sys.dont_write_bytecode=True
import sys,os,declfuzz as F
b,n,f=sys.argv[1:4]; P=lambda x:'/root/wf0c/bin/%s/buster-cc'%x if '/' not in x else x; b,n=P(b),P(n)
D='/dev/shm/declfuzz/s%d'%os.getpid()
def kind(a,c): return None if a==c else ('exit',a[0]//100,c[0]//100) if a[0]!=c[0] else ('message' if a[1]!=c[1] else 'object')
def ask(src,n=n):
    open(D+'.c','w',encoding='latin-1').write(src); return kind(F.run(b,D+'.c',D+'.a'),F.run(n,D+'.c',D+'.b'))
src=open(f,encoding='latin-1').read(); K=ask(src); T=F.TOK.findall(src); L=len(T)
def cut(T):
    k=max(1,len(T)//2)
    while True:
        i=0
        while i<len(T):
            c=T[:i]+T[i+k:]
            if ask(''.join(c))==K: T=c
            else: i+=k
        if k==1: break
        k//=2
    return T
while True:
    n0=len(T); T=cut(T)
    if len(T)==n0: break
s=''.join(T); print('---',f,K); print(s.strip())
ra,rb=(ask(s),0)
for x in (b,n): r=F.run(x,D+'.c',D+'.a'); print('  ',x.split('/')[-2],r[0],r[1].decode('latin-1').replace(D,'').strip()[:200].replace('\n',' | '))
for x in sys.argv[4:]:
    if ask(s,P(x)): print('   since',x); break
[os.unlink(D+e) for e in('.c','.a','.b') if os.path.exists(D+e)]
