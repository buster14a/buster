#!/usr/bin/env python3
# planrules.py PRINTER COUNTER: a small macro for each rule that leaves a text without a plan when it is read again, and one next to it that keeps its plan. PRINTER is a build
# with hook.py's patch, whose tokens have to be clang's in each case, COUNTER one with plancount.py's, which says how many plans were given up. Section 26 of macros.md has the rules.
import os,re,subprocess,sys,tempfile
W=os.environ.get('WF0C','/root/wf0c')+'/bin/'; T=tempfile.mkdtemp(dir='/dev/shm')+'/'; N,C=sys.argv[1:3]; bad=0
H='''#define CAT(a,b) a##b
#define CALL(f,x) f(x)
#define CAT2(a,b) CAT(a,b)
#define NAME_X(x) [x]
#define NAME_Y(x,y) y
#define NAME_S(x) #x
#define NAME_P(x) x##1
#define NAME_2(x) x, x
#define I(x) x
#define D(x)
#define J(x) I(x)
#define K I
#define M(x) (x)
#define H(x) h
#define F(x) H(1) x
#define E1 7
#define R )
#define P , 5
#define LONG %s
''' % ' '.join(str(i%10) for i in range(140))
L=[('plan','made name','CAT(NAME_,X)(3)',''),('plan','from an argument','CALL(CALL,NAME_X)',''),('plan','I leaves a name','I(NAME_X)(3)',''),
('none','in doubt','F(H)(2)',''),('plan','no doubt','I(H)(2)',''),
('none','comma in what replaces it','CAT(NAME_,2)(3)',''),('none','came before','I(J)(3)',''),('plan','not before','I(M)(3)',''),('plan','hidden','I(I)(3)',''),('none','alias that came before','K(CAT(K,)(3))',''),
('none','callee has #','CAT(NAME_,S)(q)',''),('none','callee has ##','CAT(NAME_,P)(q)',''),
('none','## between the parentheses','CAT(NAME_,X)(v##1)','v'),('none','__LINE__ between them','CAT(NAME_,X)(__LINE__)',''),('none','called parameter between them','CAT(NAME_,X)(v(1))','v'),
('none','dropped argument with a made name','CALL(D,CAT(E,1))',''),('none','dropped with a call','CALL(D,CAT(NAME_,X)(1))',''),('plan','dropped without','CAT(D,)(3)',''),
('none','long object-like','CAT(LON,G)',''),
('none','left at the end','CAT(NAME_,X)',''),('none','in front of a parameter','CAT(NAME_,X) v','v'),
('none','macro with a comma behind a made name','CAT(NAME_,X)(4 P)',''),('none','macro ) behind a call','I(NAME_X)(4 R',''),('none','parameter is called','I(v)(3)','v'),
('none','dropped argument that ends the call','(CALL(D,CAT(R,))',''),('none','operand that is still to be called','CAT2(I(H)(1),2)',''),('plan','operand that is complete','CAT2(I(q),2)',''),('none','made name beside a hidden one','I(CAT(I,)(1))',''),('none','object with a comma, not in a call','CAT(NAME_,X)(3) P',''),('none','an object behind it in brackets','CAT(NAME_,X)(3) (4 P)',''),('plan','an object without a comma','CAT(NAME_,X)(E1)',''),('plan','a parameter that is called alone','v(3)','v')]
for want,what,text,par in L:
    d='#define A%s %s\n'%('(v)' if par else '',text); use='A(NAME_X)' if par else 'A'
    if text in('CAT(NAME_,X)',): use='A (1)'
    if text.endswith('4 R'): use='A )'
    if 'NAME_,X) v' in text: use='A((1))'
    s=H+d+use+' ;\n'; open(T+'q.c','w').write(s)
    e=subprocess.run(['clang','-E','-P','-w','q.c'],cwd=T,capture_output=True); open(T+'qe.c','wb').write(e.stdout)
    t=lambda f: re.sub(rb'@\d+',b'',subprocess.run([W+N+'/buster-cc','-w','-c',f],cwd=T,capture_output=True).stdout).split()
    p=subprocess.run([W+C+'/buster-cc','-w','-c','q.c','-o','q.o'],cwd=T,capture_output=True).stderr; m=re.search(rb'plans (\d+), without (\d+), for one use (\d+), second readings (\d+)',p)
    # Such a use is no declaration, so the unit is refused and read twice: each count is there two times.
    r='same' if not e.returncode and t('q.c')==t('qe.c') else 'DIFFERENT'; got='none' if int(m.group(2)) else 'plan'; ok=r=='same' and got==want; bad+=not ok
    print('%-9s %-5s %-40s %-24s clang %s'%('right' if ok else 'NOT RIGHT',got,what,text,r))
subprocess.run(['rm','-r',T]); print(len(L),'macros,',bad,'not right'); sys.exit(1 if bad or not L else 0)
