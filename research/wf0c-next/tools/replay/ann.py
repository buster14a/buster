#!/usr/bin/env python3
# ann.py BUILD ROW FUNCTION [MIN]: a function's code with how often each instruction runs (thousands), mispredictions at branches, and source lines
import sys,os,subprocess,re,bisect
W='/root/wf0c'; b,row,fn=sys.argv[1:4]; mn=float(sys.argv[4]) if len(sys.argv)>4 else 0
g=f'{W}/bin/{b}g/buster-cc'; g=g if os.path.exists(g) else f'{W}/bin/{b}/buster-cc'
s=[l.split() for l in subprocess.run(['nm','-S',g],capture_output=True,text=True).stdout.split('\n') if l.endswith(' '+fn)][0]; lo=int(s[0],16); hi=lo+int(s[1],16)
E={}; M={}; tot=0
for l in open(f'{W}/out/{b}.{row}.h'):
    q=l.split(); a=int(q[0],16)
    if lo<=a<hi: E.setdefault(a,[]).append((int(q[1]),int(q[4]),int(q[5]),int(q[6])))
D=subprocess.run(['llvm-objdump','-dl','--no-show-raw-insn',f'--start-address={lo:#x}',f'--stop-address={hi:#x}',g],capture_output=True,text=True).stdout.split('\n')
I=[]; cur=''
for l in D:
    m=re.match(r'^\s*([0-9a-f]+):\s+(.*)$',l)
    if m: I.append((int(m[1],16),m[2],cur)); 
    elif l.startswith(';') and re.search(r':\d+$',l): cur=os.path.basename(l.split(':')[0])+':'+l.rsplit(':',1)[1]
A=[x[0] for x in I]; C=[0]*len(I); Z={}; 
for a,v in E.items():
    i=bisect.bisect_left(A,a)
    for n,c,bm,im in v:
        for k in range(i,min(i+n,len(I))): C[k]+=c
        e=min(i+n,len(I))-1; z=Z.setdefault(e,[0,0]); z[0]+=bm; z[1]+=im
last=''
for k,(a,t,c) in enumerate(I):
    if C[k]/1e3<mn: continue
    z=Z.get(k,(0,0)); print('%x %7.1f %6s %5s  %-60s %s'%(a,C[k]/1e3,'%.1f'%(z[0]/1e3) if z[0]>=50 else '','%.1f'%(z[1]/1e3) if z[1]>=100 else '',re.sub(r'\s+',' ',t)[:60],c if c!=last else '')); last=c
print('total %.2fM instructions'%(sum(C)/1e6))
