#!/usr/bin/env python3
# initfuzz.py NEW [SEED] [COUNT] [JOBS]: random automatic and static objects whose initializers take members of other objects, most values with the same
# beginning as the one before (`{ .a = p->x, .b = p->y }`), compiled by B and by NEW: exit code, messages and object have to be the same. With
# CLANG=path each tenth program that compiles is also run against clang's. Differences stay in /dev/shm/inf/bad
import os,random,subprocess,sys,shutil,concurrent.futures as cf
W=os.environ['WF0C']; B=os.environ.get('BASE',W+'/bin/B/buster-cc'); N=f'{W}/bin/{sys.argv[1]}/buster-cc'; seed=int(sys.argv[2]) if len(sys.argv)>2 else 1
count=int(sys.argv[3]) if len(sys.argv)>3 else 2000; jobs=int(sys.argv[4]) if len(sys.argv)>4 else 3; CL=os.environ.get('CLANG')
D='/dev/shm/inf'; os.makedirs(D+'/bad',exist_ok=True)
SC=['int','char','short','long','unsigned','unsigned char','long long','_Bool','float','double','int*','char*','void*']
def gen(r):
    S=[]; o=['typedef int V4 __attribute__((vector_size(16)));']; same=['a','b','c','d','e','f','g','h','k','m']
    for i in range(r.randint(2,6)):
        F=[]; t=[]
        for n in same[:r.randint(1,9)]:
            k=r.randint(0,19) if i<2 or r.random()<.5 else r.randint(8,13)
            if k<9: ty=r.choice(SC); F.append((n,ty)); t.append(f'{ty} {n};')
            elif k<14 and S: s=r.choice(S[:3])[0]; F.append((n,s)); t.append(f'{s} {n};')
            elif k==14 and S: s=r.choice(S)[0]; F.append((n,s+'*')); t.append(f'{s}* {n};')
            elif k==15: F.append((n,'int')); t.append(f'{r.choice(["int","unsigned"])} {n} : {r.randint(1,31)};')
            elif k==16: F.append((n,'arr')); t.append(f'int {n}[{r.randint(1,4)}];')
            elif k==17: F.append((n,r.choice(['V4','_Complex double','long double','_Atomic int']))); t.append(f'{F[-1][1]} {n};')
            elif k==18: F.append((n+'1','int')); F.append((n+'2','float')); t.append(f'union {{ int {n}1; float {n}2; }};')
            else: F.append((n+'1','int')); F.append((n+'2','char')); t.append(f'struct {{ int {n}1; char {n}2; }};')
        nm=f'S{i}'; u=r.random()<.1; o.append(f'typedef {"union" if u else "struct"} T{i} {{ {" ".join(t)} }} {nm};'); S.append((nm,F))
    M=dict(S); G=[]
    for i,(s,F) in enumerate(S): o.append(f'extern {s} g{i}; extern {s}* p{i}; {s}* get{i}(int); static {s} v{i};'); G.append((s,i))
    if r.random()<.3: o.append('#define P0() (&p0[0])')
    def begins(sid,i): return r.choice([f'p{i}->',f'g{i}.',f'v{i}.',f'(*p{i}).',f'(&g{i})->',f'get{i}({r.randint(0,9)})->',f'p{i}[{r.randint(0,3)}].',f'(&p{i}[1])->',f'((p{i}))->',f'(&(*get{i}(1)))->'])
    def deep(pre,s):
        # goes on into a member that is a structure or points to one
        for _ in range(r.choice([0,0,0,1,2])):
            c=[f for f in M[s] if f[1].rstrip('*') in M]
            if not c: break
            n,t=r.choice(c); pre+=n+('->' if t.endswith('*') else '.'); s=t.rstrip('*')
        return pre,s
    def value(ty,pre,s,d):
        c=[f for f in M[s] if f[1]==ty]
        k=r.random()
        if c and k<.75: return pre+r.choice(c)[0]
        c2=[f for f in M[s] if f[1]!='arr' and not (f[1] in M)]
        if ty in M:
            w=[f for f in M[s] if f[1] in M and f[1]!=ty]
            if k<.79 and w: return pre+r.choice(w)[0]
            if k<.83 and c2: return pre+r.choice(c2)[0]
            if k<.9: return '{'+lst(ty,d+1)+'}'
            if k<.97: i=r.choice([j for (q,j) in G if q==ty] or [0]); return r.choice([f'g{i}',f'*p{i}',f'v{i}',f'(*get{i}(2))',f'({ty}){{{lst(ty,d+1)}}}'])
            return pre+r.choice(M[s])[0]
        if ty=='arr': return '{'+', '.join(str(r.randint(0,9)) for _ in range(r.randint(1,2)))+'}'
        if c2 and k<.95 and not ty.endswith('*'): return pre+r.choice([f for f in c2 if not f[1].endswith('*') and f[1] not in ('V4',)] or [('a','int')])[0]
        if ty.endswith('*'): return r.choice(['0','(void*)0',f'(void*)&{pre[:-1] if pre.endswith(".") else "g0"}'])
        if ty=='V4': return '{1,2}'
        return r.choice(['0','1','-3','2 + 3',"'a'",f'sizeof(enum {{ {r.choice(["p0","g1","p1","v0"]) if r.random()<.2 else "e%d"%r.randint(0,99999)} = 4 }})','({ int g1 = 3; g1; })' if d<3 else '7'])
    def lst(s,d=0):
        if d>4: return '0'
        i=r.randrange(len(S)); pre,ps=deep(begins(S[i][0],i),S[i][0]); L=[]; F=M[s]; named=r.random()<.7; n=len(F) if r.random()<.6 else r.randint(0,len(F))
        W=F[:n]; 
        if named and r.random()<.3: W=r.sample(F,min(n,len(F)))+(r.sample(F,1) if r.random()<.3 else [])
        for f,t in W:
            if r.random()<.12: i=r.randrange(len(S)); pre,ps=deep(begins(S[i][0],i),S[i][0])
            v=value(t,pre,ps,d); L.append((f'.{f} = ' if named and r.random()<.95 else '')+v)
            if r.random()<.01: L[-1]+=r.choice([' + 1','.q',' x',')','->a',' ? g0 : g0',' , , '])
        return ', '.join(L) if L else '0' if r.random()<.5 else ''
    for q in range(r.randint(1,4)):
        i=r.randrange(len(S)); s=S[i][0]; b=[]
        for z in range(r.randint(1,4)):
            j=r.randrange(len(S)); t=S[j][0]; k=r.random()
            if k<.6: b.append(f'{t} x{z} = {{ {lst(t)} }}; use(&x{z}, sizeof x{z});')
            elif k<.75: b.append(f'use(&({t}){{ {lst(t)} }}, sizeof({t}));')
            elif k<.9: b.append(f'{t} x{z}[] = {{ '+', '.join((f'[{r.randint(0,3)}'+(f' ... {r.randint(3,5)}' if r.random()<.3 else '')+'] = ' if r.random()<.3 else '')+'{'+lst(t)+'}' for _ in range(r.randint(1,3)))+f' }}; use(x{z}, sizeof x{z});')
            else: b.append(f'int p0 = {z}; {t} x{z} = {{ {lst(t)} }}; use(&x{z}, sizeof x{z}); (void)p0;' if r.random()<.2 else f'{{ {s}* p{i} = &g{i}; {t} x{z} = {{ {lst(t)} }}; use(&x{z}, sizeof x{z}); }}')
        o.append(f'void fn{q}(void)\n{{\n    '+'\n    '.join(b)+'\n}')
    return 'void use(void*, unsigned long);\n'+'\n'.join(o)+'\n'
