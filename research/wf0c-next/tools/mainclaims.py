#!/usr/bin/env python3
# mainclaims.py MAIN HEAD: the mistakes of main that the pull request names, one small program each: what MAIN, HEAD and clang do
import subprocess,os,sys
W='/root/w'; d='/dev/shm/clm'; subprocess.run(['rm','-rf',d]); os.makedirs(d)
def sh(c,t=10):
    try: q=subprocess.run(['bash','-c',c],cwd=d,capture_output=True,text=True,timeout=t); return q.returncode,(q.stdout+q.stderr).strip()[:110].replace('\n',' / ')
    except subprocess.TimeoutExpired: return 'HANGS',''
P={ # name: (program that prints or returns, or 'refuse'/'compile')
'hidden longer (#6635)':'#define f(x) x\n#define g f(g2)\n#define g2 g(1)\n#define A(x) x\n#define B B2\n#define B2(x) A(B)(x)\nint printf(const char*,...);\n#define S_(...) #__VA_ARGS__\n#define S(...) S_(__VA_ARGS__)\n#define F(x) x G\n#define G F(2)\nint main(void){printf("%s\\n",S(A(F(1)) A(B)(3)));}',
'open call':'#define G(x) x\n#define F G(\nint main(void){return F 5 );}',
'own name beside empty ##':'#define P_(a,b) a##b\n#define P(a,b) P_(a,b)\nint X(int a) { return a; }\n#define X X(1)\n#define L(x) P(x,X)\nint main(void) { return L(); }',
'!!2 == 2':'int main(void){\n#if !!2 == 2\nreturn 1;\n#else\nreturn 0;\n#endif\n}','!1 + 1':'int main(void){\n#if !1 + 1\nreturn 1;\n#else\nreturn 0;\n#endif\n}',
'vector_size of typedefs':'typedef int d;int main(void){ typedef int V __attribute__((vector_size(16))); typedef int T; return sizeof(T); }',
'hang on [][0]':'long g[][0] = { 1 };','crash on a huge object':'int f(void) { static char g[0x7fffff00] = { ; } int h(void) { return 1; }',
'sizeof(a])':'int f(int *a) { return sizeof(a]); }','x = auto':'int f(int x) { x = auto; return x; }','h(float, 1)':'int h(int,int); int f(void) { return h(float, 1); }','a = T':'typedef int T; int f(int a) { a = T; return a; }',
'restrict on a function pointer':'int h(int a, int (*restrict p)(int)) { return a; }','too few arguments, dropped':'#define G(x, y) x\n#define D(x) 1\nint a = D(G(1));',
'a = {2, 2} for [1]':'char a[1] = {2, 2};','700 calls':'void t(const char*,const char*,const char*,const char*,const char*,const char*,int);\nvoid f(int a) {\n'+'  if (a) t("a","b","c","d","e","f",a);\n'*700+'}',
'valid: f(, )##x':'#define DROPS(a, b, c)\n#define ALL(x, y, z) DROPS(, , )##z\nconst int empty[] = { ALL(, , ) 4 };','valid: D1 ## 009':'#define C(a,b) a##b\n#define D1009 1\n#if C(D1,009)\nint a;\n#endif'}
C=os.popen('ls -d ~/.cache/buster/toolchain/*/llvm-23.1.4/bin/clang').read().split()[0]
for n,s in P.items():
    open(d+'/x.c','w').write(s+'\n'); run='int main' in s; o=[]
    for k,b in (('main',f'{W}/bin/{sys.argv[1]}/buster-cc'),('head',f'{W}/bin/{sys.argv[2]}/buster-cc'),('clang',C)):
        r=sh(f'ulimit -c 0; {b} -std=gnu17 -w -c x.c -o x.o'); 
        if run and r[0]==0: r=('runs',)+sh(f'{C} x.o -o x && ./x')
        elif r[0]==0 and '700' in n: r=('object',sh(f'printf "void t(const char*a,const char*b,const char*c,const char*d,const char*e,const char*f,int g){{static int n; n+=g; extern int s; s=n;}} int s; void f(int); int main(void){{f(1);return s!=700;}}" > m.c; {C} -w m.c x.o -o x && ./x'))
        o.append(f'{k}: {r}')
    print(n,'|',' | '.join(o))
