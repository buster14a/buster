#!/usr/bin/env python3
# macall.py PRINTER [MODE] [JOBS] [SHARD/OF]: not random: all short texts over a few macros whose names stand for `,`, `)`, `(`, another macro's name, nothing, or a name that a `##` makes, each as a macro without
# and with a parameter, used twice. PRINTER is a build with hook.py's patch. The tokens have to be clang's (clang -E, read by PRINTER itself). A small expander after Prosser's algorithm says which texts are valid,
# MODE: 2 and 3 atoms, n: plans in plans, p: `##` and `#` in the macro's own text, v: `, ## __VA_ARGS__`.
# so that 60 of them can share one file; a file that differs is taken apart.
import sys,os,itertools,subprocess,re,tempfile,shutil,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; N=sys.argv[1]; MODE=sys.argv[2] if len(sys.argv)>2 else '2'; LEVEL=3 if MODE=='3' else 2; J=int(sys.argv[3]) if len(sys.argv)>3 else 4; SH,OF=map(int,(sys.argv[4] if len(sys.argv)>4 else '0/1').split('/'))
FIX={'A':(None,',') ,'R':(None,')'),'L':(None,'('),'E':(None,''),'X':(['x','...'],'< x >'),'V':(['x','...'],'{ __VA_ARGS__ }'),'C':(['a','b'],'a ## b'),'I':(['x'],'x'),'N':(None,'X'),'W':(['f','x'],'f ( x )'),'XA':(None,'7 A 8'),'XV':(['x','...'],'< __VA_ARGS__ | x >'),
     'D':(['x','...'],''),'Z':(None,'I ( X )'),'S':(['x'],'x x')}
TOK=re.compile(r'\w+|##|\.\.\.|[^\s\w]')
class Bad(Exception): pass
def body(m,macs): return [(t,frozenset()) for t in TOK.findall(macs[m][1])]
def expand(ts,macs,depth=0,budget=None):
    budget=budget if budget is not None else [3000]; out=[]; ts=list(ts)
    while ts:
        budget[0]-=1
        if budget[0]<0: raise Bad('long')
        t,h=ts.pop(0)
        if t not in macs or t in h: out.append((t,h)); continue
        ps=macs[t][0]
        if ps is None: ts=subst(body(t,macs),None,None,h|{t},macs,budget)+ts; continue
        if not ts or ts[0][0]!='(':
            if not ts and depth: out.append((t,h)); continue
            out.append((t,h)); continue
        args=[[]]; d=0; i=1; hs=None
        while True:
            if i>=len(ts): raise Bad('open')
            u,uh=ts[i]
            if u=='(' : d+=1
            if u==')':
                if d==0: hs=uh; break
                d-=1
            if u==',' and d==0 and (len(args)<len(ps) if ps and ps[-1]=='...' else True): args.append([])
            else: args[-1].append((u,uh))
            i+=1
        if len(ps)==0 and args==[[]]: args=[]
        if ps and ps[-1]=='...' and len(args)==len(ps)-1: args.append([])
        if len(args)!=len(ps): raise Bad('args')
        ts=subst(body(t,macs),ps,args,(h&hs)|{t},macs,budget)+ts[i+1:]
    return out
def subst(b,ps,args,hs,macs,budget):
    out=[]; i=0
    idx=lambda t: ps.index(t) if ps and t in ps else (ps.index('...') if ps and t=='__VA_ARGS__' and '...' in ps else -1)
    while i<len(b):
        t=b[i][0]
        if t=='##' and out is not None and i+1<len(b):
            k=idx(b[i+1][0]); right=args[k] if k>=0 else [b[i+1]]
            if not out or out[-1] is None: out=(out[:-1] if out else [])+list(right)
            elif right:
                g=out[-1][0]+right[0][0]
                if not re.fullmatch(r'\w+|##|\.\.\.|\(|\)|,|<|>|\+\+|<<|>>|\|\|',g): raise Bad('paste')
                out[-1]=(g,out[-1][1]&right[0][1]); out+=right[1:]
            if not out: out=[]
            i+=2; continue
        k=idx(t)
        if k>=0:
            if i+1<len(b) and b[i+1][0]=='##': out+= list(args[k]) if args[k] else [None]
            else: out+=expand(args[k],macs,1,budget)
        else: out.append(b[i])
        i+=1
    return [(t,h|hs) for t,h in (x for x in out if x is not None)]
