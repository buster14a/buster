#!/usr/bin/env python3
# items.py ROW...: file-scope items of a unit by where they come from (system header, own header or .c include, main file) and kind, their tokens,
# and how many of each are named anywhere later in the unit (clang -E with line markers)
import subprocess,re,collections,os,sys
W=os.environ['WF_SCRATCH']
def rd(c,e): return open(f'{W}/args/{c}.{e}','rb').read()
TK=re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\.?\d(?:[eEpP][+-]|[\w.])*|\S')
for a in sys.argv[1:]:
    c,_,k=a.partition(':'); fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd(c,'units').split(b'\0')[:-1]]; cwd=rd(c,'cwd').decode() or '.'
    u=un[int(k)] if k else un[0]
    t=subprocess.run(['clang','-E','-w']+[x for x in fl if x!='-c']+[u],cwd=os.path.join(W,cwd),capture_output=True,text=True).stdout
    src='main'; d=0; it=[]; b=[]; bs=None; main=os.path.basename(u)
    for l in t.split('\n'):
        m=re.match(r'^# \d+ "([^"]*)"',l)
        if m:
            f=m.group(1); src='sys' if f.startswith('/usr') or f.startswith('<') else 'main' if os.path.basename(f)==main else 'own.c' if f.endswith('.c') else 'own.h'
            continue
        if l.startswith('#'): continue
        for ch in TK.findall(l):
            if not b: bs=src
            b.append(ch)
            if ch in '({[': d+=1
            elif ch in ')}]':
                d-=1
                if d==0 and ch=='}':
                    # a function's body: the first ( comes before any { and there is no = before
                    p=b.index('(') if '(' in b else 1<<30; q=b.index('{')
                    if p<q and '=' not in b[:q] and b[0]!='typedef' and not (b[0] in('struct','union','enum') and q<=2): it.append((bs,b)); b=[]
            elif ch==';' and d==0: it.append((bs,b)); b=[]
    # which names are used, item by item from the end
    used=set(); R=[]
    def declared(x):
        if x[-1]=='}' or (x[0]!='typedef' and '(' in x):
            # attributes aside, the name before the first ( that is no attribute's
            i=0
            while i<len(x):
                if x[i] in('__attribute__','__attribute','__asm__','__declspec'):
                    j=i+1; dd=0
                    while True:
                        dd+=x[j]=='('; dd-=x[j]==')'; j+=1
                        if dd==0: break
                    i=j; continue
                if x[i]=='(' and i and re.match(r'\w',x[i-1]): return [x[i-1]]
                i+=1
            return []
        r=[y for y in x[-3:] if re.match(r'[A-Za-z_]',y)][-1:]
        if x[0] in('struct','union','enum') and len(x)>1: r=[x[1]]+r
        if x[0]=='typedef' and x[1] in('struct','union','enum') and len(x)>2 and re.match(r'[A-Za-z_]',x[2]): r=r+[x[2]]
        if 'enum' in x[:2] and '{' in x:
            dd=0; at=True
            for y in x[x.index('{')+1:]:
                if at and re.match(r'[A-Za-z_]',y): r.append(y)
                at=False
                if y in '({[': dd+=1
                elif y in ')}]': dd-=1
                elif y==',' and dd==0: at=True
                if dd<0: break
        m=re.search(r'\( \* (\w+) \)',' '.join(x))
        if m and x[0]=='typedef': r=[m.group(1)]
        return r
    def kind(x):
        inl='inline' in x[:8] or '__inline__' in x[:8] or '__inline' in x[:8]
        if x[-1]=='}': return 'static inline function' if inl and 'static' in x[:8] else 'function'
        if x[0]=='typedef' or x[:2]==['__extension__','typedef']: return 'typedef+body' if '{' in x else 'typedef'
        if x[0]=='enum' and '{' in x: return 'enum'
        if x[0] in('struct','union') and '{' in x and '=' not in x: return 'struct'
        if x[0] in('struct','union','enum') and len(x)==3: return 'tag;'
        if '=' in x and '(' not in x[:x.index('=')]: return 'data'
        if '(' in x: return 'prototype'
        return 'other'
    for s,x in reversed(it):
        n=declared(x); kd=kind(x); live=kd in('function','data') or any(y in used for y in n) or not n
        R.append((s,kd,len(x),live))
        if live: used.update(y for y in x if re.match(r'[A-Za-z_]',y))
    T=sum(r[2] for r in R); print('%s: %d items, %d tokens'%(a,len(R),T))
    G=collections.defaultdict(lambda:[0,0,0,0])
    for s,kd,n,live in R:
        g=G[s,kd]; g[0]+=1; g[1]+=n; g[2]+=live; g[3]+=n*live
    for (s,kd),g in sorted(G.items(),key=lambda x:-x[1][1]):
        if g[1]*250>T: print('   %-6s %-23s %6d items %8d tokens (%4.1f%%), named %5d with %7d tokens'%(s,kd,g[0],g[1],100*g[1]/T,g[2],g[3]))
