#!/usr/bin/env python3
# itemfuzz.py NEW SEED COUNT: a header of random declarations, plain and odd ones, and files that use some of its names: a batch of them, in which the header's
# items wait from the second file on, has to give each file's object as it is alone. Only headers that clang takes count. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, random, subprocess, sys
B=os.environ['WF0C']+'/bin/'+sys.argv[1]+'/buster-cc'; T='/dev/shm/itemfuzz.%d'%os.getpid(); os.makedirs(T)
def header(R):
    types=['int','char','unsigned long','long long','double','_Bool','short int','unsigned']; tds=[]; out=[]; use=[]; n=0
    att=lambda: R.choice(['','','','__attribute__((nothrow)) ','__attribute__ ((__nothrow__ , __leaf__)) ','__attribute__((unused)) __attribute__((aligned(8))) ','__attribute__((nonnull (1))) ','__attribute__((visibility("hidden"))) ','__attribute__((used)) ','__extension__ ','__attribute__((deprecated("a ; b"))) '])
    def ty(): return R.choice(types+tds) if R.random()<.8 else R.choice(['const ','volatile '])+R.choice(types+tds)
    def stars(): return R.choice([' ',' ',' *',' **',' *const ',' * const *'])
    def params(): return R.choice(['void','','int','char *s','const char *restrict s, int n','int (*f)(int, char)','struct in%d *p'%n,'int a[3], ...','int a, ...','double x, long y, int z','__typeof__(int) q','int x[sizeof(int)]'])
    for _ in range(R.randrange(3,30)):
        n+=1; v='n%d'%n; k=R.random(); a=att(); e=R.choice(['extern ','extern ','']); 
        if k<.34: out.append(f'{a}{e}{ty()}{stars()}{v} ({params()}) {att().replace("__extension__ ","") if R.random()<.5 else ""};'); use.append(('f',v))
        elif k<.42: out.append(f'{e}{ty()}{stars()}({v}) ({params()});'); use.append(('f',v))
        elif k<.52: out.append(f'{a}extern {ty()}{stars()}{v}{R.choice(["","","[4]"," __asm__(\"other%d\")"%n])};'); use.append(('o',v))
        elif k<.64: out.append(f'typedef {ty()}{stars()}{v}{R.choice(["","","","[3]"])};'); tds.append(v) if '[' not in out[-1] and 'void' not in out[-1] else None; use.append(('t',v))
        elif k<.68: out.append(f'typedef {ty()} (*{v}) ({params()});'); use.append(('t',v))
        elif k<.74: out.append(f'struct {v} {{ {ty()} a; struct {v} *next; }}{R.choice([""," o%d"%n])};'); use.append(('s',v))
        elif k<.78: out.append(f'enum {v} {{ A{n}, B{n} = {n}, C{n} }};'); use.append(('e','B%d'%n))
        elif k<.82: out.append(f'static {R.choice(["inline ","__inline__ "])}{ty()} {v} ({R.choice(["void","int a"])}) {{ return 1; }}'); use.append(('f',v))
        elif k<.86: out.append(f'extern {ty()} {v}, *m{n}, l{n}(int);'); use.append(('o',v))
        elif k<.89: out.append(f'struct in{n}; extern struct in{n} *{v} (struct in{n} *);'); use.append(('f',v))
        elif k<.92: out.append(f'{ty()} {v};'); use.append(('o',v))
        elif k<.95: out.append(f'_Static_assert(sizeof(int) == 4, "x; y");')
        else: out.append(f'extern _Atomic({R.choice(types)}) {v}; extern _Atomic int q{n};'); use.append(('o',v))
    return out,use
def job(s):
    R=random.Random(s); d='%s/%d'%(T,s); os.makedirs(d); H,U=header(R); open(d+'/h.h','w').write('\n'.join(H)+'\n')
    C=['cc']; F=[]
    for i in range(4):
        L=['#include "h.h"']; 
        for j,(k,v) in enumerate(R.sample(U,min(len(U),R.randrange(1,6)))):
            L.append({'f':f'void *u{j}(void) {{ return (void *)&{v}; }}','o':f'void *u{j}(void) {{ return (void *)&{v}; }}','t':f'unsigned long u{j}(void) {{ return sizeof({v}); }}','s':f'unsigned long u{j}(void) {{ struct {v} q; q.next = 0; return sizeof q; }}','e':f'int u{j}(void) {{ return {v}; }}'}[k])
        F.append('f%d.c'%i); open(d+'/'+F[-1],'w').write('\n'.join(L)+'\n')
    ok=all(subprocess.run(['clang','-w','-fsyntax-only',f],cwd=d,capture_output=True).returncode==0 for f in F); r='clang refuses it'
    if ok:
        A=[]
        for f in F: p=subprocess.run([B,'-w','-c',f,'-o','alone.o'],cwd=d,capture_output=True); A.append(open(d+'/alone.o','rb').read() if p.returncode==0 else p.stderr)
        p=subprocess.run([B,'-w','-c']+F,cwd=d,capture_output=True); G=[open(d+'/'+f[:-2]+'.o','rb').read() if os.path.exists(d+'/'+f[:-2]+'.o') else None for f in F]
        r='same' if p.returncode==0 and G==A else 'refused alone' if any(x[:4]!=b'\x7fELF' for x in A) else 'other object'
    if r!='other object' and r!='refused alone':
        for f in os.listdir(d): os.remove(d+'/'+f)
        os.rmdir(d)
    return s,r,len(H)
K=collections.Counter(); X=collections.defaultdict(list); n=0
with cf.ThreadPoolExecutor(4) as p:
    for s,r,h in p.map(job,range(int(sys.argv[2]),int(sys.argv[2])+int(sys.argv[3]))):
        K[r]+=1; n+=h if r=='same' else 0
        if r in('other object','refused alone'): X[r].append(s)
print(dict(K),n,'declarations',{k:v[:5] for k,v in X.items()},T if X else '')
if not X: os.rmdir(T)
