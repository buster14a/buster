#!/usr/bin/env python3
# missline.py BIN GBIN OUT N [REGEX]: the source lines whose branches miss most (blocks' last instructions)
import sys,re,subprocess,collections,importlib.util
sp=importlib.util.spec_from_file_location('spmu',__import__('os').path.dirname(__import__('os').path.abspath(__file__))+'/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
import bisect
A,N=m.syms(sys.argv[1]); R=re.compile(sys.argv[5]) if len(sys.argv)>5 else None
D=collections.Counter(); X=collections.Counter(); tot=0
rows=[]
for l in open(sys.argv[3]):
    p=l.split(); a=int(p[0],16); bm=int(p[5]); tot+=bm
    i=bisect.bisect_right(A,a)-1; f=N[i] if i>=0 else '?'
    if R and not R.search(f): continue
    if bm: rows.append((bm,a,f,int(p[1]),int(p[4])))
rows.sort(reverse=True); rows=rows[:int(sys.argv[4])*3]
# the block's last instruction: disassemble function ranges is slow; symbolize start and approximate end by the next block start
starts=sorted(int(l.split()[0],16) for l in open(sys.argv[3]))
def last(a,n):
    return a
q='\n'.join('0x%x'%a for _,a,_,_,_ in rows)
r=subprocess.run(['llvm-symbolizer','--obj='+sys.argv[2],'--no-inlines','--output-style=GNU'],input=q,capture_output=True,text=True).stdout.split('\n')
r2=subprocess.run(['llvm-symbolizer','--obj='+sys.argv[2],'--inlines','--output-style=LLVM'],input=q,capture_output=True,text=True).stdout.split('\n\n')
print('all misses',tot)
for k,(bm,a,f,n,c) in enumerate(rows[:int(sys.argv[4])]):
    g=r2[k].strip().split('\n'); where=' < '.join('%s:%s'%(g[i][:34],g[i+1].split('/')[-1].rsplit(':',1)[0]) for i in range(0,len(g)-1,2))
    print('%6.0f %5.1f%% %8d runs %5.2f  %3d ins  %x %s | %s'%(bm,100*bm/tot,c,bm/max(1,c),n,a,f,where[:230]))
