#!/usr/bin/env python3
# final_table.py RESULTS... : the pull request's table from holds with the arms A, B, M (main) and H (head): medians of the rounds' ratios to A, the 90% interval of the head's, the head
# over main, and the geometric means. Then the sentence for each row's distance from 1.5.
import sys,collections,math,statistics as s,random
R=collections.OrderedDict()
for n,f in enumerate(sys.argv[1:]):
    for l in open(f):
        p=l.split()
        if len(p)==11: R.setdefault(p[0],{}).setdefault((n,int(p[1])),{})[p[2]]=[float(x) for x in p[4:]]
NAME={'ctest220':'c-testsuite, 220 files, one process','lua33':'Lua, 33 files, one process','musl1336':'musl, 1,336 files, one process','sqlite3':'sqlite3.c','shell':'shell.c','raddbg':'raddbg_main.c','radbin':'radbin_main.c','lnk':'lnk.c','ctest220:1':'c-testsuite, one process a file','lua33:1':'Lua, one process a file','musl1336:4':'musl, one process a file (each fourth)'}
O=['raddbg','radbin','lnk','sqlite3','shell','ctest220','lua33','musl1336','ctest220:1','lua33:1','musl1336:4']; random.seed(1)
def med(row,a,b,i=0): q=[math.log(r[a][i]/r[b][i]) for r in R[row].values() if a in r and b in r]; return s.median(q),q
G=collections.defaultdict(list); print('| row | A, ms | B | main | this branch | 90% interval | over main |\n|---|---:|---:|---:|---:|---:|---:|'); D=[]
for row in O:
    if row not in R: continue
    a=s.median(r['A'][0] for r in R[row].values() if 'A' in r)/1e6; v={}
    for x in 'BMH':
        if any(x in r for r in R[row].values()): m,q=med(row,'A',x); v[x]=m; G[x].append(m); Q=q if x=='H' else None
    b=sorted(s.median(random.choices(Q,k=len(Q))) for _ in range(1000)); hm=med(row,'M','H')[0]; G['HM'].append(hm)
    f=lambda x:'%.3f'%math.exp(v[x]) if x in v else ''
    print('| %s | %.2f | %s | %s | **%s** | %.3f to %.3f | %.3f |'%(NAME[row],a,f('B'),f('M'),f('H'),math.exp(b[50]),math.exp(b[949]),math.exp(hm))); D.append((NAME[row],math.exp(v['H']),len(Q)))
g=lambda x:'%.3f'%math.exp(sum(G[x])/len(G[x])) if G[x] else ''
print('| geometric mean | | %s | %s | **%s** | | %s |'%(g('B'),g('M'),g('H'),g('HM')))
print('\nrounds:',sorted({n for _,_,n in D})); ok=[n for n,x,_ in D if x>=1.5]; lo=[n for n,x,_ in D if x<1.25]
print(len(ok),'of',len(D),'rows at 1.5 or more:',', '.join(ok)); print('below 1.25:',', '.join('%s (%.3f)'%(n,x) for n,x,_ in D if x<1.25)); print('between:',', '.join('%s (%.3f)'%(n,x) for n,x,_ in D if 1.25<=x<1.5))
