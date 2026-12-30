#!/usr/bin/env python3
# elidefuzz.py NEW BASE COUNT SEED [JOBS]: initializers of objects, most of them arrays without a size, whose elements have members that take no value (`[0]`, empty structures, unnamed
# bit-fields) among ones that do, with and without braces, with designators and strings, static, in a block and as literals. What clang takes has to compile and have clang's or gcc's bytes;
# for the rest exit code, message and object have to be BASE's, and nothing may hang.
import os,sys,random,re,subprocess,collections,glob,concurrent.futures as cf
W=os.environ['WF0C']; N,B=[f'{W}/bin/{x}/buster-cc' for x in sys.argv[1:3]]; COUNT,SEED=int(sys.argv[3]),int(sys.argv[4]); JOBS=int(sys.argv[5]) if len(sys.argv)>5 else 4
CL=sorted(glob.glob(os.path.expanduser('~/.cache/buster/toolchain/*/llvm-*/bin/clang')))[0]; D='/dev/shm/elidefuzz'; os.makedirs(D+'/diff',exist_ok=True)
S=['int','char','short','long','unsigned char','double']
class T:
    def __init__(s,r): s.r=r; s.defs=[]; s.k=0
    def new(s,d):
        r=s.r; s.k+=1; n=f's{s.k}'; F=[]; M=[]
        for i in range(r.randint(0 if r.random()<.15 else 1,4)):
            k=r.random(); m=f'm{i}'
            if k<.30: F.append(f'{r.choice(S)} {m};'); M.append((m,'v'))
            elif k<.45: t=r.choice(['int','char','long']); F.append(f'{t} {m}[0];'); M.append((m,'z'+t[0]))
            elif k<.55: F.append(f'int : {r.randint(1,9)};')
            elif k<.68: c=r.randint(1,4); t=r.choice(S); F.append(f'{t} {m}[{c}];'); M.append((m,('a',c,t)))
            elif k<.75: F.append(f'char {m}[{r.randint(1,6)}];'); M.append((m,'s'))
            elif d>0: t=s.new(d-1); c=r.choice(['','','[0]','[2]','[1]']); F.append(f'{t[0]} {m}{c};'); M.append((m,('t',t,c)))
            else: F.append(f'int {m} : {r.randint(1,31)};'); M.append((m,'v'))
        s.defs.append(f'{"union" if r.random()<.1 and F else "struct"} {n} {{ {" ".join(F)} }};'); kind=s.defs[-1].split()[0]
        return (f'{kind} {n}',M)
    def val(s): r=s.r; return r.choice([str(r.randrange(100)),str(r.randrange(100)),str(r.randrange(100)),"'a'",'1+2','(3)','K','0'])
    def list(s,M,d=0):
        # the values of an aggregate with the members M, between its braces
        r=s.r; o=[]
        for m,k in M:
            if r.random()<.06: break
            pre=f'.{m} = ' if r.random()<.12 else ''; br=r.random()<.45
            if k=='v': o.append(pre+s.val())
            elif k[0]=='z': 
                q=r.random(); 
                if k=='zc' and q<.3: o.append(pre+'"x"' if q<.2 else pre+'""')
                elif q<.55: o.append(pre+'{ }')
                elif q<.62: o.append(pre+s.val())
                elif q<.7: o.append(pre+'{ '+s.val()+' }')
            elif k=='s': o.append(pre+r.choice(['"ab"','{ "a" }','{ 1, 2 }','"abc"',s.val()]))
            elif k[0]=='a': v=', '.join(s.val() for _ in range(k[1] if r.random()<.8 else r.randint(1,k[1]))); o.append(pre+('{ '+v+' }' if br or pre else v))
            else:
                t,c=k[1],k[2]; n={'':1,'[0]':0,'[2]':2,'[1]':1}[c]; L=[s.list(t[1],d+1) for _ in range(n)]; L=[x for x in L if x or c=='']
                v=', '.join(('{ '+x+' }' if br or not x else x) for x in L); v=v if v else ('{ }' if r.random()<.6 else '')
                if c and br: v='{ '+v+' }'
                if v: o.append(pre+v)
        return ', '.join(o)
