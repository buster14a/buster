#!/usr/bin/env python3
# survive.py OLDTREE NEWTREE PROFILE: the share of a profile's counts whose whole inline chain is still found in NEWTREE by: the same line offsets
# (what llvm does); offsets mapped by a diff of each function's lines; functions whose code is the same but for comments and blank lines (what a
# checksum of the control flow keeps, at best)
import sys,re,os,glob,difflib
def funcs(t):
    F={}
    for p in glob.glob(t+'/src/buster/**/*.[ch]',recursive=True)+glob.glob(t+'/tools/wavefront/**/*.[ch]',recursive=True):
        if '/tools/' in p[len(t):] and 'wavefront' not in p: continue
        L=open(p,errors='replace').read().split('\n'); i=0
        while i<len(L):
            m=re.match(r'^(?![#/ \t}{])[^;=]*?\b(\w+)\(',L[i])
            if m:
                j=i
                while j<len(L) and not L[j].startswith('{') and not L[j].rstrip().endswith(';') and j<i+40: j+=1
                if j<len(L) and L[j].startswith('{'):
                    k=j
                    while k<len(L) and not L[k].startswith('}'): k+=1
                    F.setdefault(m.group(1),L[i:k+1]); i=k
            i+=1
    return F
A,B=funcs(sys.argv[1]),funcs(sys.argv[2])
M={}
strip=lambda L:[re.sub(r'\s+',' ',re.sub(r'//.*','',x)).strip() for x in L if re.sub(r'//.*','',x).strip()]
def maps(f):
    if f not in M:
        a,b=A.get(f),B.get(f)
        if a is None or b is None: M[f]=(None,None,a==b)
        else:
            d={}
            if a!=b:
                for t in difflib.SequenceMatcher(None,a,b,autojunk=False).get_matching_blocks():
                    for q in range(t.size): d[t.a+q]=t.b+q
            else: d={q:q for q in range(len(a))}
            M[f]=(d,a is not None,strip(a)==strip(b))
    return M[f]
tot=line=diff=code=miss=0; st=[]
for l in open(sys.argv[3]):
    ind=len(l)-len(l.lstrip()); s=l.strip()
    if ind==0: n,_,_=s.rsplit(':',2); st=[(n,)+(maps(n)[0] is not None or n not in A,)*2+(maps(n)[2],)]; miss+=0; continue
    k,_,r=s.partition(': '); off=int(k.split('.')[0]); st=st[:ind]; f,okl,okd,okc=st[-1]; d=maps(f)[0]
    a=okl and (d is None or d.get(off)==off); b=okd and (d is None or off in d)
    if re.match(r'^\d',r): c=int(r.split()[0]); tot+=c; line+=c*a; diff+=c*b; code+=c*okc
    else: g=r.rsplit(':',1)[0]; st.append((g,a,b,okc and maps(g)[2]))
print('%s: same offset %.3f  diffed lines %.3f  unchanged code %.3f'%(os.path.basename(sys.argv[3]),line/tot,diff/tot,code/tot))
