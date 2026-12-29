#!/usr/bin/env python3
# eva.py ROW FUNCTION: a function's instructions with the 9700X's samples: cycles, mispredictions, failed forwards, L1I misses, loads beyond L2, in thousandths of the row's
import sys,os,subprocess,bisect
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import evt
row,fn=sys.argv[1:3]; A,N=evt.syms(); i=N.index(fn if fn.startswith('wf_') or fn in N else 'wf_'+fn); lo,hi=A[i],A[i+1]; D=evt.load(row); T={e:sum(D[e].values()) for e in D}
o=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn','-M','intel','--start-address=%d'%lo,'--stop-address=%d'%hi,evt.b],capture_output=True,text=True).stdout.split('\n')
print('%9s %6s %6s %6s %6s %6s'%('address','cyc','misp','stli','imiss','l3'))
for l in o:
    p=l.split(':',1)
    if len(p)<2 or not l.startswith('  '): continue
    try: a=int(p[0],16)
    except ValueError: continue
    v=['%6.2f'%(1000*D[e].get(a,0)/T[e]) if D[e].get(a,0) else '      ' for e in ('c','misp','stli','imiss','l3')]
    print('%9x'%a,' '.join(v),p[1].replace('\t',' ')[:100])
