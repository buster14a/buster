#!/usr/bin/env python3
# deffuzz.py NEW [SEED] [COUNT] [JOBS]: random small programs full of #define, #undef, redefinitions, conditions and uses, with headers, compiled alone by B and by NEW:
# exit code, messages and object have to be the same. Differences stay in /dev/shm/df/bad
import os,random,subprocess,sys,shutil,hashlib,concurrent.futures as cf
W=os.environ['WF_SCRATCH']; B=os.environ.get('BASE',W+'/bin/B2/buster-cc'); N=f'{W}/bin/{sys.argv[1]}/buster-cc'; seed=int(sys.argv[2]) if len(sys.argv)>2 else 1; count=int(sys.argv[3]) if len(sys.argv)>3 else 2000; jobs=int(sys.argv[4]) if len(sys.argv)>4 else 3
D='/dev/shm/df'; os.makedirs(D+'/bad',exist_ok=True)
def names(r):
    s=['A','B1','asm_x','Xy','_Q','FOO','BARBAZ','N8','ABCDEFGH','ABCDEFGHI','LONGER_NAME_9','MACRO_WITH_16_CH','A_NAME_OF_TWENTY_FOUR_C1','A_NAME_OF_TWENTY_FOUR_C12','A_NAME_WITH_MORE_THAN_TWENTY_FOUR_CHARACTERS',
       'ANOTHER_VERY_LONG_NAME_THAT_HAS_FIFTY_SIX_CHARACTERS_xx','A_NAME_THAT_IS_LONGER_THAN_SIXTY_FOUR_CHARACTERS_AND_SO_ON_AND_SO_ON_1','int8','size','offsetof','NULL','true','_Atomic1','asm1','EOF','errno','x','y']
    return r.sample(s,r.randint(3,12))
def blank(r,must=False): return r.choice([' ',' ','  ','\t',' \t ','      '] if must else ['','','',' ','\t','  '])
def comment(r): return r.choice(['','','','',' /* c */','/* a\nb */',' /**/ ',' /* " */','/* // */',' // tail','/* #define Z 1 */'])
def value(r,ns,d=0):
    k=r.randint(0,13)
    if k<4: return str(r.choice([0,1,2,3,7,10,255,'0x10','010','1u','2L','4294967296']))
    if k==4: return '('+value(r,ns,d+1)+r.choice(['+','-','*','|','<<',' == ',' && '])+value(r,ns,d+1)+')' if d<3 else '1'
    if k<8: return r.choice(ns)
    if k==8: return '-'+value(r,ns,d+1) if d<3 else '5'
    if k==9: return "'"+r.choice(['a','\\n','#','/'])+"'"
    if k==10: return ''
    if k==11: return '__LINE__'
    if k==12: return r.choice(['__COUNTER__','sizeof(int)','(int)1'])
    return '('+value(r,ns,d+1)+')' if d<3 else '6'
def mild_value(r,ns):
    k=r.randint(0,9)
    if k<4: return str(r.choice([0,1,2,3,7,10,255,'0x10','010','1u','2L','4294967296','-1','(-3)','(5)']))
    if k<7: return r.choice(ns)
    if k==7: return '('+r.choice(ns)+' + 1)'
    if k==8: return "'"+r.choice(['a','\\n','#','/'])+"'"
    return r.choice(['','"s"','"/*"','__LINE__','a b c','x+y',', ,','__VERSION__','"a" "b"'])
def mild_define(r,ns,seen):
    n=r.choice(ns); h='#'+blank(r)+'define'+blank(r,True)+n
    if n in seen:
        if r.random()<.5: return seen[n]
        h='#undef '+n+'\n'+h
    k=r.randint(0,19)
    if k<14: t=h+blank(r,True)+mild_value(r,ns)
    elif k==14: t=h
    elif k<18: t=h+'('+r.choice(['a) a','a) (a)+1','a) #a','a,b) a##b','a, ...) a __VA_ARGS__','...) __VA_ARGS__','a) a a','a...) a',') 1','a,b) b a'])
    else: t=h+blank(r,True)+'\\\n '+mild_value(r,ns)
    seen[n]=t if not t.startswith('#undef') else t.split('\n',1)[1]
    return t+comment(r)+blank(r)
