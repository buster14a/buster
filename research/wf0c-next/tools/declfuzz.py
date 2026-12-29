#!/usr/bin/env python3
# declfuzz.py BASE NEW COUNT SEED [mut FILE...]: C programs full of declarations, right and wrong ones, one file each: exit codes, messages and objects of
# two builds. With mut it changes a few tokens of the files instead. A difference is kept in OUT (/dev/shm/declfuzz/diff) and named.
# BATCH=N compiles N programs in one process.
# BASE - asks a sanitizer build NEW alone whether it reports anything or ends in another way than 0 and 1
import sys; sys.dont_write_bytecode=True
import random,re,shutil,subprocess,sys,os,concurrent.futures as cf,collections
D='/dev/shm/declfuzz'; OUT=D+'/diff'; os.makedirs(OUT,exist_ok=True)
BASIC=['int','unsigned','unsigned int','char','signed char','unsigned char','short','unsigned short','long','unsigned long','long long','unsigned long long','float','double','_Bool','long double','__int128','unsigned __int128','long long int','int long unsigned','short int','const int','int const','volatile int','const char','_Float16','__fp16x','_Complex double','_Atomic int','_Atomic(long)','void']
WB=[20,8,3,8,2,6,3,4,6,5,2,3,2,3,2,1,1,.5,1,.3,.6,1,.6,.8,3,.4,.05,.1,.3,.2,1]
ATTR=['__attribute__((unused))','__attribute__((packed))','__attribute__((aligned(16)))','__attribute__((noinline))','__attribute__((always_inline))','__attribute__((visibility("hidden")))','__attribute__((weak))','__attribute__((aligned))','__attribute__((nonnull(1)))','__attribute__((section("x")))','__attribute__((pure, const))','__attribute__(())','_Alignas(8)','__extension__','__attribute__((target("avx2")))','__attribute__((vector_size(16)))','__attribute__((deprecated))']
NAMES=['a','b','c','d','e','n','p','q','s','t','x','y','z','len','buf','ptr','val','key','it','u32','T0','S0','f0','g1','main_','E0']
class G:
    def __init__(s,r):
        s.r=r; s.types=[]; s.tags=[]; s.unions=[]; s.enums=[]; s.consts=[]; s.fns=[]; s.objs=[]; s.fnt=[]; s.k=0; s.tcat={}; s.half=r.random()<.08; s.hard=r.random()<.3; s.full=set(); s.vars=[]; s.pvars=[]; s.lt=[]
    def ch(s,*a): return s.r.choice(a)
    def new(s,p): s.k+=1; return p+str(s.k)
    def base(s,void=False):
        r=s.r
        while True:
            k=r.random()
            if k<.42 or not s.types: t=r.choices(BASIC,WB)[0]
            elif k<.80: t=r.choice(s.types[-12:] if r.random()<.6 else s.types)
            elif k<.93 and s.tags: t='struct '+r.choice(s.tags)
            elif k<.95 and s.unions: t='union '+r.choice(s.unions)
            elif k<.97 and s.enums: t='enum '+r.choice(s.enums)
            elif s.hard: t=s.ch('struct Later','struct { int a, b; }','__typeof__(int)','enum { Q%d }'%r.randrange(9),'__typeof__(sizeof(int))','struct In%d { char c; long l; }'%r.randrange(99))
            else: t='int'
            if t=='void' and not void: t='char' if r.random()<.97 else t
            if not s.hard and not void and s.cat(t) in 'vo': continue
            if ('_Float16' in t or 'x' in t) and not s.half: t='float'
            if r.random()<.06: t=s.ch('const ','volatile ','register ' if s.hard else 'const ')+t
            if r.random()<.03: t+=s.ch(' const',' volatile')
            return t
    def cat(s,t):
        # a arithmetic, p pointer, s record, v void, o other or incomplete, of a declaration's type and declarator without the name
        if '(' in t or '*' in t or '[' in t: return 'p'
        W=re.findall(r'\w+',t)
        for i,w in enumerate(W):
            if w in('struct','union'): return 's' if i+1<len(W) and W[i+1] in s.full else 'o'
            if w in s.tcat: return s.tcat[w]
            if w=='void': return 'v'
            if w.startswith('__int128'): return 'a'
        return 'a'
    def cats(s,p):
        if p in('void',''): return []
        d=0; L=['']
        for c in p:
            d+=(c in '([')-(c in ')]')
            if c==',' and not d: L.append('')
            else: L[-1]+=c
        return [s.cat(re.sub(r'\w+$','',x.strip()) if len(x.split())>1 or '*' in x else x) for x in L if '...' not in x]
    def ptr(s,w=(55,34,8,2)):
        n=s.r.choices([0,1,2,3],w)[0]; o='*'*n
        if n and s.r.random()<.08: o+=s.ch(' const ',' restrict ',' volatile ',' __restrict ')
        return o
    def cexpr(s,d=0):
        r=s.r; k=r.random()
        if k<.34 or d>3: return r.choice(['0','1','2','3','4','8','16','31','32','63','64','100','255','256','0x7fffffff','0x80000000','0xffffffff','2147483647','2147483648','4294967295u','1u','1L','1UL','2LL','7u','0x7fffffffffffffff','0xffffffffffffffff','9223372036854775807LL',"'a'","'\\0'","'\\xff'",'010','-1','~0','-2147483647-1','(-2147483647 - 1)','1.5'] if s.hard else ['0','1','2','3','4','5','7','8','16','32','64','1u','2L',"'a'"])
        if k<.42 and s.consts: return r.choice(s.consts)
        if k<.72: return s.cexpr(d+1)+r.choice([' + ',' - ',' * ',' << ',' >> ',' & ',' | ',' ^ ',' / ',' % ',' < ',' == ',' != ',' >= ',' && ',' || ','+','*','<<'])+s.cexpr(d+1)
        if k<.82: return '('+s.cexpr(d+1)+')'
        if k<.88: return r.choice(['-','~','!','+'])+s.cexpr(9)
        if k<.93: return '('+s.cexpr(d+1)+' ? '+s.cexpr(d+1)+' : '+s.cexpr(d+1)+')'
        if k<.97: return 'sizeof('+s.base()+s.ptr()+')'
        return '('+s.ch('int','unsigned','long','char','short','unsigned char','unsigned long','_Bool')+')'+s.cexpr(9)
    def dim(s): return s.ch('4','8','1','3','16','2 * 3','sizeof(int)','1 << 4','(3)') if s.r.random()<.8 else s.cexpr(1)
    def param(s,i):
        r=s.r; k=r.random(); n=r.choice(NAMES[:18])+str(i) if r.random()<.9 else r.choice(NAMES)
        if k<.10: n=''
        if k<.86: return s.base()+' '+s.ptr()+n
        if k<.90: return s.base()+' '+s.ptr()+n+'['+s.ch('','4','8','static 2','const 3','*' if not n else '2')+']'
        if k<.95: return s.base(True)+' '+s.ptr()+'(*'+n+')('+s.ch('void','int','int, char *','const void *, void *','')+')'
        if k<.97: return s.base()+' ('+n+')'
        return s.base()+' '+n+'['+s.dim()+']['+s.dim()+']'
    def params(s,named=False):
        r=s.r; k=r.random()
        if k<.18: return 'void'
        if k<.22: return ''
        n=r.choices([1,2,3,4,5,6,7,8,9,12,17,33],[20,22,18,12,8,7,5,4,3,1.5,.7,.2])[0]; L=[s.param(i) for i in range(n)]
        if named: L=[(x+'x%d'%i if x[-1:] in ' *' else x) for i,x in enumerate(L)]
        if r.random()<.08: L.append('...')
        return r.choice([', ',', ',',',' , ']).join(L)
    def member(s,j,d=0):
        r=s.r; k=r.random(); n='m%s'%j if r.random()<.97 else r.choice(NAMES)
        if k<.70: return s.base()+' '+s.ptr()+n+';'
        if k<.78: return s.base()+' '+s.ptr()+n+'['+s.dim()+'];'
        if k<.84: return s.base()+' '+', '.join(s.ptr()+n+c for c in 'abc'[:r.randrange(2,4)])+';'
        if k<.90: return s.ch('int','unsigned','unsigned char','long','_Bool')+' '+r.choice([n+' : ',': ',n+':'])+s.ch('1','3','7','8','0' if s.hard else '4','31','33' if s.hard else '2')+';'
        if k<.94: return s.base(True)+' (*'+n+')('+s.params()+');'
        if k<.98 and d<2: return r.choice(['struct','union'])+' { '+' '.join(s.member('%s_%d'%(j,i),d+1) for i in range(r.randrange(1,4)))+' } '+r.choice(['',n,n+'[2]','*'+n])+';'
        return s.ch(s.base()+' '+n+' '+r.choice(ATTR)+';',';' if s.hard else 'int '+n+';','int;' if s.hard else 'int '+n+';','int '+n+'[];' if s.hard else 'char '+n+';')
    def body(s): 
        n=s.r.choices([0,1,2,3,4,6,9,14],[1,6,12,14,12,9,5,3])[0]; return ' '.join(s.member(j) for j in range(n))
    def record(s):
        r=s.r; kw='union' if r.random()<.15 else 'struct'; g=s.new('R'); b=s.body(); at=' '+r.choice(ATTR[:3]+ATTR[7:8]) if r.random()<.07 else ''; k=r.random()
        if r.random()<.04 and s.tags: g=r.choice(s.tags)
        (s.unions if kw=='union' else s.tags).append(g)
        if not 0.38<=k<.50: s.full.add(g)
        if k<.38: return '%s%s %s { %s }%s;'%(kw,at if r.random()<.5 else '',g,b,at)
        if k<.50: s.full.discard(g); return '%s %s;'%(kw,g)
        t=s.new('T'); s.tcat[t]='s'
        if k<.75: s.types.append(t); return 'typedef %s %s { %s }%s %s;'%(kw,g,b,at,t)
        if k<.87: s.types.append(t); (s.unions if kw=='union' else s.tags).pop(); return 'typedef %s { %s }%s %s;'%(kw,b,at,t)
        if k<.96: s.types.append(t); return 'typedef %s %s %s; %s %s { %s };'%(kw,g,t,kw,g,b)
        return '%s %s { %s } %s;'%(kw,g,b,s.new('o'))
    def enum(s):
        r=s.r; g=s.new('E'); L=[]
        for _ in range(r.choice([1,2,3,5,9,12])):
            c=s.new('K'); L.append(c+(' = '+s.cexpr() if r.random()<.3 else '')); s.consts.append(c)
        tail=r.choice(['',','])
        if r.random()<.4: t=s.new('T'); s.tcat[t]='a'; s.types.append(t); return 'typedef enum %s{ %s%s } %s;'%(r.choice(['',g+' ']),', '.join(L),tail,t)
        s.enums.append(g); return 'enum %s { %s%s };'%(g,', '.join(L),tail)
    def typedef(s):
        r=s.r; t=s.new('T') if r.random()<.96 else r.choice(NAMES); k=r.random()
        s.tcat[t]='o' if .70<=k<.80 or .92<=k<.95 else 'p'
        if k<.70: b=s.base(); q=s.ptr(); s.tcat[t]=s.cat(b+q); o='typedef %s %s%s;'%(b,q,t)
        elif k<.80: o='typedef %s %s%s[%s];'%(s.base(),s.ptr(),t,s.dim())
        elif k<.92: o='typedef %s %s(*%s)(%s);'%(s.base(True),s.ptr(),t,s.params()); s.fnt.append(t)
        elif k<.95: o='typedef %s %s(%s);'%(s.base(True),t,s.params()); return o
        elif k<.97: b=s.base(); s.tcat[t]=s.cat(b); o='%s typedef %s;'%(b,t)
        else: u=s.new('T'); s.types.append(u); b=s.base(); s.tcat[t]=s.cat(b); s.tcat[u]='p'; o='typedef %s %s, *%s;'%(b,t,u)
        s.types.append(t); return o
    def head(s,f=None,named=False):
        r=s.r; f=f or s.new('f'); p=s.params(named); q=r.choice(['','','','','','static ','extern ','static inline ','inline ','extern inline ','_Noreturn ','static '+r.choice(ATTR)+' '] ); t=s.base(True); return q,t,s.ptr((70,28,2,0)),f,p
    def proto(s):
        r=s.r
        if s.fns and r.random()<.15: q,t,o,f,p=r.choice(s.fns); q=r.choice([q,q,'','static ','extern '])
        else: q,t,o,f,p=s.head()
        if r.random()<.15: p=s.params()if r.random()<.2 else p
        s.fns.append((q,t,o,f,p))
        return '%s%s %s%s(%s)%s;'%(q.replace('inline ',''),t,o,f,p,' '+r.choice(ATTR) if r.random()<.06 else '')+(' ' if r.random()<.97 else '')
    def arg(s): return s.ch('0','1','x0','(void *)0','"s"','1.5','2u',"'c'",'3L')
    def value(s,d=0):
        r=s.r; k=r.random()
        if k<.24 or d>3: return s.ch('0','1','2','-1','3u','4L','1.5','2.5f',"'a'",'100000','5000000000') if not s.hard else s.ch('0','"str"','(void *)0','1.5')
        if k<.44 and s.vars: return r.choice(s.vars)
        if k<.50 and s.consts: return r.choice(s.consts)
        if k<.62: return s.value(d+1)+r.choice([' + ',' - ',' * ',' == ',' < ',' && ',' / ',' || ',' != ']+([' & ',' >> ',' | '] if s.hard else []))+s.value(d+1)
        if k<.68: return '('+s.value(d+1)+' ? '+s.value(d+1)+' : '+s.value(d+1)+')'
        if k<.75: return '('+(s.base()+' '+s.ptr() if s.hard else s.ch('int','char','unsigned','long','unsigned char','double','float','_Bool','short','unsigned long'))+')('+s.value(d+1)+')'
        if k<.82: return 'sizeof('+(s.base()+s.ptr() if r.random()<.5 else s.value(d+1))+')'
        if k<.85: return 'sizeof '+s.ch('(','')[:0]+(r.choice(s.vars) if s.vars else '(int)')
        if k<.95 and s.fns:
            f=r.choice(s.fns); a=s.call(f,d); c=s.cat(f[1]+f[2])
            return a if c=='a' or s.hard else '('+a+', 1)' if c in 'sv' else '('+a+' == 0)' if c=='p' else '1'
        if k<.97 and s.vars: return ('*' if not s.hard else '')+'&'+r.choice(s.vars)
        return '('+s.value(d+1)+', '+s.value(d+1)+')'
    def call(s,f,d=0): return f[3]+'('+', '.join(s.byc(c,d+2) for c in s.cats(f[4]))+')' if s.hard or 'o' not in s.cats(f[4]) and 's' not in s.cats(f[4]) else '0'
    def byc(s,c,d=0): return s.value(d) if c=='a' or s.hard and s.r.random()<.2 else s.ch('0','(void *)0',*s.pvars[-3:]) if c=='p' else '{ 0 }' if c=='s' and not d else '0'
    def init(s,b,p,q=.65): 
        c=s.cat(b+p); return '' if s.r.random()>q or c in 'vo' else ' = '+s.byc(c)
    def local(s):
        r=s.r; k=r.random(); v=s.new('v') if r.random()<.88 else r.choice(NAMES+s.types[-3:]+s.consts[-2:]+[f[3] for f in s.fns[-3:]])
        if k<.62:
            b=s.base(); p=s.ptr(); o=b+' '+p+v+s.init(b,p); c=s.cat(b+p)
            while r.random()<.12: w=s.new('v'); p=s.ptr(); o+=', '+p+w+s.init(b,p); s.note(w,s.cat(b+p))
            s.note(v,c); return o+';'
        elif k<.70: return s.base()+' '+s.ptr()+v+'['+s.dim()+']'+s.ch('',' = {0}',' = { 1, 2 }' if s.hard else ' = { 0 }',' = {}')+';'
        elif k<.75: b=s.base(); return b+' '+v+(s.ch(' = {0}',' = { 1, 2 }',' = { .m0 = 1 }',' = { { 0 } }') if s.hard or s.cat(b)=='s' and r.random()<.3 else ' = { 0 }')+';'
        elif k<.79: b=s.base(); p=s.ptr(); s.lt.append((v,s.tcat.get(v))); s.tcat[v]=s.cat(b+p); s.types.append(v); return 'typedef '+b+' '+p+v+';'
        elif k<.82: o='struct '+(r.choice(s.tags) if s.tags and r.random()<.6 else s.new('L'))+' { '+s.body()+' } '+v+';'; return o
        elif k<.84: return 'enum { '+v+' = '+s.cexpr()+', '+s.new('K')+' };'
        elif k<.88: b=s.base(); p=s.ptr(); c=s.cat(b+p); s.note(v,c); return 'static '+b+' '+p+v+('' if c in 'sov' else s.ch('',' = 0',' = 0',' = '+s.cexpr()))+';'
        elif k<.90: q,t,o_,f,p=s.head(); s.fns.append((q,t,o_,f,p)); return t+' '+o_+f+'('+p+');'
        elif k<.93: o='__typeof__('+s.value()+') '+v+' = '+s.value()+';'
        elif k<.95: return '_Static_assert('+s.cexpr()+', "m");'
        elif k<.97: b=s.base(); s.note(v,s.cat(b)); return 'extern '+b+' '+v+';'
        else: b=s.base() if s.hard else s.ch('int','unsigned','long','char','short','unsigned char'); return 'for ('+b+' '+v+' = '+s.value()+'; '+v+' < 3; '+v+'++) { '+s.local()+' }'
        s.vars.append(v); return o
    def note(s,v,c): (s.vars if c=='a' or s.hard else s.pvars).append(v) if c in 'ap' or s.hard else None
    def stmts(s,d=0):
        r=s.r; o=[]
        for _ in range(r.choice([0,1,2,3,4,6])):
            k=r.random()
            if k<.60: o.append(s.local())
            elif k<.75 and s.vars: o.append(r.choice(s.vars)+s.ch(' = ',' += ',' = ',' |= ')+s.value()+';')
            elif k<.85: o.append(s.value()+';')
            elif k<.92 and d<2: n=len(s.vars); l=len(s.lt); f=len(s.fns); pv=len(s.pvars); ty=len(s.types); o.append('{ '+s.stmts(d+1)+' }'); del s.vars[n:]; del s.pvars[pv:]; del s.types[ty:]; [s.tcat.pop(v,0) if c is None else s.tcat.__setitem__(v,c) for v,c in reversed(s.lt[l:])]; del s.lt[l:]
            elif k<.95: o.append('if ('+s.value()+') '+s.value()+';')
            elif k<.97: o.append('switch ('+s.value()+') { case '+s.cexpr()+': break; default: ; }')
            else: o.append('return'+s.ch('',' 0',' '+s.value())+';')
        return ' '.join(o)
    def define(s):
        r=s.r; s.vars=[]; s.pvars=[]; s.lt=[]; ty=len(s.types)
        if s.fns and r.random()<.4:
            q,t,o,f,p=r.choice(s.fns); q=r.choice([q,q,q,'','static '])
            p=', '.join((x+'w%d'%i if (x[-1:] in '* ' and x.strip()!='void') else x) for i,x in enumerate(p.split(', '))) if p and '(' not in p and p!='...' else p
        else: q,t,o,f,p=s.head(named=r.random()<.97)
        s.fns.append((q,t,o,f,p)); [s.note(m,c) for m,c in zip(re.findall(r'(\w+)(?:\[[^,]*)?(?=,|$)',re.sub(r' ,',',',p)),s.cats(p)) if '(' not in p]; s.vars+=s.objs[-3:]
        if r.random()<.02: return '%s %s%s(a, b) int a; char b; { %s }'%(t,o,s.new('f'),s.stmts())
        b=s.stmts(); del s.types[ty:]; c=s.cat(t+o); e='' if c in 'vso' or r.random()<.15 else ' return %s;'%s.ch('0','0',s.byc(c)); return '%s%s %s%s(%s) { %s%s }'%(q,t,o,f,p,b,e)
    def obj(s):
        r=s.r; v=s.new('g'); q=r.choice(['','','static ','extern ','const ','static const ','_Thread_local ' if s.hard else ''])
        k=r.random()
        if k<.5:
            b=s.base(); p=s.ptr(); c=s.cat(b+p); (s.objs.append(v) if c=='a' or s.hard else None); g=s.ch(s.cexpr(),'0','1') if c=='a' else '0' if c=='p' else '{ 0 }'
            return q+b+' '+p+v+('' if r.random()<.4 or 'extern' in q or c in 'ov' else ' = '+g if not s.hard else ' = '+s.ch('0','1',s.cexpr(),s.cexpr(),'"abc"','&'+(s.objs[0] if s.objs else 'g1'),s.fns[-1][3] if s.fns else '0'))+';'
        if k<.7: return q+s.base()+' '+v+'['+s.ch('',s.dim())+'] = { '+', '.join(s.ch(s.cexpr(),'[%d] = %s'%(r.randrange(9),s.cexpr()),'{ 1 }','1','2') for _ in range(r.randrange(1,9)))+' };'
        if k<.9 and not s.hard and s.full: return q.replace('extern ','')+'struct '+r.choice(sorted(s.full))+' '+v+s.ch(' = { 0 };',';',' = { 1 };',' = { .m0 = 0 };')
        if k<.9 : return q+s.base()+' '+v+' = { '+', '.join(s.ch(s.cexpr(),'.m%d = %s'%(r.randrange(4),s.cexpr()),'{ 0 }','1','"s"','0') for _ in range(r.randrange(1,6)))+' };'
        return q+s.base()+' '+s.ptr()+v+', *'+s.new('g')+', '+s.new('g')+'['+s.dim()+'];'
    def program(s):
        r=s.r; o=[]
        n=r.choice([4,8,14,24,40])
        for i in range(n):
            o.append(r.choices([s.typedef,s.record,s.enum,s.proto,s.define,s.obj,lambda:'_Static_assert('+s.cexpr()+', "x");',lambda:s.ch(';','','#define M%d %d'%(i,i),'/* c */','#pragma pack(push, 1)' if s.hard else '','#pragma pack(pop)' if s.hard else '')],[18,18,6,24,26,12,2,2])[0]())
        return '\n'.join(o)+'\n'
