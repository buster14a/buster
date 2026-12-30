#!/usr/bin/env python3
# [WIDE=1] callfuzz.py PRINTER SEED COUNT [MAINS]: macros whose results are called. Each program has five macros with names that `##` makes, object-like and function-like, many of
# them a word for another one: their texts call parameters, each other and what a call left, and hide names in arguments. 200 programs make a file: those with a mistake for
# clang are left out, and of the others PRINTER, a build with hook.py's patch, has to print clang's tokens (clang -E, read by the same build). With MAINS, a build of main's,
# each program that differs is shown with main's answer. With WIDE
# there are also variadic macros and texts of more than 128 tokens, with COMMA these have `, ## __VA_ARGS__` or a named `...`, and STD is the mode, as -std=c17. With MARKS some
# macros stand for a `)`, a `,` or a `(`, which end or divide a call when they are replaced early. With DYN
# there are __LINE__ and __COUNTER__. CUT is MARKS with a directive in the middle of each use. gcc is asked, too. Differences stay in /dev/shm/callfuzz.
import collections, concurrent.futures as cf, os, random, re, resource, subprocess, sys
resource.setrlimit(resource.RLIMIT_AS,(3<<30,3<<30)) # a random program can grow without end
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; B=W+sys.argv[1]+'/buster-cc'; SEED=int(sys.argv[2]); COUNT=int(sys.argv[3]); M=W+sys.argv[4]+'/buster-cc' if len(sys.argv)>4 else None
COMMA='COMMA' in os.environ; MARKS='MARKS' in os.environ or 'CUT' in os.environ; CUT='CUT' in os.environ; DYN='DYN' in os.environ; WIDE=COMMA or 'WIDE' in os.environ; STD=os.environ.get('STD','-std=gnu17'); OUT='/dev/shm/callfuzz'; os.makedirs(OUT,exist_ok=True); PER=200
HEAD='#define CAT(a,b) a##b\n#define JOIN(a,b) CAT(a,b)\n#define ID(x) x\n#define NIL\n#define CALL(f,x) f(x)\n#define TWO(x) x x\n#define DROP(x)\n#define STR(x) #x\n#define XSTR(x) STR(x)\n'
def program(R,i):
    p='q%d'%i; names=[p+c for c in 'abcde']; kind={n:R.choice(('o','o','f','f','g','v','v','w') if WIDE else ('o','o','f','f','g')) for n in names}; PS={'o':[],'f':['x'],'g':['x','y'],'v':['...'],'w':['x','...']}; name=lambda q: '__VA_ARGS__' if q=='...' else q.replace('...','')
    def item(ps,d):
        if COMMA and ps and ps[-1] in ('__VA_ARGS__','args') and R.random()<.25: return ', ## '+ps[-1]
        if DYN and R.random()<.12: return R.choice(('__LINE__','__COUNTER__','__LINE__'))
        k=R.random()
        if ps and k<.26: return R.choice(ps)
        if k<.44: return R.choice(names)
        if k<.60 and d: n=R.choice(names); return n+'('+','.join('' if COMMA and R.random()<.12 else item(ps,d-1) for _ in range(R.randrange(4) if kind[n]=='v' else R.randrange(1,4) if kind[n]=='w' else 2 if kind[n]=='g' else 1))+')'
        if k<.70: return 'CAT(%s,%s)'%(p,R.choice('abcde'))
        if k<.74 and d: return 'JOIN(%s,ID(%s))'%(p,R.choice('abcde'))
        if ps and k<.80 and d: return R.choice(ps)+'('+item(ps,d-1)+')'
        if k<.86 and d: return R.choice(('ID','TWO','ID','XSTR','DROP','STR'))+'('+item(ps,d-1)+')'
        if k<.90 and d: return 'CALL(%s,%s)'%(R.choice(names),item(ps,d-1))
        if k<.93: return '('+item(ps,max(d-1,0))+')'
        return R.choice(('1','2','NIL','+','k'))
    def text(ps):
        n=R.choice((1,1,1,2,2,3,4)); t=' '.join(item(ps,2) for _ in range(n))
        if MARKS and R.random()<.3: t='( '*R.choice((1,1,2))+t
        if WIDE and R.random()<.12: k=R.randrange(20,70); t=' '.join('%d +'%(j%10) for j in range(k))+' '+t+' '+' '.join('%d ,'%(j%10) if R.random()<.02 else '%d -'%(j%10) for j in range(k))+R.choice((' 1',' '+R.choice(names),''))
        return t+(R.choice(('(1)',' (3)','(NIL)','')) if R.random()<.35 else '')
    L=[]
    for n in names:
        k=kind[n]
        ps=PS[k]
        if MARKS and R.random()<.25: L.append('#define %s%s %s'%(n,'('+','.join(ps)+')' if ps else '',R.choice((')',')',')',',',',','(','( 1','1 )','1 , 2',') (',') )','NIL )') if k!='f' else (')',') x','x )','x ,','( x')))); continue
        if COMMA and ps[-1:]==['...'] and R.random()<.35: ps=ps[:-1]+['args...']
        L.append('#define %s%s %s'%(n,'('+','.join(ps)+')' if ps else '',(R.choice(names+[name(q) for q in ps[-1:]]) if R.random()<.3 else text([name(q) for q in ps]))))
    uses=['"@%d.%d" %s ;'%(i,u,text([]))+(' ) ) ) ) ;' if MARKS else '') for u in range(3)] # with MARKS a call can be open, which would go on in the next program
    if R.random()<.3: n=R.choice(names); uses[1:1]=['#undef '+n]+(['#define %s%s'%(n,R.choice((' 5',' k','(x) x',' '+R.choice(names))))] if R.random()<.7 else [])
    if CUT: # a directive between two of a use's tokens: the call that is open there waits in the tile until the lines behind it are read
        cut=[]
        for l in uses:
            at=[m.start() for m in re.finditer(r'(?<=[^#"]) (?=[^"]*$)',l)]
            if l[0]=='#' or not at or R.random()<.3: cut.append(l); continue
            k=R.choice(at[-6:]+at[:2]); cut+=[l[:k]]+R.choice((['#if 1','#endif'],['#if 0','#endif'],['#undef no_such','#define no_such']))+[l[k:]]
        uses=cut
    return L+uses
