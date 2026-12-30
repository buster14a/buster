#!/usr/bin/env python3
# profkind.py DIR=MSFILE:ARM ...: samples of all cycles (prof.sh) by kind of work, in ms of the row, for one or two builds, as a table. MSFILE is a hold's result that has the arm's
# times. With --fine all of cats.py's groups.
import sys,os,re,collections,statistics as s
W=os.environ.get('WF_SCRATCH','/root/w'); src=open(W+'/tools/cats.py').read(); i=src.index("P=[("); j=src.index("rows=[]"); exec("import re\n"+src[i:j])
BIG={'lexer':'lexer, names','names':'lexer, names','structure':'lexer, names','skip untaken':'preprocessor','#if value':'preprocessor','#define/#undef':'preprocessor','#include, files':'preprocessor','directive lines':'preprocessor','macro use':'preprocessor','file scope':'declarations','bodies':'bodies','encode, object':'code, object','libc':'rest','other':'rest'}
P.insert(0,('headers kept',re.compile(r'^wf_(dm|hdr|hr)_'))); BIG['headers kept']='kept headers'
COL=['kernel','kept headers','lexer, names','preprocessor','declarations','bodies','code, object','rest']; fine='--fine' in sys.argv
O=['raddbg','radbin','lnk','sqlite3','shell','ctest220','lua33','musl1336','ctest220_1','lua33_1','musl1336_4']; D=[]
for a in [x for x in sys.argv[1:] if x[0]!='-']:
    d,_,r=a.partition('='); f,_,arm=r.partition(':'); ms=collections.defaultdict(list)
    for l in open(f):
        p=l.split()
        if len(p)==11 and p[2]==arm: ms[p[0].replace(':','_')].append(float(p[4])/1e6)
    D.append((d,{k:s.median(v) for k,v in ms.items()}))
if not fine: print('| row | '+' | '.join(COL)+' | all |\n|---|'+'---:|'*(len(COL)+1))
for row in O:
    out=[]
    for d,ms in D:
        fn=f'{d}/{row}.txt'
        if not os.path.exists(fn) or row not in ms: continue
        C=collections.Counter()
        for l in open(fn):
            q=re.match(r'([UK]) +([\d.]+)% (\S+)',l)
            if not q: continue
            v=float(q.group(2)); g='kernel' if q.group(1)=='K' else next((n for n,r in P if r.search(q.group(3))),'other')
            if q.group(3).startswith('launcher'): continue
            C[g if fine or g=='kernel' else BIG[g]]+=v
        u=re.search(r'user ([\d.]+)% kernel',open(fn).read()); U=sum(v for g,v in C.items() if g!='kernel')
        for g in C:
            if g!='kernel' and u: C[g]*=float(u.group(1))/U # functions that aren't listed, in proportion
        T=sum(C.values()); out.append({g:v/T*ms[row] for g,v in C.items()}|{'all':ms[row]})
        if fine: print('%-11s %-10s %7.2f ms '%(row,os.path.basename(d),ms[row])+'  '.join('%s %.1f%%'%(g,100*v/T) for g,v in C.most_common(16)))
    if out and not fine: print('| %s | '%row+' | '.join(' to '.join('%.2f'%o.get(g,0) for o in out) for g in COL+['all'])+' |')
