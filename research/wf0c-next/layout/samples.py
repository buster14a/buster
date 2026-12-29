#!/usr/bin/env python3
# samples.py BIN OUT EDGES...: a text sample profile (llvm's format: function, line offset, discriminator) from exact edge counts. BIN has line tables.
import sys,subprocess,collections,os,glob
b,out,*fs=sys.argv[1:]; B=glob.glob(os.path.expanduser('~/.cache/buster/toolchain/*/llvm-*/bin'))[0]
E=collections.Counter()
for f in fs:
    L=[l.split() for l in open(f)]; t=sum(int(x[2]) for x in L) or 1
    for x in L: E[(int(x[0],16),int(x[1],16))]+=int(x[2])*1e8/t
inflow=collections.Counter(); outb=collections.defaultdict(list)
for (f,t),c in E.items(): inflow[t]+=c; outb[f].append((t,c))
# instructions with their counts
cnt={}; ins=[]; prev=0; pc=0
for l in subprocess.run([B+'/llvm-objdump','-d','--no-show-raw-insn','--no-leading-headers','--x86-asm-syntax=intel',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split(None,2)
    if len(p)<2 or not p[0].endswith(':') : 
        if l.endswith('>:'): prev=0
        continue
    try: a=int(p[0][:-1],16)
    except ValueError: continue
    m=p[1]; c=prev+inflow.get(a,0); cnt[a]=c; ins.append(a)
    prev=0 if m.startswith('j') or m in('ret','retq','ud2','int3') else c
hot=[a for a in ins if cnt[a]>=0.5]
o=subprocess.run([B+'/llvm-symbolizer','--obj='+b,'--verbose'],input='\n'.join(map(hex,hot))+'\n',capture_output=True,text=True).stdout.strip('\n').split('\n\n')
assert len(o)==len(hot),(len(o),len(hot))
def frames(t):
    R=[];cur=None
    for l in t.split('\n'):
        if l.startswith('  '):
            k,_,v=l.strip().partition(': '); cur[k]=v
        elif l: cur={'n':l}; R.append(cur)
    return [(f['n'],int(f.get('Line',0)),int(f.get('Function start line',0) or 0),int(f.get('Discriminator',0) or 0)) for f in R]
class P:
    def __init__(s): s.head=0; s.body={}; s.calls=collections.defaultdict(dict); s.kid={}
top={}
starts={}
for l in subprocess.run(['nm','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==3 and p[1] in 'tTwW': starts[int(p[0],16)]=p[2]
FSB=int(os.environ.get('FS','0'))  # keep flow-sensitive bits of discriminators
def dis(d): return d if FSB else d&0xff if False else d
unk=0
for a,t in zip(hot,o):
    F=frames(t)
    if F[-1][0]=='??' or F[-1][2]==0: continue
    if any(f[1]==0 for f in F): unk+=1; continue
    q=top.setdefault(F[-1][0],P()); 
    for i in range(len(F)-1,0,-1):
        k=((F[i][1]-F[i][2])&0xffff,F[i][3],F[i-1][0]); q=q.kid.setdefault(k,P())
    k=((F[0][1]-F[0][2])&0xffff,F[0][3]); q.body[k]=max(q.body.get(k,0),cnt[a])
    for tg,c in outb.get(a,()):
        if tg in starts and starts[tg]!=F[-1][0]: q.calls[k][starts[tg]]=q.calls[k].get(starts[tg],0)+c
for a,n in starts.items():
    if n in top and cnt.get(a,0): top[n].head=cnt[a]
def tot(q): return sum(q.body.values())+sum(tot(x) for x in q.kid.values())
def emit(w,q,ind):
    ks=[(k[0],k[1],0,k) for k in q.body]+[(k[0],k[1],1,k) for k in q.kid]
    for ln,d,kind,k in sorted(ks,key=lambda x:x[:3]+(str(x[3]),)):
        p=' '*ind+str(ln)+(f'.{d}' if d else '')+': '
        if kind==0:
            c=int(q.body[k]+.5); s=p+str(c)
            for n,v in sorted(q.calls.get(k,{}).items(),key=lambda x:-x[1]):
                if v>=1: s+=f' {n}:{int(v)}'
            w.append(s)
        else:
            x=q.kid[k]; w.append(p+k[2]+':'+str(int(tot(x)+.5))); emit(w,x,ind+1)
w=[]
for n,q in sorted(top.items(),key=lambda x:-tot(x[1])):
    w.append(f'{n}:{int(tot(q)+.5)}:{int(q.head+.5)}'); emit(w,q,1)
open(out,'w').write('\n'.join(w)+'\n'); print(len(top),'functions',len(w),'lines',os.path.getsize(out)>>10,'KiB; instructions run',len(hot),'without a line',unk)