# Prosser's algorithm for macros (WG14 N/D 1986), which main follows: a token keeps the names that it was hidden from when it goes from an argument into the text. clang and
# gcc forget them there unless they left the token itself alone. C leaves none of this open but is hard to read. Token: (text, a space before it, hidden).
WORD=re.compile(r'"(?:[^"\\\\]|\\\\.)*"|\w+|##|#|\S|\s+')
def lex(t):
    r=[]; sp=False
    for w in WORD.findall(t):
        if w.isspace(): sp=True
        else: r.append((w,sp,frozenset())); sp=False
    return r
def commas_joined(rest,ts,k):
    # The arguments of `...` with the commas between them, which have the text's own hidden names: of no use to anybody.
    return [a if j==0 else [(',',False,frozenset())]+a for j,a in enumerate(rest)]
class Prosser:
    def __init__(self): self.m={}; self.steps=0
    def line(self,l):
        m=re.match(r'#define (\w+)(\(([^)]*)\))?(.*)',l)
        if m: self.m[m.group(1)]=(['__VA_ARGS__' if x=='...' else x for x in m.group(3).split(',') if x] if m.group(2) else None,lex(m.group(4))); return None
        if l.startswith('#undef '): self.m.pop(l[7:],None); return None
        return self.expand(lex(l))
    def expand(self,ts):
        out=[]; ts=list(reversed(ts))
        while ts:
            self.steps+=1
            if self.steps>200000: raise OverflowError
            t=ts.pop(); d=self.m.get(t[0]) if t[0] not in t[2] else None
            if d is not None and d[0] is None: r=self.subst(d[1],{},t[2]|{t[0]})
            elif d is not None and ts and ts[-1][0]=='(':
                k=len(ts)-2; depth=1; args=[[]]
                while k>=0:
                    w=ts[k]; depth+=(w[0]=='(')-(w[0]==')')
                    if depth==0: break
                    if w[0]==',' and depth==1: args.append([])
                    else: args[-1].append(w)
                    k-=1
                if k<0: out.append(t); continue
                if d[0] and d[0][-1]=='__VA_ARGS__':
                    n=len(d[0]); rest=args[n-1:]
                    if len(args)<n-1: raise ValueError
                    if len(args)==n-1: rest=[[]]
                    va=[]; 
                    for j,x in enumerate(commas_joined(rest,ts,k)): va+=x
                    args=args[:n-1]+[va]
                if len(args)!=max(1,len(d[0])): raise ValueError
                hs=(t[2]&ts[k][2])|{t[0]}; del ts[k:]; r=self.subst(d[1],dict(zip(d[0],args)),hs)
            else: out.append(t); continue
            if r: r[0]=(r[0][0],t[1],r[0][2])
            ts+=reversed(r)
        return out
    def subst(self,body,ap,hs):
        o=[]; i=0; n=len(body)
        while i<n:
            w,sp,_=body[i]; paste=i+1<n and body[i+1][0]=='##'
            if w=='#' and i+1<n and body[i+1][0] in ap:
                a=ap[body[i+1][0]]; o.append(('"'+''.join((' ' if x[1] and k else '')+x[0].replace('\\','\\\\').replace('"','\\"') if x[0][0]=='"' else (' ' if x[1] and k else '')+x[0] for k,x in enumerate(a))+'"',sp,frozenset())); i+=2; continue
            if w=='##':
                x=body[i+1]; r=ap[x[0]] if x[0] in ap else [x]; i+=2
                if r:
                    l=o.pop() if o and o[-1][0]!='' else (o.pop() if o else ('',sp,frozenset())); o.append((l[0]+r[0][0],l[1],l[2]&r[0][2] if l[0] else r[0][2])); o+=r[1:]
                continue
            if w in ap:
                r=list(ap[w]) if paste else self.expand(ap[w])
                if r: r[0]=(r[0][0],sp,r[0][2])
                o+=r if r or not paste else [('',sp,frozenset())]
            else: o.append((w,sp,frozenset()))
            i+=1
        return [(a,b,c|hs) for a,b,c in o if a!='']
