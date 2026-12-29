#!/usr/bin/env python3
# stlf.py BUILD CORPUS [N]: the loads of a batch that wait for more than one store (pin/stlf.cpp), by function and line, and the line of the store; needs BUILDg with line numbers and the same code.
# A model, good for finding places and not for their price: against the 9700X it was 0.8 for const_push_value_cold and 1.1 for emit_raw_cold in raddbg, but 8 for
# call_load_args_warm in sqlite3, whose stores have mostly left the queue by then. It doesn't see masked and compressing stores. Ask the counter before building.
# A second build in OTHER=NAME gives the difference by function. WINDOW is how many instructions a store needs to reach the cache
import sys,os,subprocess,collections,bisect,json
sys.dont_write_bytecode=True; W=os.environ['WF0C']; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import spmu
def run(b,c):
    p=f'{W}/bin/{b}/buster-cc'; o=f'/dev/shm/stlf.{b}.{c}'; fl,un,cwd=spmu.args(c); d=o+'.d'; os.makedirs(d,exist_ok=True)
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/pinkit/pin','-t',W+'/pin/obj-intel64/stlf.so','-window',os.environ.get('WINDOW','160'),'-o',o,'--',p]+fl+un+(['-o',d+'/o.o'] if cwd else []),cwd=cwd or d,capture_output=True); assert r.returncode==0,r.stderr[:400]
    A,N=spmu.syms(p); F=collections.Counter(); L=[]
    for l in open(o):
        a,n,w,s=l.split(); a=int(a,16); w=int(w); f=N[bisect.bisect_right(A,a)-1].replace('wf_',''); F[f]+=w; L.append((w,a,int(s,16),f))
    return F,L
b,c=sys.argv[1:3]; top=int(sys.argv[3]) if len(sys.argv)>3 else 30; F,L=run(b,c); print('%s %s: %d loads wait'%(b,c,sum(F.values())))
if os.environ.get('OTHER'):
    G,_=run(os.environ['OTHER'],c); print('%s: %d'%(os.environ['OTHER'],sum(G.values()))); D=sorted(((G[f]-F[f],f) for f in set(F)|set(G)),key=lambda x:-abs(x[0]))[:top]
    print('  '.join('%+d %s'%x for x in D))
else:
    q=sorted({x for w,a,s,f in L for x in (a,s)}); r=subprocess.run(['llvm-symbolizer','--obj=%s/bin/%sg/buster-cc'%(W,b),'--output-style=JSON'],input='\n'.join(hex(x) for x in q),capture_output=True,text=True).stdout.strip().split('\n')
    S={x:json.loads(j)['Symbol'] for x,j in zip(q,r)}; at=lambda x:'%s:%d'%(os.path.basename(S[x][0]['FileName']),S[x][0]['Line']); C=collections.Counter()
    for w,a,s,f in L: C[(f,at(a),at(s))]+=w
    for (f,a,s),w in C.most_common(top): print('%8d  %-34s load %-26s store %s'%(w,f,a,s))
