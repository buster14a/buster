#!/usr/bin/env python3
# An upper bound for skipping functions that nothing uses: copies the RAD tree and its system headers and blanks (with spaces, so
# that every byte is still read) the body of each top-level function definition whose name no object defines.
#   oracle_bodies.py SRC_TREE HDR_TREE OUT OBJECT...
import os,sys,re,subprocess
src,hdr,out=sys.argv[1:4]; used=set()
for o in sys.argv[4:]:
    for l in subprocess.run(['nm',o],capture_output=True,text=True).stdout.split('\n'):
        p=l.split()
        if len(p)>=2 and p[-2] in 'tTwW': used.add(p[-1].split('.')[0])
tok=re.compile(rb'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|^[ \t]*#(?:\\\r?\n|/\*.*?\*/|[^\n])*|[A-Za-z_]\w*|[{}();=]|\s+|.',re.S|re.M)
stat=[0,0,0,0]
def blank(t):
    r=bytearray(t); depth=0; par=0; last=b''; name=None; prev=b''; cand=None; start=None; dirs=False; item0=True; eq=False; heads=set()
    for m in tok.finditer(t):
        w=m.group(); c=w[:1]
        if w.startswith(b'//') or w.startswith(b'/*') or w.isspace(): continue
        if w.lstrip().startswith(b'#') and depth>0: dirs=True; continue
        if w.lstrip().startswith(b'#'): continue
        if depth==0:
            if c.isalpha() or c==b'_': heads.add(w.decode())
            if c==b'(' : 
                if par==0 and cand is None and re.match(rb'[A-Za-z_]\w*$',prev) and prev not in (b'__attribute__',b'__declspec',b'__asm__'): cand=prev
                par+=1
            elif c==b')': par-=1
            elif c==b'=' and par==0: eq=True
            elif c==b';' and par==0: cand=None; eq=False; heads=set()
            elif c==b'{':
                depth=1; start=m.end(); dirs=False; isfn=(prev==b')' and par==0 and not eq and cand is not None)
        else:
            if c==b'{': depth+=1
            elif c==b'}':
                depth-=1
                if depth==0:
                    if isfn:
                        stat[0]+=1
                        n=cand.decode()
                        if not (heads & used) and not cand.isupper() and not dirs:
                            stat[1]+=1; stat[2]+=m.start()-start
                            for i in range(start,m.start()):
                                if r[i] not in (10,13): r[i]=32
                        elif not (heads & used): stat[3]+=1
                    cand=None; eq=False if isfn else eq
                    if isfn: heads=set()
        prev=w
    return bytes(r) if depth==0 and par==0 else t
def walk(a,b):
    for d,ds,fs in os.walk(a):
        o=b+d[len(a):]; os.makedirs(o,exist_ok=True)
        for f in fs:
            p=d+'/'+f; t=open(p,'rb').read()
            if f.endswith(('.c','.h')): t=blank(t)
            open(o+'/'+f,'wb').write(t)
walk(src,out+'/rad'); walk(hdr,out+'/hdr'); print('functions',stat[0],'blanked',stat[1],'bytes',stat[2],'dead with directives',stat[3])
