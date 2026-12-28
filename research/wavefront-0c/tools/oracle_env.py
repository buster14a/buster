#!/usr/bin/env python3
# The bound for a header environment that costs only what a unit names. Each unit's own text stays as it is, but its #include lines go;
# in front of it stand, transitively, the header declarations (preprocessed) and macros (as written) that its text names.
#   oracle_env.py CLANG CORPUS ARGDIR OUTDIR
import sys,os,re,subprocess
sys.argv_saved=sys.argv; clang,c,A,out=sys.argv[1:5]
sys.path.insert(0,os.path.dirname(__file__))
from concurrent.futures import ThreadPoolExecutor
r=lambda e:[x.decode() for x in open(f'{A}/{c}.{e}','rb').read().split(b'\0')[:-1]]
fl,un=r('flags'),r('units'); os.makedirs(out,exist_ok=True)
src=open(os.path.dirname(os.path.abspath(__file__))+'/oracle_headers.py').read(); ns={}
i=src.index('T=re.compile'); j=src.index('def one(u)'); k=src.index('def isfn'); l=src.index('with ThreadPoolExecutor')
exec('import re\n'+src[i:j]+src[k:l],ns); T,isfn,defs=ns['T'],ns['isfn'],ns['defs']; W=re.compile(r'[A-Za-z_]\w*')
def one(u):
    t=subprocess.run([clang]+[f for f in fl if f!='-c']+['-E','-dD',u],capture_output=True,text=True,errors='replace').stdout
    own=open(u,errors='surrogateescape').read()
    main=False; pre=False; items=[]; cur=[]; d=0; org=False; mac={}
    for ln in t.split('\n'):
        m=re.match(r'# (\d+) "([^"]*)"',ln)
        if m: main=(m.group(2)==u); pre=m.group(2) in('<built-in>',); continue
        m=re.match(r'#\s*define\s+(\w+)(.*)',ln)
        if m:
            if not pre and not main: mac[m.group(1)]=ln
            elif main: mac.pop(m.group(1),None)
            continue
        m=re.match(r'#\s*undef\s+(\w+)',ln)
        if m: 
            if not main: mac.pop(m.group(1),None)
            continue
        if ln.startswith('#') or not ln.strip(): continue
        if not cur: org=main
        org=org or main
        for w in T.findall(ln):
            cur.append(w)
            if w in ('{','(','['): d+=1
            elif w in ('}',')',']'): d-=1
            if d==0 and (w==';' or (w=='}' and isfn(cur))): items.append((org,cur)); cur=[]; org=main
        if cur: cur.append('\n')
    H=[k for o,k in items if not o]; D=[defs(k) for k in H]; I=[{w for w in k if W.match(w)} for k in H]
    txt=re.sub(r'/\*.*?\*/|//[^\n]*',' ',own,flags=re.S); need=set(W.findall(txt))
    # names that the unit's own items got from macros count too
    for o,k in items:
        if o: need|={w for w in k if W.match(w)}
    M={}; ch=True; ok=[False]*len(H)
    while ch:
        ch=False
        for n,ln in mac.items():
            if n in need and n not in M: M[n]=ln; need|=set(W.findall(ln)); ch=True
        for q in range(len(H)-1,-1,-1):
            if not ok[q] and D[q]&need: ok[q]=True; need|=I[q]; ch=True
    body=re.sub(r'^([ \t]*#[ \t]*include\b[^\n]*)$','',own,flags=re.M)
    p=f'{out}/{os.path.basename(u)}'
    open(p,'w',errors='surrogateescape').write('\n'.join(' '.join(H[q]) for q in range(len(H)) if ok[q])+'\n'+'\n'.join(v for n,v in mac.items() if n in M)+'\n'+body)
    return p,len(H),sum(ok),len(mac),len(M)
with ThreadPoolExecutor(4) as ex: R=list(ex.map(one,un))
os.makedirs(A+'_h',exist_ok=True); n=f'{A}_h/{c}env'
open(n+'.units','wb').write(b''.join(x[0].encode()+b'\0' for x in R)); open(n+'.flags','wb').write(b''.join(x.encode()+b'\0' for x in fl)); open(n+'.cwd','w').write('')
print(c,'units',len(R),'header items',sum(x[1] for x in R),'needed',sum(x[2] for x in R),'header macros',sum(x[3] for x in R),'needed',sum(x[4] for x in R))
