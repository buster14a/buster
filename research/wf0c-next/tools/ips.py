#!/usr/bin/env python3
# ips.py BIN IPS [stages|top N|func NAME]: precise 9700X samples by stage, by function, or by instruction of a function
import sys,re,bisect,collections,subprocess,importlib.util
sp=importlib.util.spec_from_file_location('spmu',__import__('os').path.dirname(__import__('os').path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
src=open(__import__('os').path.dirname(__import__('os').path.abspath(__file__))+'/stages.py').read(); i=src.index('def stage(n):'); j=src.index('A=collections'); ns={'re':re}; exec(src[i:j],ns); stage=ns['stage']
A,N=m.syms(sys.argv[1]); F=collections.Counter(); K=0; P=collections.Counter()
for l in open(sys.argv[2]):
    c,a=l.split(); c=int(c); a=int(a,16)
    if a>=1<<46: K+=c; continue
    i=bisect.bisect_right(A,a)-1; F[N[i] if i>=0 else '?']+=c; P[a]+=c
T=sum(F.values()); mode=sys.argv[3]
if mode=='stages':
    S=collections.Counter()
    for n,c in F.items(): S[stage(n)]+=c
    print('user samples %d, kernel %d = %.1f%%'%(T,K,100*K/(T+K)))
    for s,c in S.most_common(): print('%5.1f%% %s'%(100*c/T,s))
elif mode=='top':
    s=0
    for n,c in F.most_common(int(sys.argv[4])): s+=c; print('%5.2f%% %5.1f%% %s'%(100*c/T,100*s/T,n))
else:
    f=sys.argv[4]; i=N.index(f); a,b=A[i],A[i+1]; t=F[f]; print('%s: %.2f%% of user'%(f,100*t/T))
    d=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--start-address=%d'%a,'--stop-address=%d'%b,sys.argv[1]],capture_output=True,text=True).stdout
    for l in d.split('\n'):
        q=re.match(r'\s*([0-9a-f]+):\s*(.*)',l)
        if q: x=int(q.group(1),16); print('%5.1f%% %x  %s'%(100*P.get(x,0)/t,x,q.group(2)[:120]) if P.get(x,0) else '       %x  %s'%(x,q.group(2)[:120]))