def toks(t): return [(x,frozenset()) for x in TOK.findall(t)]
def valid(defs,use):
    macs=dict(FIX); macs.update({n:(ps,t) for n,ps,t in defs})
    try: expand(toks(use),macs); return True
    except (Bad,RecursionError): return False
F1=['X','N','V','I ( X )','I ( V )','C ( X , )','C ( , V )','C ( X , V )','I ( N )','Z','I','W','D','C ( X , A )','S ( X )','I ( I )']
AT=['1','A','R','L','XA','I ( A )','I ( R )','C ( A , )','C ( X , A )','2 A 3','4 R','X ( 5 A )','( 6 A )','X','E',',']
TAIL=['','( 4 A )','( 5 )','R','( A 5 )','( 4 R','E ( 4 A )','( X ( 1 A ) )','( 1 , 2 A )']
CTX=['%s','I ( %s )','X ( %s )','V ( 1 , %s )','W ( X , %s )','C ( %s , )','X ( %s A )','S ( %s )','D ( %s )','W ( V , 1 A %s )','C ( , %s ) ( 9 A )','X I ( %s )']
def texts():
    args=[(a,) for a in AT]+list(itertools.product(AT,repeat=2))
    if LEVEL>=3: args+=list(itertools.product(['1','A','R','I ( A )','C ( X , A )',',','X','4 R'],repeat=3))
    for f in F1:
        for a in args:
            for t in TAIL:
                yield '%s ( %s ) %s'%(f,' '.join(a),t)
USES=['M','I ( M )','M ( 4 A )','X ( M )','C ( M , )','V ( 1 , M )','W ( X , M )','S ( M ) R','M R','X M ( 1 A )','W ( M , A )']
PUSE=['M ( %s )','I ( M ( %s ) )','M ( %s ) ( 4 A )','X ( M ( %s ) )','W ( X , M ( %s ) )','M ( I ( %s ) )','M ( %s %s )']
PARG=['','A','R','L','X','V','1','XA','I ( A )','I ( R )','C ( X , )','X ( 1 A )','2 A 3','N','I ( X )','S','E','D','C','( A )','M','1 A']
OWN=['p ## q ( %s )','X ## p ( %s )','p ## V ( %s )','p ## q p ( %s )','p ## A ( %s )','I ( p ## q ( %s ) )','I ( p ## q ) ( %s )','X ( p ## q , %s )','p ( # q , %s )','p ( %s , q ## p )','C ( p , q ) ( %s )','I ( p ) ( %s q )','p ( q %s )','V ( p %s q )','p ( %s ) ( q )','D ( p ## q ( %s ) )','W ( p , q %s )','M ( p , q ) %s','p ( %s ) ## q','I ( p ) ( I ( q ) ( %s ) )']
VAO=['X ( p , ## __VA_ARGS__ )','p ( 1 , ## __VA_ARGS__ )','I ( p ( 1 , ## __VA_ARGS__ ) )','V ( p , ## __VA_ARGS__ ) R','p ( A , ## __VA_ARGS__ )','I ( p ) ( 1 , ## __VA_ARGS__ )','W ( p , 1 , ## __VA_ARGS__ )','p , ## __VA_ARGS__ R','X ( # p , ## __VA_ARGS__ )','p ( __VA_ARGS__ )','I ( p ) ( __VA_ARGS__ )','p ## __VA_ARGS__ ( 1 A )','C ( p , ) ( __VA_ARGS__ )','V ( __VA_ARGS__ ) ( p )','V ( 1 , ## __VA_ARGS__ , p )','I ( X ( __VA_ARGS__ ) p','V ( D ( __VA_ARGS__ ) , p , ## __VA_ARGS__ )']
def every():
    if MODE in ('2','3'):
        for core in texts():
            for c in CTX:
                t=c%core
                yield ([('M',None,t)],'M')
                for a in ('A','R','X'): # the parameter in place of each atom of its kind
                    q=' '.join('p' if x==a else x for x in t.split())
                    if q!=t: yield ([('M',['p'],q)],'M ( %s )'%a)
    elif MODE=='n':
        for core in texts():
            for c in CTX:
                for u in USES: yield ([('Q',None,core),('M',None,c%'Q')],u)
            q=' '.join('p' if x in ('A','R') else x for x in core.split())
            if q!=core:
                for c in ('%s','I ( %s )','X ( %s , 1 A )','W ( X , %s )','V ( %s )'): yield ([('Q',['p'],q),('M',['p'],c%'Q ( p )')],'M ( A )'); yield ([('Q',['p'],q),('M',['p'],c%'Q ( p )')],'M ( R )')
    elif MODE=='p':
        ar=AT+['X ( %s )'%a for a in AT]+['%s %s'%(a,b) for a in AT[:9] for b in AT[:9]]
        for o in OWN:
            for a in ar:
                for x in PARG:
                    for y in PARG:
                        for u in ('M ( %s , %s )','I ( M ( %s , %s ) )','M ( %s , %s ) ( 5 A )','W ( X , M ( %s , %s ) )'): yield ([('M',['p','q'],o%a)],u%(x,y))
    elif MODE=='v':
        for o in VAO:
            for c in CTX:
                for x in PARG:
                    for r in ['']+[', '+a for a in PARG]+[', %s , %s'%(a,b) for a in PARG[:12] for b in PARG[:12]]:
                        yield ([('M',['p','...'],c%o)],'M ( %s %s )'%(x,r)); yield ([('M',['p','...'],c%o)],'I ( M ( %s %s ) ) ( 5 )'%(x,r))
