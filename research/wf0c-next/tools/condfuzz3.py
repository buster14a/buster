#!/usr/bin/env python3
# conditions.py NEW BASE SEED FILES: random #if conditions, 60 a file; the builds NEW and BASE against clang. WF0C is the kit's directory.
import random,subprocess,sys,os,re,concurrent.futures as cf,collections
W=os.environ['WF0C']+'/bin/'; NEW,BASE=sys.argv[1:3]; D='/dev/shm/ifz.%d'%os.getpid(); os.makedirs(D)
MAC=[('HD','defined(OBJ)'),('HDU','defined(UNDEF)'),('HDB','defined OBJ'),('DD','defined'),('DQ','__has_attribute'),('HDF(x)','defined(x)'),('HDP(x)','defined(UN ## x)'),('IDN(x)','x'),('EAT(x)',''),('HAS1','__has_attribute(packed)'),('HASB','(__has_builtin(__builtin_expect) && defined ONE)'),('ONE','1'),('ZERO','0'),('NEG','(-1)'),('NEGB','-1'),('UNS','1u'),('BIGU','0xffffffffffffffffu'),('LONG','201112L'),('SUM','1 + 2'),('EMPTY',''),('HEX','0x1e'),('PAREN','(3)'),('OBJ','ONE'),('F(x)','x'),('G(x,y)','((x) > (y))'),('STR','"a"'),('SELF','SELF'),('OCT','010'),('MAXI','0x7fffffffffffffff'),('VER','__GNUC__'),('HA(x)','__has_attribute(x)'),('HE(x)','__has_extension (x)'),('HI(x)','__has_include(x)'),('HA2(x)','(__has_attribute(x))'),('HA3(x)','HA(x)'),('GP(a,b)','((__GNUC__ << 16) + __GNUC_MINOR__ >= ((a) << 16) + (b))'),('USEIT(F)','USE_ ## F'),('USE_A','1'),('USE_B','0'),('aligned2','aligned'),('Q','__has_attribute')]
def atom(R):
    k=R.random()
    if k<.08: return R.choice(['HD','HDU','HDB','DD(ONE)','DD ONE','DD(UNDEF)','DQ(packed)','DQ (nope)','HDF(OBJ)','HDF(UNDEF)','HDP(DEF)','IDN(defined(OBJ))','IDN(__has_attribute(packed))','IDN(__has_attribute)(packed)','EAT(__has_attribute)','HAS1','HASB','__has_feature(x)','__has_feature','__has_attribute','__has_extension(c_static_assert)','__has_builtin(ONE)','__has_c_attribute(packed)','__has_include_next(<stdio.h>)','defined(__has_feature)','defined __has_attribute','defined(DD)'])
    if k<.3: return R.choice(['ONE','ZERO','NEG','NEGB','UNS','LONG','SUM','HEX','PAREN','OBJ','OCT','MAXI','BIGU','UNDEF','UNDEF2','SELF','EMPTY','VER','__STDC_VERSION__','__x86_64__'])
    if k<.55: return R.choice(['0','1','2','7','10','0x10','010','1u','0u','1L','2UL','199901L','0x1e','0xE','1e','08','0b11','1ull','4294967296','9223372036854775807','18446744073709551615u',"'a'","'\\0'","L'\\0'","'\\xff'","'\\377'","'\\400'","'/'","'*'","'?'","'\\''","L'a'","L'\\xff'","u'a'","'\\n'","'('","'ab'","'\\x'","'\"'",'3.0'])
    if k<.62: return R.choice(['F(%s)'%R.choice(['1','0','ONE','UNDEF','1u']),'G(%s,%s)'%(R.choice(['1','0','ONE']),R.choice(['2','0','NEG'])),'UNDEF(1)','F (2)','F()','__has_include(<stdio.h>)','__has_include("nope.h")','__has_builtin(__builtin_expect)','HA(packed)','HA (packed)','HA(aligned)','HA(aligned2)','HA(no_such_attribute)','HA(ONE)','HA()','HA(packed,1)','HA2(packed)','HA3(packed)','HA3( no_such )','Q(packed)','HE(c_static_assert)','HE( no_such )','HI(<stdio.h>)','HI("nope.h")','__has_include("a//b.h")','__has_include("no/*pe.h")','__has_include( <stdlib.h> )','GP(4,3)','GP (9, 1)','GP(ONE,2)','USEIT(A)','USEIT(B)','USEIT (C)'])
    d=R.choice(['ONE','UNDEF','EMPTY','F','__x86_64__','SELF','__has_include','defined'])
    return R.choice(['defined %s','defined(%s)','defined ( %s )','defined(%s )','!defined(%s)','! defined %s','defined\t%s'])%d