TOK=re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|/\*.*?\*/|//[^\n]*|[A-Za-z_]\w*|\.?\d(?:[eEpP][+-]|[\w.])*|<<=|>>=|\.\.\.|->|\+\+|--|<<|>>|[<>=!+\-*/%&|^]=|&&|\|\||\n|[ \t]+|.',re.S)
def mutate(r,src,n):
    T=TOK.findall(src); I=[i for i,t in enumerate(T) if not t.isspace() and t[:2] not in('/*','//')]
    if not I: return src
    W=[T[i] for i in I]
    for _ in range(n):
        i=r.choice(I); k=r.random()
        if k<.22: T[i]=''
        elif k<.40: T[i]=T[i]+' '+T[i]
        elif k<.55: j=r.choice(I); T[i],T[j]=T[j],T[i]
        elif k<.70: j=min(I[-1],i+r.randrange(1,4)); T[i],T[j]=T[j],T[i]
        elif k<.88: T[i]=r.choice(W)
        else: T[i]=r.choice(['*',',',';','(',')','{','}','[',']','=','int','unsigned','const','struct','void','static','typedef','...','&','x','T1','0','1',':','?','.','__attribute__((packed))','long','char','union','enum','sizeof','_Float16','volatile','inline','extern'])
    return ''.join(T)
