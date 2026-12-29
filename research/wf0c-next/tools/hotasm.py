#!/usr/bin/env python3
# hotasm.py BUILD ROW FUNC [SHARE]: the function's instructions with how often each runs, blocks in address order that hold SHARE (0.9) of its instructions
import sys,os,re,subprocess,collections
W=os.environ['WF_SCRATCH']; b,row,fn=sys.argv[1:4]; sh=float(sys.argv[4]) if len(sys.argv)>4 else .9; exe=f'{W}/bin/{b}/buster-cc'
dis=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','--disassemble-symbols='+fn,exe],capture_output=True,text=True).stdout
A=[];T={}
for l in dis.split('\n'):
    m=re.match(r'\s*([0-9a-f]+):\s+(.*)',l)
    if m: a=int(m.group(1),16); A.append(a); T[a]=m.group(2)
I={a:i for i,a in enumerate(A)}; ex=collections.Counter(); bm=collections.Counter()
for l in open(f'{W}/out/{b}.{row}'):
    p=l.split(); a=int(p[0],16)
    if a in I:
        for j in range(I[a],min(len(A),I[a]+int(p[1]))): ex[A[j]]+=int(p[4])
        bm[A[min(len(A)-1,I[a]+int(p[1])-1)]]+=int(p[5])
tot=sum(ex.values()); C=collections.Counter()
for a in A:
    t=T[a]; k='other'
    if re.search(r'\(%rsp',t): k='stack store' if re.search(r',\s*-?(0x[0-9a-f]+)?\(%rsp',t) else 'stack load or operation'
    elif re.search(r'\t.*\(%',t) or re.search(r'0x[0-9a-f]{6,}\b(?!.*<)',t) and not t.startswith(('mov\t$','j')): k='memory'
    elif t.startswith('j'): k='jumps'
    elif t.startswith(('push','pop')): k='push, pop'
    elif t.startswith(('mov','cmov')): k='moves'
    C[k]+=ex[a]
print(fn,'%.2fM instructions run, %d in the function; '%(tot/1e6,len(A))+', '.join('%s %.0f%%'%(k,100*v/tot) for k,v in C.most_common()))
S=sorted(ex.values(),reverse=True); c=0
for v in S:
    c+=v
    if c>=sh*tot: break
last=None
for a in A:
    if ex[a]>=v:
        if last is not None and I[a]!=last+1: print('   ...')
        print('%7.1fK %s %x: %s'%(ex[a]/1e3,'%5.1fK'%(bm[a]/1e3) if bm[a]>300 else '      ',a,T[a][:110])); last=I[a]
