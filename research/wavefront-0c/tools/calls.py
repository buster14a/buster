import sys,re; S='/tmp/claude-0/s/744440734721/scratchpad'; sys.path.insert(0,S+'/tools'); import spmu,bisect,collections
b,o,pat=sys.argv[1:4]; A,N=spmu.syms(b); f,t=spmu.load(b,o); st=dict(zip(N,A)); cnt=collections.Counter(); addr={a:n for n,a in st.items()}
for l in open(o):
    p=l.split(); a=int(p[0],16)
    if a in addr: cnt[addr[a]]+=int(p[4])
rows=[(f[n][0],n,cnt[n]) for n in f if re.search(pat,n)]
for i,n,c in sorted(rows,reverse=True)[:int(sys.argv[4]) if len(sys.argv)>4 else 40]: print('%9.3fM ins %9d calls %8.0f ins/call  %s'%(i/1e6,c,i/max(c,1),n))
