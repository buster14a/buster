#!/usr/bin/env python3
# helpers.py BUILD ROW [TOP]: the lowering's instructions by the innermost inlined function, with how many places it stands in and its bytes that run
import subprocess,sys,re,os,collections,bisect,pickle
W='/root/wf0c'; b,row=sys.argv[1:3]; top=int(sys.argv[3]) if len(sys.argv)>3 else 60; g=f'{W}/bin/{b}g/buster-cc'
front=re.compile(r'pp_|lex_|intern|warp|directive|encode|elf|register_define|define_|hdr_|include|late_|if_|macro|vfs|structure|normalize|spelled|parse_int|unescape|memmove|memchr|memset|memcpy|spell_|t1|scan_string')
pk=f'{W}/out/{b}.{row}.inl.pkl'
if not os.path.exists(pk) or os.path.getmtime(pk)<os.path.getmtime(g):
    D=[]; fn=''; F=[]; Z=[]
    for l in subprocess.run(['llvm-objdump','-d',g],capture_output=True,text=True).stdout.split('\n'):
        m=re.match(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)',l)
        if m: D.append(int(m[1],16)); F.append(fn); Z.append(len(m[2].split()))
        else:
            m=re.match(r'^[0-9a-f]+ <(.*)>:',l)
            if m: fn=m[1]
    ex={}
    for l in open(f'{W}/out/{b}.{row}.h'):
        q=l.split(); i=bisect.bisect_left(D,int(q[0],16))
        for k in range(i,min(i+int(q[1]),len(D))): ex[k]=ex.get(k,0)+int(q[4])
    K=[k for k in sorted(ex) if not front.search(F[k])]
    out=subprocess.run(['llvm-symbolizer','-a','--obj='+g,'--output-style=GNU','-f'],input='\n'.join('%#x'%D[k] for k in K),capture_output=True,text=True).stdout.split('\n')
    R=[]; ch=[]; i=0; n=-1
    while i<len(out):
        l=out[i]
        if l.startswith('0x'):
            if n>=0: R.append((K[n],[c[0] for c in ch]))
            n+=1; ch=[]; i+=1
        elif l and i+1<len(out): ch.append((l,out[i+1])); i+=2
        else: i+=1
    R.append((K[n],[c[0] for c in ch])); pickle.dump([(F[k],ex[k],Z[k],c) for k,c in R],open(pk,'wb'))
R=pickle.load(open(pk,'rb')); I=collections.Counter(); P=collections.defaultdict(set); B=collections.Counter(); A=collections.Counter(); tot=sum(r[1] for r in R)
for f,n,z,c in R:
    if len(c)>1:
        I[c[0]]+=n; P[c[0]].add((f,c[1])); B[c[0]]+=z
        for x in set(c[:-1]): A[x]+=n
print('the lowering %.1fM instructions, %.1fM of them in inlined helpers'%(tot/1e6,sum(I.values())/1e6))
for x,n in A.most_common(top): print('%6.2f%% with all it holds, %6.2f%% itself  %4d places  %6.1f KB  %s'%(100*n/tot,100*I[x]/tot,len(P[x]),B[x]/1024,x))