def mild(r,ns,depth,st,seen):
    out=[]
    for _ in range(r.randint(1,14) if depth==0 else r.randint(0,5)):
        k=r.randint(0,29)
        if k<13: out.append(mild_define(r,ns,seen) if depth==0 else '#undef %s\n#define %s %s'%((lambda n:(n,n,mild_value(r,ns)))(r.choice(ns))))
        elif k<15: out.append('#'+blank(r)+'undef'+blank(r,True)+r.choice(ns)+comment(r))
        elif k<20 and depth<4:
            c=r.choice(['ifdef %s','ifndef %s','if defined %s','if defined(%s)','if !defined %s','if defined(%s) && 1','if !defined(%s) || 0'])%r.choice(ns)
            out.append('#'+blank(r)+c+comment(r)); out+=mild(r,ns,depth+1,st,seen)
            if r.random()<.25: out.append('#elif defined '+r.choice(ns)); out+=mild(r,ns,depth+1,st,seen)
            if r.random()<.4: out.append('#'+blank(r)+'else'+comment(r)); out+=mild(r,ns,depth+1,st,seen)
            out.append('#'+blank(r)+'endif'+comment(r))
        elif k<27:
            st[0]+=1; n=r.choice(ns); out.append('const char s%d[] = STR(%s);'%(st[0],r.choice([n,n+' '+r.choice(ns),n+'(1)',n+'(1,2)',n+' (3)','('+n+')'])))
        elif k==27: out.append('/* a comment\n   #define %s 9\n*/'%r.choice(ns))
        elif k==28 and st[1]: out.append('#include "h%d.h"'%r.randrange(st[1]))
        else: out.append(r.choice(['#','# /* */','int z%d;'%st[0],'#line 5','extern int q;','']))
    # what a conditional block did to a name isn't known here
    if depth==0: out=[l for l in out]
    return out
def define(r,ns):
    n=r.choice(ns); h='#'+blank(r)+'define'+blank(r,True)+n
    k=r.randint(0,19)
    if k<13: t=h+blank(r,True)+value(r,ns)
    elif k==13: t=h
    elif k<18:
        p=r.choice(['a','a, b','a,b,c','','a,a','a, ...','...','a b','1','a,','(a)']); body=r.choice(['a','(a)+1','#a','a##1','a b','1','a ## b','#','##a','a #b','__VA_ARGS__',value(r,ns)])
        t=h+'('+p+r.choice([')',')',')',')',' )',''])+blank(r)+body
    elif k==18: t=h+blank(r,True)+'\\\n '+value(r,ns)
    else: t=h+blank(r,True)+'"'+r.choice(['s','/*','//','\\"','#'])+'"'
    return t+comment(r)+blank(r)
def cond(r,ns,d=0):
    n=r.choice(ns); k=r.randint(0,11)
    if k<3: return 'defined '+n
    if k<5: return 'defined('+n+')'
    if k==5: return '!defined '+n
    if k==6: return n+r.choice([' == ',' > ','<=',' != '])+str(r.randint(0,3))
    if k==7: return n
    if k==8 and d<3: return cond(r,ns,d+1)+r.choice([' && ',' || '])+cond(r,ns,d+1)
    if k==9 and d<3: return '('+cond(r,ns,d+1)+')'
    if k==10: return n+'('+str(r.randint(0,3))+')'
    return str(r.randint(0,1))
def lines(r,ns,depth,st):
    out=[]
    for _ in range(r.randint(1,14) if depth==0 else r.randint(0,5)):
        k=r.randint(0,29)
        if k<13: out.append(define(r,ns))
        elif k<16: out.append('#'+blank(r)+'undef'+blank(r,True)+r.choice(ns)+comment(r))
        elif k<21 and depth<4:
            out.append('#'+blank(r)+r.choice(['ifdef '+r.choice(ns),'ifndef '+r.choice(ns),'if '+cond(r,ns)])+comment(r)); out+=lines(r,ns,depth+1,st)
            if r.random()<.25: out.append('#elif '+cond(r,ns)); out+=lines(r,ns,depth+1,st)
            if r.random()<.4: out.append('#'+blank(r)+'else'+comment(r)); out+=lines(r,ns,depth+1,st)
            out.append('#'+blank(r)+'endif'+comment(r))
        elif k<26:
            st[0]+=1; n=r.choice(ns); out.append(r.choice(['int v%d = %s;','int v%d = 0 %s;','int v%d = %s(1);','int v%d = %s(1,2);','enum { E%d = %s };','char v%d[] = { %s };','struct S%d { int %s; };','int f%d(int %s);','static const int v%d = %s + 0;'])%(st[0],n))
        elif k==26: out.append('')
        elif k==27: out.append('/* a comment\n   #define %s 9\n*/'%r.choice(ns))
        elif k==28 and st[1]: out.append('#include "h%d.h"'%r.randrange(st[1]))
        else: out.append(r.choice(['#pragma once','#','# /* */','int z%d;'%st[0],'#line 5','#error no' if r.random()<.1 else '','extern int q;']))
    return out
