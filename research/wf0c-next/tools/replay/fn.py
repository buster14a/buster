#!/usr/bin/env python3
# fn.py BUILD [TOP] [REGEX]: functions by modelled cycles (0.235, 29.4, 10.5) over the five units: share of each, sum of shares; instructions, mispredictions, L1I misses
import sys,os,re; W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu
b=sys.argv[1]; top=int(sys.argv[2]) if len(sys.argv)>2 else 60; rx=re.compile(sys.argv[3]) if len(sys.argv)>3 else None
R=['sqlite3','shell','raddbg','radbin','lnk']; cy=lambda v:0.235*v[0]+29.4*v[4]+10.5*v[5]; D={}
for r in R: D[r]=spmu.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{r}.batch')
S={}
for r in R:
    f,t=D[r]
    for n,v in f.items(): S.setdefault(n,{})[r]=100*cy(v)/cy(t)
O=sorted((n for n in S if not rx or rx.search(n)),key=lambda n:-sum(S[n].values()))[:top]
print('%-34s'%'share %'+''.join('%8s'%r for r in R)+'   | sqlite3 ins K  misp K l1i K | lnk ins K misp K l1i K')
for n in O:
    q=lambda r:D[r][0].get(n,[0]*8); a,l=q('sqlite3'),q('lnk')
    print('%-34s'%n.replace('wf_','')[:34]+''.join('%8.2f'%S[n].get(r,0) for r in R)+'   | %8.0f %6.1f %6.1f | %8.0f %6.1f %6.1f'%(a[0]/1e3,a[4]/1e3,a[5]/1e3,l[0]/1e3,l[4]/1e3,l[5]/1e3))
print('%-34s'%'sum of these'+''.join('%8.2f'%sum(S[n].get(r,0) for n in O) for r in R))
