#!/usr/bin/env python3
# holds.py RESULTS_DIR HOLDS_TXT: a table for each timing hold: the arms' speedups over the first arm, row by row, with the geometric mean
import sys,re,os,collections,statistics as st,math
D,H=sys.argv[1:3]; A={}; cur=None
for l in open(H):
    m=re.match(r'## runs/(\w+)\.sh',l)
    if m: cur=m.group(1); continue
    m=re.search(r'cold \.\./args (\d+) \d+ \d+ (\S+) (.*?) > \.\./res/(\w+)\.txt',l)
    if m: A[m.group(4)]=(m.group(1),[x.split('=') for x in m.group(3).split()])
def load(f):
    R=collections.defaultdict(lambda:collections.defaultdict(dict))
    for l in open(f):
        p=l.split()
        if len(p)>=11: R[p[0]][p[2]][p[1]]=float(p[4])
    return R
W=dict(x.split('\t') for x in open(os.path.join(D,'..','builds.tsv')).read().strip().split('\n')) if os.path.exists(os.path.join(D,'..','builds.tsv')) else {}
for h in sorted(A,key=lambda x:(re.sub(r'\d','',x),int(re.sub(r'\D','',x) or 0))):
    f=os.path.join(D,h+'.txt')
    if not os.path.exists(f): continue
    R=load(f); arms=[a[0] for a in A[h][1]]; names={a[0]:a[1].split('/')[-1] for a in A[h][1]}; base=arms[0]
    print('\n### `%s`\n'%h); print(' '.join('**%s** = `%s`%s;'%(a,names[a],' ('+W[names[a]]+')' if names[a] in W else '') for a in arms)[:-1]+'.\n')
    print('| row | %s ms |'%base+' | '.join(arms[1:])+' | rounds |'); print('|---|---:|'+'---:|'*len(arms[1:])+'---:|')
    G=collections.defaultdict(list)
    for r,V in R.items():
        if base not in V: continue
        c=[]
        for a in arms[1:]:
            k=[x for x in V[base] if x in V.get(a,{})]
            if not k: c.append('-'); continue
            q=st.median(V[base][x]/V[a][x] for x in k); G[a].append(q); c.append('%.3f'%q)
        print('| %s | %.3f | %s | %d |'%(r,st.median(V[base].values())/1e6,' | '.join(c),len(V[base])))
    print('| geometric mean | | '+' | '.join('%.3f'%math.exp(sum(map(math.log,G[a]))/len(G[a])) if G[a] else '-' for a in arms[1:])+' | |')
