#!/usr/bin/env python3
# The bound for header declarations that a unit doesn't use: preprocesses each unit of a corpus with clang, keeps the unit's own
# top-level items and, transitively, the header items that they name, and writes one self-contained file a unit.
#   oracle_headers.py CLANG CORPUS ARGDIR OUTDIR [all]     (all: keep every header item, the control)
import sys,os,re,subprocess
from concurrent.futures import ThreadPoolExecutor
clang,c,A,out=sys.argv[1:5]; keepall=len(sys.argv)>5
r=lambda e:[x.decode() for x in open(f'{A}/{c}.{e}','rb').read().split(b'\0')[:-1]]
fl,un=r('flags'),r('units'); os.makedirs(out,exist_ok=True)
T=re.compile(r'[LuU]8?"(?:\\.|[^"\\\n])*"|[LuU]\'(?:\\.|[^\'\\\n])*\'|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\.?\d(?:[eEpP][+-]|[\w.])*|<<=|>>=|\.\.\.|->|\+\+|--|<<|>>|[<>=!+\-*/%&|^]=|&&|\|\||##|[{}()\[\];,=]|\S')
KW=set('auto break case char const continue default do double else enum extern float for goto if inline int long register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while _Bool _Complex __attribute__ __asm__ asm __extension__ __inline __inline__ __restrict __const __volatile__ __signed__ _Noreturn __typeof__ typeof'.split())
def one(u):
    t=subprocess.run([clang]+[f for f in fl if f!='-c']+['-E',u],capture_output=True,text=True,errors='replace').stdout
    main=False; items=[]; cur=[]; d=0; own=True; org=None; first=None
    for ln in t.split('\n'):
        m=re.match(r'# (\d+) "([^"]*)"',ln)
        if m: main=(m.group(2)==u); continue
        if ln.startswith('#'): 
            if not cur: items.append((main,ln,[],set())) # a pragma stays
            continue
        if not ln.strip(): continue
        if not cur: org=main; first=ln
        org=org or main
        toks=T.findall(ln); seg=0; pos=0; line_out=[]
        for w in toks:
            cur.append(w)
            if w in '{([': d+=1
            elif w in '})]': d-=1
            if d==0 and (w==';' or (w=='}' and isfn(cur))):
                items.append((org,' '.join(cur),cur,None)); cur=[]; org=main
        if cur: cur.append('\n')
    if cur: items.append((True,' '.join(cur),cur,None))
    D=[defs(k) if k else set() for o,t2,k,_ in items]; W=[{w for w in k if re.match(r'[A-Za-z_]',w)} if k else set() for o,t2,k,_ in items]
    ok=[(not k) or o or keepall for o,t2,k,_ in items]; need=set()
    for i,q in enumerate(ok):
        if q: need|=W[i]
    ch=True
    while ch:
        ch=False
        for i in range(len(items)-1,-1,-1):
            if not ok[i] and D[i]&need: ok[i]=True; ch=True; need|=W[i]
    keep=[items[i][1] for i in range(len(items)) if ok[i]][::-1]
    keep.reverse(); p=f'{out}/{os.path.basename(u)}'; open(p,'w').write('\n'.join(keep)+'\n'); return p,len(items),len(keep)
def isfn(cur):
    # a function's body: `) {` at the item's top level with no `=` before it
    d=0; prev=''
    for w in cur:
        if w=='\n': continue
        if w=='{' and d==0: return prev==')' or (prev==';')
        if w=='=' and d==0: return False
        if w in '{([': d+=1
        elif w in '})]': d-=1
        prev=w
    return False
def defs(k):
    k=[w for w in k if w!='\n']; s=set(); a=set(); d=0; n=len(k)
    for i,w in enumerate(k):
        nx=k[i+1] if i+1<n else ''
        if re.match(r'[A-Za-z_]',w) and w not in KW:
            if d==0 and nx in (';','(','[','=',',',':'): s.add(w)
            if d==0 and nx=='__attribute__': a.add(w)
            if i and k[i-1] in('struct','union','enum') and nx in('{','__attribute__'): s.add(w)
            if d==1 and i>=2 and k[i-1]=='*' and k[i-2]=='(' and nx==')': s.add(w)
            if d==1 and k[i-1]=='(' and nx==')' and i+2<n and k[i+2]=='(': s.add(w)
            if k[0]=='enum' or 'enum' in k[:3]:
                if d==1 and nx in(',','}','='): s.add(w)
            if 'enum' in k and d>=1 and nx in(',','}','='): s.add(w)
        if w in '{([': d+=1
        elif w in '})]': d-=1
    fn=False; d=0
    for i,w in enumerate(k):
        if d==0 and w=='(' and i and re.match(r'[A-Za-z_]',k[i-1]) and k[i-1] not in KW: fn=True
        if w in '{([': d+=1
        elif w in '})]': d-=1
    return s if fn else s|a
with ThreadPoolExecutor(4) as ex: R=list(ex.map(one,un))
names=[x[0] for x in R]; assert len(set(names))==len(names)
os.makedirs(A+'_h',exist_ok=True); sfx='all' if keepall else 'need'
open(f'{A}_h/{c}{sfx}.units','wb').write(b''.join(x.encode()+b'\0' for x in names)); open(f'{A}_h/{c}{sfx}.flags','wb').write(b''.join(x.encode()+b'\0' for x in fl)); open(f'{A}_h/{c}{sfx}.cwd','w').write('')
print(c,sfx,'units',len(R),'items',sum(x[1] for x in R),'kept',sum(x[2] for x in R),'bytes',sum(os.path.getsize(x) for x in names))
