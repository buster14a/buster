#!/usr/bin/env python3
# loops.py BUILD ROW [TOP]: the lowering's blocks that run many times a call of their function, by instructions, with source lines
import subprocess,sys,re,os,collections,bisect
W='/root/wf0c'; b,row=sys.argv[1:3]; top=int(sys.argv[3]) if len(sys.argv)>3 else 40; g=f'{W}/bin/{b}g/buster-cc'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu
front=re.compile(r'pp_|lex_|intern|warp|directive|encode|elf|register_define|define_|hdr_|include|late_|if_|macro|vfs|normalize|spelled|parse_int|unescape|spell_|t1|scan_string|classify')
A,N=spmu.syms(g); call={}; B=[]; tot=0
for l in open(f'{W}/out/{b}.{row}.h'):
    q=l.split(); a=int(q[0],16); n=int(q[1]); c=int(q[4]); i=bisect.bisect_right(A,a)-1; f=N[i]; tot+=n*c
    if A[i]==a: call[f]=max(call.get(f,0),c)
    B.append((f,a,n,c,int(q[5])))
S=collections.defaultdict(lambda:[0,0,[]])
for f,a,n,c,m in B:
    if front.search(f): continue
    k=call.get(f,0) or 1
    if c>=6*k: s=S[f]; s[0]+=n*c; s[1]+=m; s[2].append((n*c,a,c/k))
R=sorted(S.items(),key=lambda x:-x[1][0])[:top]
Q=[('%#x'%max(s[2])[1]) for f,s in R]; o=subprocess.run(['llvm-symbolizer','--obj='+g,'--output-style=GNU','-f','--no-inlines'],input='\n'.join(Q),capture_output=True,text=True).stdout.split('\n')
for i,(f,s) in enumerate(R): print('%5.2f%% %7.0fK ins %5.1fK misp  %7d calls  %6.0f rounds  %-40s %s'%(100*s[0]/tot,s[0]/1e3,s[1]/1e3,call.get(f,0),max(s[2])[2],f.replace('wf_',''),os.path.basename(o[2*i+1])))
