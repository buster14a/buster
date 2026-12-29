#!/usr/bin/env python3
# real.py PROFDIR BUILD ROW=OUT...: each function's share of the user cycles as sampled on the 9700X against the model's (0.19 an instruction, 43 a mispredict)
import sys,os,re,importlib.util,collections
W=os.environ['WF_SCRATCH']
src=open(W+'/tools/cats.py').read().split('rows=[]')[0]; g={}; a=sys.argv; sys.argv=['x']; exec(src,g); sys.argv=a; P=g['P']; m=g['m']; cyc=g['cyc']
d,b=a[1:3]; CR=collections.defaultdict(dict)
for x in a[3:]:
    r,_,o=x.partition('='); f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{o}'); T=cyc(t)
    U={}
    for l in open(f'{d}/{r}.txt'):
        q=re.match(r'U +([\d.]+)% (\S+)',l)
        if q: U[q.group(2)]=U.get(q.group(2),0)+float(q.group(1))
    u=float(re.search(r'user ([\d.]+)%',open(f'{d}/{r}.txt').read()).group(1)); D=[]
    for k in U:
        real=100*U[k]/u; mod=100*cyc(f.get(k,[0]*8))/T; D.append((real-mod,k,real,mod))
    print('==',r,'listed %.0f%% of the user cycles'%(100*sum(U.values())/u))
    D.sort(key=lambda z:-abs(z[0])); print('  '+', '.join('%s %.1f/%.1f'%(k.replace('wf_',''),q,z) for _,k,q,z in D[:26]))
    C=collections.Counter(); N=collections.Counter()
    for k in U: n=next((n for n,q in P if q.search(k)),'other'); C[n]+=100*U[k]/u; N[n]+=100*cyc(f.get(k,[0]*8))/T
    CR[r]=(C,N)
names=[n for n,_ in P]+['other']; print('\nshare of user cycles, real/model over the listed functions'); print('%-16s'%'',' '.join('%11s'%r for r in CR))
for n in names: print('%-16s'%n,' '.join('%5.1f/%5.1f'%(CR[r][0][n],CR[r][1][n]) for r in CR))
