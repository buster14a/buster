import sys,re,os
S='/tmp/claude-0/s/744440734721/scratchpad'
c=sys.argv[1]
r=lambda p:open(p,'rb').read().split(b'\0')[:-1]
U=[x.decode() for x in r(f'{S}/args/{c}.units')]
def block(p):
    t=open(p,'rb').read().decode('latin1')
    t=re.sub(r'/\*.*?\*/',lambda m:' '+'\n'*m.group(0).count('\n'),t,flags=re.S)
    t=re.sub(r'//[^\n]*','',t)
    out=[]; lines=t.split('\n'); i=0; depth=0
    while i<len(lines):
        l=lines[i]
        while l.endswith('\\') and i+1<len(lines): i+=1; l=l[:-1]+lines[i]
        i+=1
        s=l.strip()
        if not s: continue
        if not s.startswith('#'): break
        d=re.sub(r'\s+',' ',re.sub(r'^#\s*','#',s))
        out.append(d)
    return out
seen=set(); tot=0; new=0; prev=(); full_seen=0; nodes_inc=0; new_inc=0; common=0
later=0
from collections import Counter
first=Counter()
for u in U:
    b=block(u); d=os.path.dirname(u)
    key=()
    hits=0
    for l in b:
        q=l.startswith('#include "')
        key=key+((l,d if q else ''),)
        tot+=1
        inc=l.startswith('#include'); nodes_inc+=inc
        if key in seen: hits+=1
        else: seen.add(key); new+=1; new_inc+=inc
    if hits==len(b): full_seen+=1
    t=open(u,'rb').read().decode('latin1')
    allinc=len(re.findall(r'^\s*#\s*include',t,flags=re.M)); later+=allinc-sum(x.startswith('#include') for x in b)
print(c,'units',len(U),'lines',tot,'new nodes',new,'includes',nodes_inc,'new include edges',new_inc,'units whose whole block was seen',full_seen,'includes after the block',later)