def programs():
    n=0
    for defs,use in every():
        n+=1
        if n%OF==SH and valid(defs,use): yield (defs,use)
HEAD=''.join('#define %s%s %s\n'%(k,'' if v[0] is None else '('+','.join(v[0])+')',v[1]) for k,v in FIX.items())
def src(ps): return HEAD+''.join(''.join('#define %s%s %s\n'%(n,'' if q is None else '('+','.join(q)+')',t) for n,q,t in defs)+'q%d %s ; %s ;\n'%(i,use,use)+''.join('#undef %s\n'%n for n,_,_ in defs) for i,(defs,use) in enumerate(ps))
def dump(d,f): p=subprocess.run([N,'-w','-c',f],cwd=d,capture_output=True); return p.returncode,re.sub(rb'@\d+',b'',p.stdout).split()
def check(d,ps):
    open(d+'/a.c','w').write(src(ps)); e=subprocess.run(['clang','-E','-P','-w','a.c'],cwd=d,capture_output=True)
    if e.returncode: return None
    open(d+'/e.c','wb').write(e.stdout); x,y=dump(d,'e.c'),dump(d,'a.c'); return x==y,x,y
def gcc_agrees(d,ours):
    e=subprocess.run(['gcc','-E','-P','-w','a.c'],cwd=d,capture_output=True)
    if e.returncode or ours[0]: return bool(e.returncode) and bool(ours[0])
    open(d+'/g.c','wb').write(e.stdout); return dump(d,'g.c')==ours
def batch(ps):
    d=tempfile.mkdtemp(dir='/dev/shm'); r=check(d,ps); good=bad=ref=clang=0; out=[]
    if r and r[0]: good=len(ps)
    else:
        for p in ps:
            q=check(d,[p])
            if q is None: ref+=1
            elif not q[0] and gcc_agrees(d,q[2]): clang+=1
            elif q[0]: good+=1
            else: bad+=1; out.append((p,q[1][0],b' '.join(q[1][1])[:120].decode(errors='replace'),q[2][0],b' '.join(q[2][1])[:120].decode(errors='replace')))
    shutil.rmtree(d); return good,bad,ref,clang,out
def groups(it,n):
    while True:
        g=list(itertools.islice(it,n))
        if not g: return
        yield g
G=B=R=K=0; shown=0
with cf.ProcessPoolExecutor(J) as ex:
    pend=set(); it=groups(programs(),60); end=False
    while pend or not end:
        while not end and len(pend)<4*J:
            g=next(it,None)
            if g is None: end=True
            else: pend.add(ex.submit(batch,g))
        done,pend=cf.wait(pend,return_when=cf.FIRST_COMPLETED)
        for f in done:
            g,b,r,k,o=f.result(); G+=g; B+=b; R+=r; K+=k
            for x in o:
                shown+=1
                if shown<=12: print('WRONG ',' | '.join('#define %s%s %s'%(n,'' if q is None else '('+','.join(q)+')',t) for n,q,t in x[0][0]),'|',x[0][1],'\n   clang %s %s\n   new   %s %s'%x[1:],flush=True)
print('right',G,'wrong',B,'refused by clang',R,'gcc agrees with us and not with clang',K)
