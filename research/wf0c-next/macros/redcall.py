#!/usr/bin/env python3
# redcall.py NEW MAINS FILE...: the smallest program of a file from callfuzz.py on which NEW prints other tokens than clang, and MAINS clang's (or `-` for any). NEW and MAINS
# are builds with hook.py's patch.
import os, re, subprocess, sys, itertools
sys.argv,A=[sys.argv[0],sys.argv[1],'1','1'],sys.argv[1:]
import callfuzz as c
NEW=c.W+A[0]+'/buster-cc'; MAIN=None if A[1]=='-' else c.W+A[1]+'/buster-cc'; T='/dev/shm/callfuzz/red.%d'%os.getpid()
def toks(b,f): r=c.dump(b,f); return (r[0],re.sub(rb'@\d+(?=\s|$)',b'',r[1]).split())
def bad(L):
    open(T+'.c','w').write('\n'.join(L)+'\n'); p=subprocess.run(['clang','-E','-P','-w',T+'.c'],capture_output=True)
    if p.returncode: return False
    open(T+'.e.c','wb').write(p.stdout); w=toks(NEW,T+'.e.c')
    if w[0] or w==toks(NEW,T+'.c'): return False
    if MAIN and w!=toks(MAIN,T+'.c'): return False
    return True
TOK=re.compile(r'"[^"]*"|\w+|##|#|\S|\s+')
def shrink(L):
    done=False
    while not done:
        done=True
        for i in range(len(L)-1,-1,-1):
            N=L[:i]+L[i+1:]
            if N and bad(N): L=N; done=False
        for i in range(len(L)):
            m=re.match(r'(#define \w+(?:\([^)]*\))? ?|"[^"]*" ?)(.*)',L[i])
            if not m: continue
            h,b=m.groups(); t=TOK.findall(b); n=len(t)
            for size in range(min(n,12),0,-1):
                k=0
                while k+size<=len(t):
                    N=t[:k]+t[k+size:]
                    if bad(L[:i]+[h+''.join(N)]+L[i+1:]): t=N; done=False
                    else: k+=1
            for k in range(len(t)):
                for r in ('1','x'):
                    if re.match(r'\w',t[k]) and t[k] not in ('1','x') and bad(L[:i]+[h+''.join(t[:k]+[r]+t[k+1:])]+L[i+1:]): t[k]=r; done=False
            L=L[:i]+[h+''.join(t)]+L[i+1:]
    return L
for f in A[2:]:
    L=[l for l in open(f).read().split('\n') if l]
    if not bad(L): print('== not bad:',f); continue
    L=shrink(L); bad(L); s=lambda x:b' '.join(x[1]).decode()
    print('==',f.split('/')[-1]); print('\n'.join(L)); print('   clang',s(toks(NEW,T+'.e.c'))); print('   new  ',s(toks(NEW,T+'.c'))); 
    if MAIN: print('   main ',s(toks(MAIN,T+'.c')))
for x in ('.c','.e.c'): os.path.exists(T+x) and os.unlink(T+x)
