#!/usr/bin/env python3
# bysrc.py BUILD ROW FUNCTION [MIN_K] [TREE]: a function's instructions by the line of its own text, with what was inlined there
import subprocess,sys,re,os,collections,bisect
W='/root/wf0c'; b,row,fn=sys.argv[1:4]; mn=float(sys.argv[4]) if len(sys.argv)>4 else 3; tree=sys.argv[5] if len(sys.argv)>5 else W+'/w1'
g=f'{W}/bin/{b}g/buster-cc'; s=[l.split() for l in subprocess.run(['nm','-S',g],capture_output=True,text=True).stdout.split('\n') if l.endswith(' '+fn)][0]; lo=int(s[0],16); hi=lo+int(s[1],16); ex={}; bm=collections.Counter()
D=[int(m[1],16) for m in re.finditer(r'^\s*([0-9a-f]+):\s',subprocess.run(['llvm-objdump','-d','--no-show-raw-insn',f'--start-address={lo:#x}',f'--stop-address={hi:#x}',g],capture_output=True,text=True).stdout,re.M)]
for l in open(f'{W}/out/{b}.{row}.h'):
    q=l.split(); a=int(q[0],16)
    if lo<=a<hi:
        i=bisect.bisect_left(D,a)
        for k in range(i,min(i+int(q[1]),len(D))): ex[D[k]]=ex.get(D[k],0)+int(q[4])
        bm[D[min(i+int(q[1]),len(D))-1]]+=int(q[5])
A=sorted(ex); out=subprocess.run(['llvm-symbolizer','-a','--obj='+g,'--output-style=GNU','-f'],input='\n'.join('%#x'%a for a in A),capture_output=True,text=True).stdout.split('\n')
C=collections.Counter(); M=collections.Counter(); I=collections.defaultdict(collections.Counter); cur=None; ch=[]
def fl():
    if cur is None or not ch: return
    k=ch[-1][1].split()[0].rsplit('/',1)[-1]; C[k]+=ex[cur]; M[k]+=bm.get(cur,0)
    if len(ch)>1: I[k][ch[-2][0].replace('wf_','')]+=ex[cur]
i=0
while i<len(out):
    l=out[i]
    if l.startswith('0x'): fl(); cur=int(l,16); ch=[]; i+=1
    elif l and i+1<len(out): ch.append((l,out[i+1])); i+=2
    else: i+=1
fl(); src={}
def text(k):
    f,n=k.split(':')
    if f not in src:
        try: src[f]=open(f'{tree}/src/buster/compiler/{f}').read().split('\n')
        except OSError: src[f]=[]
    return src[f][int(n)-1].strip()[:140] if n.isdigit() and 0<int(n)<=len(src[f]) else ''
for k,c in sorted(C.items(),key=lambda x:(x[0].split(':')[0],int(x[0].split(':')[1]) if x[0].split(':')[1].isdigit() else 0)):
    if c>=mn*1e3: print('%7.1fK %5.2fK %6s %s%s'%(c/1e3,M[k]/1e3,k.split(':')[1],text(k),'   ['+' '.join('%s %.0f'%(n,v/1e3) for n,v in I[k].most_common(3))+']' if I[k] else ''))
print('total %.0fK, calls %.1fK'%(sum(C.values())/1e3,ex.get(lo,0)/1e3))