def sp(R): return R.choice(['','',' ',' ',' ','  ','\t',R.choice(['/**/','/* x */','/* " */','/* ( */',"/*'*/",'/* && */','/***/','/* / */','/*/ */']) if R.random()<.2 else ' ',' \\\n ' if R.random()<.15 else ' ','\\\n' if R.random()<.04 else ''])
def expr(R,d):
    k=R.random()
    if d==0 or k<.25: return atom(R)
    if k<.33: return R.choice(['!','!','!!','!!!','~','-','- -','+','!-','~!','-!'])+sp(R)+expr(R,d-1)
    if k<.45: return '('+sp(R)+expr(R,d-1)+sp(R)+')'
    if k<.55: return atom(R)+sp(R)+R.choice(['+','-'])+sp(R)+atom(R)
    if k<.60: return '('+atom(R)+sp(R)+R.choice(['+','-'])+sp(R)+atom(R)+')'
    if k<.78:
        op=R.choice(['==','!=','<','>','<=','>=']); return (expr(R,0) if R.random()<.7 else '('+atom(R)+sp(R)+R.choice('+-')+sp(R)+atom(R)+')')+sp(R)+op+sp(R)+R.choice(['','','','-'])+atom(R)
    if k<.94: return expr(R,d-1)+sp(R)+R.choice(['&&','&&','||','||','&','|','+','* ','==','<<','% ','/ ','/','>>','^','-','<','>=','!='])+sp(R)+expr(R,d-1)
    return expr(R,d-1)+sp(R)+'?'+sp(R)+expr(R,d-1)+sp(R)+':'+sp(R)+expr(R,d-1)
def cond(R):
    c=expr(R,R.choice([0,1,1,2,2,3,4])); 
    if R.random()<.08: c+=R.choice([' /* why */','/* a */ ',' // x',' /* 1 */ /* 2 */',' // "','// a \\\n b','/* a \\\n b */','/* a\n b */'])
    return c
HEAD=''.join('#define %s %s\n'%m for m in MAC)
QS=['__has_feature','__has_extension','__has_attribute','__has_builtin','__has_include','__has_include_next','__has_c_attribute']
def head(seed):
    R=random.Random(seed*7+1); t=HEAD
    if R.random()<.5:
        for q in R.sample(QS,R.randint(1,3)): t+=R.choice(['#undef %s\n'%q,'#define %s(x) 1\n'%q,'#define %s(x) 0\n'%q,'#define %s 1\n'%q,'#define %s(x) %s(x)\n'%(q,q),'#undef %s\n#define %s(x) x\n'%(q,q),'#pragma push_macro("%s")\n#undef %s\n#pragma pop_macro("%s")\n'%(q,q,q),'#define %s\n'%q])
    return t
def one(a):
    seed,k,c,b=a; f=f'{D}/{seed}.{k}.{b}'; open(f+'.c','w').write(head(seed)+f'#if {c}\nint t;\n#else\nint f;\n#endif\n')
    p=subprocess.run([W+b+'/buster-cc','-c',f+'.c','-o',f+'.o'],capture_output=True)
    r='refused' if p.returncode else subprocess.run(['nm',f+'.o'],capture_output=True,text=True).stdout.split()[-1]
    for e in ('.c','.o'):
        if os.path.exists(f+e): os.remove(f+e)
    return r if p.returncode in (0,1) else 'CRASH %d'%p.returncode
def file(seed):
    R=random.Random(seed); C=[]
    while len(C)<60:
        c=cond(R)
        if c.count('\n')<12: C.append(c)
    H=head(seed); f=f'{D}/{seed}'; s=H; line=[]; ln=H.count('\n')+1
    for i,c in enumerate(C):
        line.append(ln); t=f'#if {c}\nint t{i};\n#else\nint f{i};\n#endif\n'; s+=t; ln+=t.count('\n')
    open(f+'.c','w').write(s); p=subprocess.run(['clang','-w','-ferror-limit=0','-fsyntax-only',f+'.c'],capture_output=True,text=True)
    bad={int(m) for m in re.findall(r'\.c:(\d+):\d+: error',p.stderr)}; err=set()
    for l in bad:
        err.add(max(i for i in range(60) if line[i]<=l))
    good=[i for i in range(60) if i not in err]; s=H+''.join(f'#if {C[i]}\nint t{i};\n#else\nint f{i};\n#endif\n' for i in good); open(f+'.c','w').write(s)
    def syms(cmd,o):
        p=subprocess.run(cmd+['-c',f+'.c','-o',o],capture_output=True); return set(subprocess.run(['nm',o],capture_output=True,text=True).stdout.split()[2::3]) if p.returncode==0 else None
    out=[]; ref=syms(['clang','-w'],f+'.co'); n=syms([W+NEW+'/buster-cc','-w'],f+'.no')
    if n!=ref:
        for i in good:
            want='t' if f't{i}' in ref else 'f'
            if n is None or (f't{i}' in n)!=(want=='t') or (f'f{i}' in n)!=(want=='f'):
                a=one((seed,i,C[i],NEW)); 
                if a!=want: out.append(('valid',want,a,one((seed,i,C[i],BASE)),C[i]))
    for i in sorted(err)[:12]:
        a=one((seed,i,C[i],NEW)); b=one((seed,i,C[i],BASE))
        if a!=b: out.append(('invalid','refused',a,b,C[i]))
    for e in ('.c','.co','.no'):
        if os.path.exists(f+e): os.remove(f+e)
    return len(good),len(err),out
K=collections.Counter(); X={}; g=e=0
with cf.ThreadPoolExecutor(4) as p:
    for a,b,o in p.map(file,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
        g+=a; e+=b
        for x in o: K[x[:4]]+=1; X.setdefault(x[:4],[]).append(x[4])
print(g,'valid and',e,'invalid conditions; (kind, clang, new, base):')
for k,v in K.most_common(): print(v,k); [print('      ',repr(c)[:200]) for c in sorted(X[k],key=len)[:6]]
