#!/usr/bin/env python3
# branches.py BUILD REGEX N ROW...: from counted batches (run.sh count), and BUILDg with line numbers and the same code: the branches of the functions that match, by mispredictions over the rows: share of each row's cycles, misp in K, executions, rate, line (innermost, and the outermost)
import sys,os,re,bisect,collections,subprocess,json,pickle
sys.dont_write_bytecode=True; W=os.environ['WF0C']; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import spmu
b,rx,n,*rows=sys.argv[1:]; bg=f'{W}/bin/{b}g/buster-cc'; A,N=spmu.syms(bg); pk=f'{W}/out/{b}.branches.pkl'
if not os.path.exists(pk) or os.path.getmtime(pk)<os.path.getmtime(bg):
    D=subprocess.run(['llvm-objdump','-d','--no-show-raw-insn',bg],capture_output=True,text=True).stdout; I=sorted(int(l.split(':')[0],16) for l in D.split('\n') if re.match(r'^ +[0-9a-f]+:',l))
    r=subprocess.run(['llvm-symbolizer','--obj='+bg,'--output-style=JSON'],input='\n'.join(map(hex,I)),capture_output=True,text=True).stdout.strip().split('\n'); L={}
    for a,x in zip(I,r): s=json.loads(x)['Symbol']; L[a]=(os.path.basename(s[-1]['FileName']),s[-1]['Line'],s[0]['FunctionName'],s[0]['Line'],s[0]['FileName'])
    pickle.dump((I,L),open(pk,'wb'))
I,L=pickle.load(open(pk,'rb')); R=re.compile(rx); X=collections.defaultdict(lambda:collections.Counter()); E=collections.defaultdict(lambda:collections.Counter()); T={}
for r in rows:
    t=0
    for l in open(f'{W}/out/{b}.{r}.batch'):
        p=l.split(); a=int(p[0],16); k=int(p[1]); c=int(p[4]); m=int(p[5]); t+=.19*k*c+43*m; f=N[bisect.bisect_right(A,a)-1]
        if not R.search(f): continue
        q=I[min(bisect.bisect_left(I,a)+k-1,len(I)-1)]; key=(f.replace('wf_',''),L[q]); X[key][r]+=m; E[key][r]+=c
    T[r]=t
def src(f,l):
    try: return open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../../src/buster/compiler',f)).read().split('\n')[l-1].strip()[:95]
    except Exception: return ''
print('%-62s %s'%('','  '.join('%-18s'%r for r in rows)))
for k,c in sorted(X.items(),key=lambda x:-sum(43*v/T[r] for r,v in x[1].items()))[:int(n)]:
    f,x=k; g=os.path.basename(x[4]) if len(x)>4 else x[0]
    print('%-26s %-22s %-14s'%(f[:26],x[2].replace('wf_','')[:22],'%d<%d'%(x[3],x[1])),'  '.join('%.2f%% %5.1fK %3d%%'%(100*43*c[r]/T[r],c[r]/1e3,100*c[r]/max(1,E[k][r])) for r in rows),'|',src(g,x[1]))