def run(b,c,o):
    try: os.unlink(o)
    except OSError: pass
    try: p=subprocess.run([b,'-c',c,'-o',o]+EX,capture_output=True,timeout=20); rc=p.returncode; er=p.stderr+p.stdout
    except subprocess.TimeoutExpired: rc=-99; er=b''
    try: ob=open(o,'rb').read()
    except OSError: ob=None
    return rc,er,ob
EX=[x for x in open(os.environ['FLAGS']).read().split('\0') if x] if os.environ.get('FLAGS') else [] # FLAGS: a file of the options, a NUL behind each, as in args/lua33.flags
def batch(a):
    # BATCH programs in one process: what a unit leaves behind is there for the next one
    i,seed,b,n,files=a; r=random.Random(seed*1000003+i); d='%s/b%d'%(D,os.getpid()); R=[]; k=int(os.environ['BATCH'])
    shutil.rmtree(d,ignore_errors=True); os.makedirs(d+'/s'); N=[]
    # A batch ends at the first program that is refused: only the last one may be.
    for j in range(k):
        for _ in range(20):
            c='%s/s/u%d.c'%(d,j); src=G(r).program() if not files else mutate(r,open(r.choice(files),encoding='latin-1').read(),1); open(c,'w',encoding='latin-1').write(src)
            if j==k-1 or run(b,c,d+'/t.o')[0]==0: break
        N.append('../s/u%d.c'%j)
    for m,x in enumerate((b,n)):
        o='%s/o%d'%(d,m); os.makedirs(o); p=subprocess.run([x,'-c']+N+EX,cwd=o,capture_output=True,timeout=60)
        R.append((p.returncode,p.stderr+p.stdout,{f:open(o+'/'+f,'rb').read() for f in sorted(os.listdir(o))}))
    if R[0]!=R[1]:
        z='%s/%d_%d.batch'%(OUT,seed,i); shutil.rmtree(z,ignore_errors=True); shutil.move(d,z); return i,(R[0][0],R[1][0],'message' if R[0][1]!=R[1][1] else 'objects '+' '.join(sorted(f for f in set(R[0][2])|set(R[1][2]) if R[0][2].get(f)!=R[1][2].get(f))[:4]),z)
    return i,('ok' if R[0][0]==0 else 'some refused, %d objects'%len(R[0][2]) if len(R[0][2]) else 'refused',)
