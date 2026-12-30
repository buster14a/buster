#!/usr/bin/env python3
# latetags.py NEW BASE SEED COUNT [JOBS]: tags that a header's waiting bodies, prototypes and kept functions mention before or after the file declares them, as another kind, in lists, and in functions that are
# read late. Exit codes, first messages and objects of NEW against BASE; clang where they differ.
import sys,os,random,subprocess,concurrent.futures as cf,tempfile,shutil
N,B=sys.argv[1:3]; S=int(sys.argv[3]); C=int(sys.argv[4]); J=int(sys.argv[5]) if len(sys.argv)>5 else 4
T=['A','B','D','E','F','G']
KIND={}; DONE={}
def tag(r):
    t=r.choice(T); k=KIND.setdefault((id(r),t),r.choice(['struct ']*3+['union ']))
    return (k if r.random()<.998 else r.choice(['struct ','union ']))+t
def member(r,i,own=False):
    t=tag(r); k=r.randrange(12)
    if k==0: return f'{t} *m{i};'
    if k==1: return f'int (*m{i})({t} *a, {tag(r)} *);'
    if k==2: return f'struct {{ {tag(r)} *x; int y; }} m{i};'
    if k==3: return f'{t} *m{i}[{r.randint(1,3)}];'
    if k==4: return f'union {{ {tag(r)} *x; {tag(r)} **z; }} m{i};'
    if k==5: return f'{t} *(*m{i})(void);'
    if k==6: return f'int m{i};'
    if k==7: return f'int (*m{i})(int (*)({t} *));'
    if k==8: return f'char m{i}[sizeof({t} *)];'
    if k==9: return f'const {t} *const m{i};'
    if k==10: return f'enum {{ K{i}_{r.randrange(10**6)} }} m{i};' if r.random()<.4 else f'long m{i};'
    return f'{t} m{i};' if r.random()<.06 else f'short m{i};'
def decl(r,n,hdr):
    k=r.randrange(17); t=tag(r); body=lambda: ' '.join(member(r,i) for i in range(r.randint(1,5)))
    if k<4:
        done=DONE.setdefault(id(r),set())
        if t in done and r.random()<.98: return f'{t} *o{n%7}_{n};'
        done.add(t); return f'{t} {{ {body()} }};'
    if k==4:
        done=DONE.setdefault(id(r),set())
        if t in done and r.random()<.98: return f'typedef {t} N{n};'
        done.add(t); return f'typedef {t} {{ {body()} }} N{n};'
    if k==5: return f'typedef struct {{ {body()} }} N{n};'
    if k==6: return f'{t};'
    if k==7: return f'typedef {t} N{n};'
    if k==8: return f'int p{n%9 if r.random()<.1 else n+9}({t} *a, {tag(r)} *b);'
    if k==9: return f'int p{n%9 if r.random()<.1 else n+9}({t} *);'
    if k==10: return f'extern {t} *o{n+9};'
    if k==11: return f'static inline int f{n}({t} *a) {{ {tag(r)} *q = 0; return a != (void *)q; }}'
    if k==12: return f'static inline int f{n}(void) {{ {tag(r)} {{ {body()} }}; {t} *q = 0; return q == 0 && sizeof({t} *) > 1; }}'
    if k==13: return f'extern int q{n}(int (*)({t} *), {tag(r)} *);'
    if k==14: return f'enum {r.choice(T)} {{ L{n} }};' if r.random()<.2 else f'{t} *o{n+9};'
    if k==15: return f'static inline unsigned long g{n}(void) {{ {t} *p = 0; return sizeof({"*" if r.random()<.15 else ""}p); }}'
    return f'int u{n}({t} *a) {{ return a{"->m0" if r.random()<.15 else ""} != 0; }}' if not hdr else f'typedef int (*N{n})({t} *);'
def unit(r):
    n=[0]; 
    def many(c,h):
        o=[]
        for _ in range(c): n[0]+=1; o.append(decl(r,n[0],h))
        return '\n'.join(o)+'\n'
    h=many(r.randint(2,9),True); h2=many(r.randint(0,5),True)
    calls=''.join(f'int w{i}(void) {{ return f{i}(0); }}\n' for i in range(1,n[0]+1) if f'int f{i}(struct' in h+h2 or f'int f{i}(union' in h+h2)
    calls+=''.join(f'int w{i}(void) {{ return f{i}(); }}\n' for i in range(1,n[0]+1) if f'int f{i}(void)' in h+h2)
    calls+=''.join(f'unsigned long x{i}(void) {{ return g{i}(); }}\n' for i in range(1,n[0]+1) if f' g{i}(void)' in h+h2)
    c='#include "h1.h"\n'+many(r.randint(0,4),False)+'#include "h2.h"\n'+many(r.randint(1,6),False)+(calls if r.random()<.7 else '')
    return h,h2,c
def run(exe,d,o,extra=[]):
    p=subprocess.run([exe,'-w','-c','t.c','-o',o]+extra,cwd=d,capture_output=True,text=True); e=[l for l in p.stderr.split('\n') if 'error' in l]
    return p.returncode,(e[0] if e else ''),(open(f'{d}/{o}','rb').read() if p.returncode==0 and os.path.exists(f'{d}/{o}') else b'')
def one(k):
    (KIND.clear(),DONE.clear()) if len(KIND)>5000 else None
    r=random.Random(S*1000003+k); d=tempfile.mkdtemp(dir='/dev/shm'); h,h2,c=unit(r)
    for a,b in (('h1.h',h),('h2.h',h2),('t.c',c)): open(f'{d}/{a}','w').write(b)
    a=run(N,d,'n.o'); b=run(B,d,'b.o'); res=None
    if a!=b:
        q=subprocess.run(['clang','-w','-fsyntax-only','t.c'],cwd=d,capture_output=True,text=True)
        res=(k,a[:2],b[:2],'clang',q.returncode,[l for l in q.stderr.split('\n') if 'error' in l][:1],a[2]!=b[2],h,h2,c)
    shutil.rmtree(d); return res,a[0]
bad=ok=0
with cf.ThreadPoolExecutor(J) as ex:
    for res,rc in ex.map(one,range(C)):
        ok+=rc==0
        if res:
            bad+=1
            if bad<=4: print(*res[:7],sep='\n  '); print('--- h1.h\n'+res[7]+'--- h2.h\n'+res[8]+'--- t.c\n'+res[9])
print(C,'programs',ok,'compile',bad,'differ')
