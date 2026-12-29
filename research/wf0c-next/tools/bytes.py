#!/usr/bin/env python3
# bytes.py BUILD ROW: what the bytes of the code that runs are made of, plain and weighted by the L1I misses of their lines
import sys,os,re,subprocess,collections
W=os.environ['WF_SCRATCH']; b,row=sys.argv[1:3]; exe=f'{W}/bin/{b}/buster-cc'
dis=subprocess.run(['llvm-objdump','-d',exe],capture_output=True,text=True).stdout
A=[]; N={}; T={}; F={}; cur=''
for l in dis.split('\n'):
    if l and l[0]!=' ' and l.endswith('>:'): cur=l.split('<')[1][:-2]; continue
    m=re.match(r'\s*([0-9a-f]+): ((?:[0-9a-f]{2} )+)\s*(.*)',l)
    if m:
        a=int(m.group(1),16); h=m.group(2).split(); 
        if m.group(3)=='' and A: N[A[-1]]+=len(h); continue
        A.append(a); N[a]=len(h); T[a]=(m.group(3),h); F[a]=cur
I={a:i for i,a in enumerate(A)}
miss=collections.Counter(); ex=collections.Counter(); ran=set()
for l in open(f'{W}/out/{b}.{row}'):
    a,k,nl,ns,cc,bm,im,dm,l2=l.split(); a=int(a,16); k=int(k); cc=int(cc); im=int(im); i=I.get(a)
    if i is None or not cc: continue
    e=A[i+k-1]+N[A[i+k-1]] if i+k-1<len(A) else a; n=(e-1>>6)-(a>>6)+1
    for q in range(a>>6,(e-1>>6)+1): miss[q]+=im/n
    for j in range(i,i+k): ran.add(A[j]); ex[A[j]]+=cc
C=collections.Counter(); WC=collections.Counter(); B=0; WB=0; dis32=collections.Counter(); off=collections.Counter()
for a in ran:
    t,h=T[a]; n=N[a]; w=miss[a>>6]/64; B+=n; WB+=n*w
    def add(k,v): C[k]+=v; WC[k]+=v*w
    m=re.search(r'(-?0x[0-9a-f]+)?\(%([a-z0-9]+)(?:,%([a-z0-9]+))?(?:,\d)?\)',t); d=int(m.group(1),16) if m and m.group(1) else 0
    if 'nop' in t.split('\t')[0] or t.startswith('nop') or 'xchgw\t%ax, %ax' in t: add('nop',n)
    if m:
        base=m.group(2); evex=h[0]=='62'
        if base=='rip': add('rip or absolute: 4 bytes',4)
        elif abs(d)>127 or d==128:
            if evex:
                pass
            if base=='rsp': add('frame, 4-byte offset: 3 to save',3)
            elif base in('r8','r9','r10','r11','r12','r13','r14','r15','rax','rbx','rcx','rdx','rsi','rdi','rbp'):
                if d<65536 and d>0 and not m.group(3): add('field, 4-byte offset: 3 to save',3); off[d]+=w; dis32[d]+=1
                elif d>=0x400000: add('table[reg], 4 bytes',4)
                else: add('other 4-byte offset',4)
    elif re.search(r'0x[4-9a-f][0-9a-f]{5}\(',t) or re.search(r'\(,%',t): add('table[reg], 4 bytes',4)
    if re.search(r'\$0x[0-9a-f]{3,}',t) and not t.startswith('mov'): add('4-byte constant in an operation',3)
    if h[0]=='62': add('EVEX instructions, whole',n)
    if t.startswith(('push','pop')): add('push and pop',n)
    if t.startswith('call'): add('calls',n)
print(b,row,'bytes run %.0f KB, instructions %d (%.2f bytes each), weighted misses %.0fK'%(B/1e3,len(ran),B/len(ran),WB/1e3))
for k,v in WC.most_common(): print('   %-36s %5.1f%% of the bytes, %5.1f%% weighted by misses'%(k,100*C[k]/B,100*v/WB))
print('   field offsets named most (weighted):',' '.join('%d:%d'%(o,dis32[o]) for o,_ in off.most_common(40)))
S=[v for _,v in off.most_common()]; print('   share of the 40, 64, 100 most named offsets: %.0f%% %.0f%% %.0f%%, distinct %d'%(100*sum(S[:40])/sum(S),100*sum(S[:64])/sum(S),100*sum(S[:100])/sum(S),len(S)))