def one(a):
    i,seed,b,n,files=a; r=random.Random(seed*1000003+i)
    if files:
        f=r.choice(files); src=mutate(r,open(f,encoding='latin-1').read(),r.choice([1,1,1,2,3]))
    else:
        g=G(r); src=g.program()
        if r.random()<.35: src=mutate(r,src,r.choice([1,1,2]))
    c='%s/%d.c'%(D,os.getpid()); open(c,'w',encoding='latin-1').write(src); oa='%s/%d.a.o'%(D,os.getpid()); y=run(n,c,'%s/%d.b.o'%(D,os.getpid())); bad=y[0] not in (0,1) or b'runtime error' in y[1] or b'Sanitizer' in y[1]; x=run(b,c,oa) if b!='-' else ('-',) if bad else y
    if x!=y:
        k='%s/%d_%d.c'%(OUT,seed,i); os.replace(c,k); return i,(x[0],y[0],'sanitizer' if b=='-' else 'message' if x[1]!=y[1] else 'object' if x[2]!=y[2] else 'exit',k)
    return i,('ok' if x[0]==0 else 'refused' if x[0]>0 else 'crash of both',)
if __name__=='__main__':
    b,n,count,seed=sys.argv[1:5]; files=sys.argv[6:] if len(sys.argv)>5 and sys.argv[5]=='mut' else []; C=collections.Counter(); W=collections.Counter()
    b,n=[('/root/wf0c/bin/%s/buster-cc'%x if '/' not in x and x!='-' else x) for x in (b,n)]
    with cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))) as ex:
        for i,v in ex.map(batch if os.environ.get('BATCH') else one,[(i,int(seed),b,n,files) for i in range(int(count))],chunksize=64):
            if len(v)>1:
                C['DIFFERENT']+=1
                if C['DIFFERENT']<=12: print(i,v)
            else: C[v[0]]+=1
    print(dict(C))