def gen_mild(s,d):
    r=random.Random(s); ns=[n for n in names(r) if n not in ('NULL','true','size','offsetof','EOF','errno','q')]; ns=ns or ['A']; os.makedirs(d,exist_ok=True); st=[0,0]; hs=r.randint(0,3)
    for h in range(hs):
        t='\n'.join(mild(r,ns,0,st,{}))+r.choice(['\n','\n',''])
        t='#ifndef H%d\n#define H%d\n'%(h,h)+t+'\n#endif\n'
        open(f'{d}/h{h}.h','w').write(t); st[1]=h+1
    t='#define STR_(...) #__VA_ARGS__\n#define STR(...) STR_(__VA_ARGS__)\n'+('#include "h0.h"\n' if hs and r.random()<.8 else ('#include <stddef.h>\n' if r.random()<.5 else ('#include <stdio.h>\n' if r.random()<.3 else '')))
    open(d+'/m.c','w').write(t+'\n'.join(mild(r,ns,0,st,{})+mild(r,ns,0,st,{}))+'\nint end;\n')
    return r.choice([[],['-w'],['-w'],['-std=c17'],['-std=gnu17','-DA','-DBARBAZ=2','-UFOO']])
def gen(s,d):
    if os.environ.get('MILD'): return gen_mild(s,d)
    r=random.Random(s); ns=names(r); os.makedirs(d,exist_ok=True); st=[0,0]; hs=r.randint(0,3)
    for h in range(hs):
        t='\n'.join(lines(r,ns,0,st))+r.choice(['\n','\n',''])
        if r.random()<.5: t='#ifndef H%d\n#define H%d\n'%(h,h)+t+'\n#endif\n'
        open(f'{d}/h{h}.h','w').write(t); st[1]=h+1
    t='#include "h0.h"\n' if hs and r.random()<.8 else ('#include <stddef.h>\n' if r.random()<.5 else ('#include <stdio.h>\n' if r.random()<.3 else ''))
    open(d+'/m.c','w').write(t+'\n'.join(lines(r,ns,0,st)+lines(r,ns,0,st))+'\nint end;\n')
    return r.choice([[],['-std=c17'],['-std=c99','-DFOO=1'],['-std=gnu17','-DA','-DBARBAZ=2','-UFOO'],['-w']])
def run(b,d,fl,o):
    p=f'{d}/{o}'
    if os.path.exists(p): os.unlink(p)
    try: q=subprocess.run([b]+fl+['-c','m.c','-o',o],cwd=d,capture_output=True,timeout=20)
    except subprocess.TimeoutExpired: return ('timeout','','')
    return q.returncode,q.stderr+q.stdout,hashlib.sha256(open(p,'rb').read()).hexdigest() if os.path.exists(p) else ''
def returns(s,d):
    # line ends of other kinds: alone, in front of a newline or behind it, in some of the files
    r=random.Random(s*7+1)
    if r.random()<float(os.environ.get('CR','.3')):
        for f in sorted(os.listdir(d)):
            if f.endswith(('.c','.h')) and r.random()<.8:
                b=open(d+'/'+f,'rb').read(); k=r.choice([(1,0,0),(0,1,0),(.1,0,0),(.05,.05,.02),(.02,.5,0),(.3,.3,.1)]); o=bytearray()
                for c in b:
                    if c==10:
                        x=r.random(); o+=b'\r' if x<k[0] else b'\r\n' if x<k[0]+k[1] else b'\n\r' if x<sum(k) else b'\n'
                    else: o.append(c)
                open(d+'/'+f,'wb').write(bytes(o))
def one(s):
    d=f'{D}/{s}'; fl=gen(s,d); returns(s,d); a=run(B,d,fl,'b.o'); b=run(N,d,fl,'n.o'); bad=a!=b
    if bad: shutil.rmtree(f'{D}/bad/{s}',ignore_errors=True); shutil.move(d,f'{D}/bad/{s}'); open(f'{D}/bad/{s}/flags','w').write(' '.join(fl))
    else: shutil.rmtree(d)
    return s,bad,a[0],a,b
with cf.ThreadPoolExecutor(jobs) as ex:
    n=ok=0; k=0; import collections,re; why=collections.Counter()
    for s,bad,rc,a,b in ex.map(one,range(seed,seed+count)):
        n+=1; ok+=rc==0; k+=bad
        if rc: why[re.sub(rb"^[^:]*:\d+: |'[^']*'",b'',a[1].split(b'\n')[0])[:70]]+=1
        if bad and k<=8: print(s,'B',a[0],a[1][:160],a[2][:8],'| NEW',b[0],b[1][:160],b[2][:8])
    print('%d programs, %d accepted by B, %d differ'%(n,ok,k))
    if os.environ.get('WHY'): print(why.most_common(12))