def prog(r):
    t=T(r); o=[]; n=0
    for g in range(r.randint(1,3)):
        q=t.new(2); dim=r.choice(['[]','[]','[]','[]','[3]','[2]','','[][2]','[][0]','[][1]']); E=[]
        for _ in range(r.randint(1,4) if dim else 1):
            x=t.list(q[1]); br=r.random()<.45; pre=f'[{r.randrange(3 if dim[1]=="]" else int(dim[1]))}] = ' if dim and r.random()<.08 else ''
            if x or br: E.append(pre+('{ '+x+' }' if br and dim else x))
            elif r.random()<.5: E.append(pre+'{ }')
        v='{ '+', '.join(e for e in E if e)+(',' if r.random()<.1 and E and E[-1] else '')+' }'; k=r.random()
        if k<.7: o.append(f'{q[0]} g{g}{dim} = {v};\nunsigned long n{g} = sizeof(g{g});')
        elif k<.85: o.append(f'void f{g}(void) {{ static {q[0]} l{g}{dim} = {v}; extern void use(void*, unsigned long); use(&l{g}, sizeof(l{g})); }}')
        elif dim: o.append(f'unsigned long n{g} = sizeof(({q[0]}{dim}){v});')
        else: o.append(f'{q[0]} *p{g} = &({q[0]}){v};')
    return 'enum { K = 4 };\n'+'\n'.join(t.defs)+'\n'+'\n'.join(o)+'\n'
def syms(o):
    # the bytes of each object, by name; a zero one has none, and one without a size has one byte in clang
    q=subprocess.run(['readelf','-sW',o],capture_output=True,text=True).stdout; H=subprocess.run(['readelf','-SW',o],capture_output=True,text=True).stdout; d=open(o,'rb').read(); S={}; R={}
    for m in re.finditer(r'\[\s*(\d+)\] (\S+)\s+(\S+)\s+[0-9a-f]+ ([0-9a-f]+) ([0-9a-f]+)',H): S[m[1]]=(m[3],int(m[4],16))
    for l in q.split('\n'):
        p=l.split()
        if len(p)==8 and p[3]=='OBJECT' and p[6] in S:
            t,at=S[p[6]]; z=int(p[2],0); v=int(p[1],16); R[re.sub(r'^f\d+\.|\.\d+$','',p[7])]=(0 if z==1 and (t=='NOBITS' or not d[at+v]) else z,b'' if t=='NOBITS' or not any(d[at+v:at+v+z]) else d[at+v:at+v+z])
    return R
def as_gcc(f,c,n):
    # Clang keeps a value that a later empty list replaces in some places, and not in others. Where gcc has our bytes, clang doesn't count.
    o=f[:-1]+'g.o'; q=subprocess.run(['gcc','-w','-c',f,'-o',o],capture_output=True); g=syms(o) if q.returncode==0 else c
    return any(n.get(x,v)!=v and g.get(x,v)!=n.get(x,v) for x,v in c.items())
def one(i):
    t=prog(random.Random(SEED*1000003+i)); f=f'{D}/{os.getpid()}.c'; open(f,'w').write(t); r=[]
    for b in (N,B,CL):
        o=f[:-1]+'o'; os.path.exists(o) and os.unlink(o)
        try: q=subprocess.run([b,'-w','-c',f,'-o',o],capture_output=True,timeout=5); r.append((q.returncode,q.stderr if b!=CL else b'',open(o,'rb').read() if q.returncode==0 else b'',syms(o) if q.returncode==0 and b!=B else {}))
        except subprocess.TimeoutExpired: r.append(('hang',b'',b'',{}))
    n,b,c=r; k='clang takes it' if c[0]==0 else 'clang refuses it'; bad=None
    if n[0] not in (0,1): bad=('ends with',n[0])
    elif c[0]==0 and n[0]!=0 and b[0]!=0: k+=', and BASE refuses it as well'
    elif c[0]==0 and n[0]!=0: bad=('refused, and clang and BASE take it',b[0],n[1][:110])
    elif c[0]==0 and any(n[3].get(x,v)!=v for x,v in c[3].items()) and as_gcc(f,c[3],n[3]): bad=('other bytes than clang','as BASE' if n[2]==b[2] else 'BASE differs',[x for x,v in c[3].items() if n[3].get(x,v)!=v][:3])
    elif n[:3]!=b[:3]: bad=('other than BASE',n[0],b[0],n[1][:90],b[1][:90])
    if bad: open(f'{D}/diff/{SEED}_{i}.c','w').write(t)
    return i,k+(', both compile' if n[0]==0==c[0] else ''),bad
K=collections.Counter(); X=collections.Counter()
with cf.ProcessPoolExecutor(JOBS) as x:
    for i,k,b in x.map(one,range(COUNT),chunksize=16):
        K[k]+=1
        if b:
            X[b[0]]+=1
            if X[b[0]]<=4: print(i,*b)
print(COUNT,'programs',dict(K),dict(X))
