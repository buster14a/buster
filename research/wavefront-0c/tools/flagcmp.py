#!/usr/bin/env python3
# flagcmp.py NEW BASE: the batch corpora with other options (forced includes, macros, standards, include kinds) by both compilers: objects, messages, exit codes.
import sys,os,subprocess,shutil,filecmp
S=os.environ['WF_SCRATCH']; new,base=sys.argv[1:3]; I=S+'/inc'; os.makedirs(I,exist_ok=True)
open(I+'/pre.h','w').write('''#ifndef PRE_H
#define PRE_H
#include <stddef.h>
#define PRE_MAX(a, b) ((a) > (b) ? (a) : (b))
typedef struct Pre { size_t n; struct Pre* next; } Pre;
extern int pre_counter;
static inline int pre_twice(int x) { return PRE_MAX(x, 0) * 2; }
enum { PRE_A = 3, PRE_B };
#endif
''')
V=[['-include',I+'/pre.h'],['-include','stdio.h'],['-include','stdio.h','-include',I+'/pre.h'],['-DNDEBUG','-D_FORTIFY_SOURCE=0'],['-U__GNUC__'],['-std=c99'],['-std=gnu89'],['-std=c11','-D_POSIX_C_SOURCE=200809L'],['-iquote',I],['-isystem',I],['-idirafter',I],['-fPIC'],['-D__STRICT_ANSI__'],['-ansi'],['-funsigned-char'],['-Dinline='],['-Dconst='],['-D__attribute__(x)='],['-Drestrict=']]
def rd(p): return open(p,'rb').read().split(b'\0')[:-1]
bad=n=0
for c in ('ctest220','lua33','musl1336'):
    fl=rd(f'{S}/args/{c}.flags'); un=rd(f'{S}/args/{c}.units')
    for v in V:
        out=[]
        for t,b in (('n',new),('b',base)):
            d=f'/dev/shm/flag.{t}'; shutil.rmtree(d,ignore_errors=True); os.mkdir(d)
            p=subprocess.run([b.encode()]+[x.encode() for x in v]+fl+un,cwd=d,capture_output=True); out.append((d,p.returncode,p.stderr))
        a,b=sorted(os.listdir(out[0][0])),sorted(os.listdir(out[1][0])); D=[f for f in a if f in b and not filecmp.cmp(out[0][0]+'/'+f,out[1][0]+'/'+f,False) and f!='iconv.o']
        same=a==b and out[0][1:]==out[1][1:] and not D; n+=len(a)
        # main orders 256 inputs and more by their includes, so after an error other objects are there and another file's error comes first
        note='' if same else f' objects {len(a)}/{len(b)} exit {out[0][1]}/{out[1][1]} differ {D[:4]} | {out[0][2][:110]!r} | {out[1][2][:110]!r}'
        bad+=not same; print(c,' '.join(v).replace(I,'.'),'exit',out[0][1],'same' if same else 'DIFFERENT'+note)
print(n,'objects;',bad,'cases differ')
