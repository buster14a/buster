#!/usr/bin/env python3
# ringfill.py DRIVER OUTDIR [STEP]: expressions that put many micro-ops in without an operand between them, each behind an expression that fills the ring to
# another height. DRIVER is a buster-wf, which reports an overflow; what the program prints is compared with clang's.
import sys,os,subprocess
drv,out=sys.argv[1:3]; step=int(sys.argv[3]) if len(sys.argv)>3 else 5
os.makedirs(out,exist_ok=True)
pre='''typedef unsigned u; typedef struct S S; struct S { S* n; u v; u b:5; int sb:7; double d; float f; long l; unsigned char c; short h; long double ld; S* q[3]; u arr[4]; _Bool t; };
typedef S (*FS)(S*); typedef u (*FU)(u);
static u id(u x) { return x; }
static FU fu(u x) { return x ? id : id; }
static S gs; static u g; static double gd; static long gl; static float gf; static unsigned char gc;
int printf(const char*, ...);
'''
D=60
def nest(open_,mid,close,d=D): return open_*d+mid+close*d
K={
 'par_add':nest('(a + ','a',')',56), 'par_mul':nest('(a * ','b',')',56), 'par_div':nest('(a / (1 + ','b','))',28), 'par_mod':nest('(a % (1 + ','b','))',28),
 'par_shl':nest('(a << (3 & ','b','))',28), 'par_cmp':nest('(a < ','b',')',56), 'par_and':nest('(a & ','b',')',56), 'land':nest('(a && ','b',')',58), 'lor':nest('(a || ','b',')',58),
 'mix_ll':nest('(a && (b || ','a','))',28), 'neg':'- '*58+'a', 'not':'!'*58+'a', 'bnot':'~'*58+'a', 'notneg':'!-'*29+'a', 'cast_c':'(u)(unsigned char)'*7+'a','cast_f':'(u)(float)(u)(double)'*3+'a',
 'assign':'a = b = '*28+'a', 'addas':'a += b -= '*28+'a', 'shlas':'a <<= b ^= '*20+'1', 'bf':'s->b = '*56+'a', 'bfadd':'s->b += '*56+'a', 'sbf':'s->sb -= '*56+'a', 'bool':'s->t = '*56+'a',
 'dbl':nest('(s->d + ','a',')',56), 'dblas':'s->d = s->f = '*28+'a', 'dbladd':'s->d += s->f -= '*28+'a', 'ld':nest('(s->ld * ','a',')',56), 'ldas':'s->ld += '*56+'a', 'chr':'s->c = s->h = '*28+'a',
 'chradd':'s->c += s->h -= '*28+'a', 'cond':nest('(a ? ','b',' : a)',56), 'cond2':'a ? '*28+'b'+' : a'*28, 'comma':nest('(a++, ','b',')',56), 'ptr':nest('*(&a + 0 * ','b',')',18),
 'idx':nest('s->arr[3 & ','a',']',30), 'mem':'s'+'->n'*900+'->v', 'memq':'s'+'->q[a & 1]'*400+'->v', 'dot':'(*s)'+'.n->q[b & 1][0]'*200+'.v', 'post':'s'+'->n'*300+'->v++ + a--', 'calls':'fu('*50+'a'+')(a) ? a : b'*0+')'*50+'(b)' if False else 'id('*50+'a'+')'*50,
 'mixpre':'!~-(u)'*12+'a', 'dblneg':'(u)-(-(-(double)'*7+'a'+')'*14, 'lng':nest('((long)a * ','gl',')',56), 'divs':nest('(-(int)a / (1 | ','b','))',28), 'fcmp':nest('(s->d < ','a',')',56), 'ldcmp':nest('(s->ld < ','a',')',56),
}
bad=0
only=sys.argv[4].split(',') if len(sys.argv)>4 else list(K)
for name,e in ((k,K[k]) for k in only):
    f=open(f'{out}/{name}.c','w'); f.write(pre); n=0
    for fill in range(0,260,step):
        # one expression: 'a + b' of an int pair is a load and an add, so this reaches the ring's end within the statement, one micro-op a step further
        f.write(f'static u f{n}(u a, u b, S* s)\n{{\n    u r = 0;\n'+'    r += a * 3 + b; r += a * 3 + b; r += a * 3 + b; r += a * 3 + b;\n'*290)
        f.write('    r ^= '+'a ^ b ^ '*(560+fill//2)+('~' if fill&1 else '')+f'(u)({e});\n    return r + a * 7 + b;\n}}\n'); n+=1
    f.write('int main(void)\n{\n    static S t[3]; for (int i = 0; i < 3; i += 1) { t[i].n = &t[(i + 1) % 3]; t[i].v = i * 9u + 3; t[i].q[0] = &t[2 - i]; t[i].q[1] = &t[i]; t[i].q[2] = t; t[i].arr[2] = 3u + i; }\n    gl = 5;\n')
    for i in range(n): f.write(f'    printf("%u ", f{i}({i%5+1}u, {i%7+2}u, &t[{i%3}]));\n')
    f.write('    printf("%u %u %g %Lg\\n", t[0].v, t[1].b, t[2].d, t[0].ld);\n    return 0;\n}\n'); f.close()
    p=f'{out}/{name}'
    r=subprocess.run([drv,'-w','-c',p+'.c','-o',p+'.o'],capture_output=True,text=True)
    c=subprocess.run(['clang','-w','-O0','-fbracket-depth=2000',p+'.c','-o',p+'.want'],capture_output=True,text=True)
    if c.returncode: print(name,'clang refuses:',c.stderr[:200]); continue
    if r.returncode: print(name,'REFUSED:',r.stderr.strip()[:160]); bad+=1; continue
    subprocess.run(['clang',p+'.o','-o',p+'.got'],check=True)
    a=subprocess.run([p+'.got'],capture_output=True); b=subprocess.run([p+'.want'],capture_output=True)
    if (a.stdout,a.returncode)!=(b.stdout,b.returncode): print(name,'DIFFERS',a.returncode,b.returncode,a.stdout[:60],b.stdout[:60]); bad+=1
print(len(only),'kinds',bad,'bad')