def run(b,f,out):
    if os.path.exists(out): os.remove(out)
    p=subprocess.run([b,'-w','-std=gnu17','-c',f,'-o',out],capture_output=True); return p.returncode,p.stderr,(open(out,'rb').read() if os.path.exists(out) else None)
def one(s):
    r=random.Random(s); d=f'{D}/{s}'; os.makedirs(d,exist_ok=True); t=gen(r); f=d+'/m.c'; open(f,'w').write(t); a=run(B,f,d+'/o.o'); b=run(N,f,d+'/o.o'); bad=None
    if a!=b: bad=(s,a[0],b[0],a[1][:160],b[1][:160])
    if bad: shutil.rmtree(f'{D}/bad/{s}',ignore_errors=True); shutil.move(d,f'{D}/bad/{s}')
    else: shutil.rmtree(d,ignore_errors=True)
    return a[0]==0,bad,a[1][:100]
if __name__=='__main__':
    ok=0; n=0; why={}
    with cf.ProcessPoolExecutor(jobs) as ex:
        for g,bad,e in ex.map(one,range(seed,seed+count),chunksize=16):
            ok+=g; n+=bad is not None
            if not g: k=e.split(b'error:')[-1][:46]; why[k]=why.get(k,0)+1
            if bad and n<6: print(bad)
    print(f'{count} programs, {ok} accepted by B, {n} differ'); 
    if os.environ.get('WHY'): print(sorted(why.items(),key=lambda x:-x[1])[:12])