def split(t):
    # The printer writes each token with its place where it has one. The use's number is a string in front of it.
    d={}; cur=None
    for w in re.sub(rb'(?<=[^" ])@\d+(?=\s|$)',b'',t).split():
        m=re.match(rb'3:"@(\d+)\.(\d+)"',w)
        if m: cur=(int(m.group(1)),int(m.group(2))); d[cur]=[]
        elif cur: d[cur].append(w)
    return d
def dump(b,f):
    try: p=subprocess.run([b,'-w',STD,'-c',f],capture_output=True,timeout=60)
    except subprocess.TimeoutExpired: return -1,b'',b'time'
    return p.returncode,p.stdout,p.stderr
def one(s):
    R=random.Random(s); P=[program(R,i) for i in range(PER)]; f='%s/%d'%(OUT,s); live=list(range(PER)); K=collections.Counter(); bad=[]
    def write(name,ids): open(name,'w').write(HEAD+'\n'.join('\n'.join(P[i]) for i in ids)+'\n')
    # A call that a program leaves open goes on in the next one, so the file is asked about again without the refused ones.
    for turn in range(12):
        write(f+'.c',live); p=subprocess.run(['clang',STD,'-E','-P','-ferror-limit=0','-w',f+'.c'],capture_output=True); at=HEAD.count('\n'); own={}
        for i in live:
            for l in P[i]: at+=1; own[at]=i
        refused={own.get(int(m)) for m in re.findall(rb'\.c:(\d+):\d+: (?:fatal )?error',p.stderr)}
        if not p.returncode: break
        live=[i for i in live if i not in refused]
    K['refused by clang']+=PER-len(live); open(f+'.e.c','wb').write(p.stdout)
    want=dump(B,f+'.e.c'); got=dump(B,f+'.c')
    if p.returncode or want[0]: K['clang -E can not be read']+=1; return K,bad
    a=split(want[1]); b=split(got[1])
    # A file that is refused, or in which something differs, is looked at again program by program: a call can be open into the next one.
    if got[0] or a!=b: live2=live
    else: live2=[]; K['right']+=len(live); K['uses compared']+=len(a)
    for i in live2:
        write(f+'.1.c',[i]); p=subprocess.run(['clang',STD,'-E','-P','-w',f+'.1.c'],capture_output=True)
        if p.returncode: K['refused by clang when alone']+=1; continue
        open(f+'.e.c','wb').write(p.stdout); w=dump(B,f+'.e.c'); g=dump(B,f+'.1.c'); a=split(w[1]); b=split(g[1]); K['uses compared']+=len(a)
        d=[k for k in a if a[k]!=b.get(k)]
        if not g[0] and not d: K['right']+=1; continue
        n='%s/bad.%d.%d.c'%(OUT,s,i); os.replace(f+'.1.c',n); m=dump(M,n) if M else (0,b'',b''); m=(m[0],split(m[1]))
        h=subprocess.run(['gcc',STD,'-E','-P','-w',n],capture_output=True); open(f+'.g.c','wb').write(h.stdout); q=split(dump(B,f+'.g.c')[1]); os.unlink(f+'.g.c')
        if g[0]: v=('refused, as by gcc' if h.returncode else 'REFUSED')+(', main takes it' if M and not m[0] else ''); K[v]+=1; bad.append((s,i,v,g[2][-150:].decode(errors='replace'))); continue
        say=lambda t: 'as clang' if all(t.get(k)==a[k] for k in d) else 'as new' if all(t.get(k)==b.get(k) for k in d) else 'neither'
        same=lambda x,y: all(b''.join(x.get(k,[]))==b''.join(y.get(k,[])) for k in d)
        pr=Prosser(); r=[]
        try:
            for l in HEAD.split('\n')+P[i]:
                t=pr.line(l) if l else None
                if t: r.append(' '.join(x[0] for x in t))
            open(f+'.g.c','w').write('\n'.join(r)+'\n'); r=split(dump(B,f+'.g.c')[1]); os.unlink(f+'.g.c'); w=', new as Prosser' if same(r,b) else ', NEW AS NOBODY'
        except (OverflowError,ValueError,RecursionError,IndexError) as e: w=', Prosser '+type(e).__name__
        v=('only spaces in strings, ' if same(a,b) else '')+'gcc '+say(q)+(', main '+say(m[1]) if M else '')+w; K['DIFFERENT']+=1; K[v]+=1
        bad.append((s,i,v,[(b' '.join(a[k]).decode()[:90],b' '.join(b.get(k,[b'nothing'])).decode()[:90]) for k in d[:1]]))
    for x in (f+'.c',f+'.e.c',f+'.1.c'):
        if os.path.exists(x): os.unlink(x)
    return K,bad
if __name__=='__main__':
    K=collections.Counter(); shown=0
    with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as p:
        for k,bad in p.map(one,range(SEED,SEED+max(1,COUNT//PER))):
            K+=k
            for b in bad:
                shown+=1
                if shown<=12 or 'as Prosser' not in b[2]: print(b,flush=True)
    print(dict(K))
    sys.exit(1 if K['DIFFERENT'] or any(k.startswith('REFUSED') for k in K) or not K['uses compared'] else 0)
