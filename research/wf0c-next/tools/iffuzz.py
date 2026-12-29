#!/usr/bin/env python3
# iffuzz.py BASE NEW COUNT SEED: random #if conditions, right and wrong ones, one file each: exit codes, messages and the taken arms of two builds
import re,random,subprocess,sys,os,concurrent.futures as cf
b,n,count,seed=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4]); D='/dev/shm/iff'; os.makedirs(D,exist_ok=True)
HEAD='''#define ZERO 0
#define ONE 1
#define BIG 201112L
#define HEX 0x10
#define UNS 5U
#define NEG -3
#define PAR (4)
#define EXPR ONE + 2
#define EMPTY
#define NAME ONE
#define CHAIN NAME
#define SELF SELF
#define STR "x"
#define F(a, b) ((ONE << 16) + 2 >= ((a) << 16) + (b))
#define G(x) G_ ## x
#define G_A 1
#define G_B 0
#define H(x) x
#define I() 1
#define V(...) __VA_ARGS__
#define HF(x) __has_feature (x)
#define LONGLONG 5000000000
#define OPEN (
#define a_name_that_is_longer_than_twenty_four_bytes 7
'''
def atom(r,d):
    k=r.random()
    if k<.22: return 'defined'+r.choice([' ','(',' (','  ( '])+'@'
    if k<.40: return r.choice(['ZERO','ONE','BIG','HEX','UNS','NEG','PAR','EXPR','EMPTY','NAME','CHAIN','SELF','STR','UNDEF','UNDEF2','LONGLONG','a_name_that_is_longer_than_twenty_four_bytes','F','OPEN','int','defined'])
    if k<.55: return r.choice(['0','1','2','7','00','010','0x1f','201112L','199901','5u','1.0','1e3','2147483647','2147483648','4294967296','18446744073709551615',"'a'",'08','1LL','0b1'])
    if k<.66: return r.choice(['F','F ','F  '])+'('+r.choice(['1','0','ONE','UNDEF'])+r.choice([',',', ',' , '])+r.choice(['2','3','(1)','ZERO'])+')'
    if k<.74: return r.choice(['G(A)','G (B)','G( C )','G(ONE)','H(1)','H(ZERO)','H((1))','I()','I( )','V(1)','V(1,2)','F(1)','G()','UNDEF(1)'])
    if k<.82: return r.choice(['__has_feature(modules)','__has_feature (c_alignas)','__building_module(X)','__has_attribute(__aligned__)','__has_attribute(foo)','__has_builtin(__builtin_expect)','__has_extension(gnu_asm)','HF(c_static_assert)','__has_feature(ONE)','__has_include(<stddef.h>)','__has_include_next(<nothere.h>)','__has_feature','__has_feature()','__has_c_attribute(x)'])
    if k<.93 and d<4: return '('+r.choice(['',' '])+expr(r,d+1)+r.choice(['',' '])+')'
    if k<.98: return '('+atom(r,9)+r.choice([' - ','-',' + ','+'])+atom(r,9)+')'
    return r.choice(['','(',')','#','$x','1 2','ONE ONE','\\\\','"s"','@','`','::'])
def rel(r,d):
    p=r.choice(['']*7+['!','! ','!!','-','~','+']); a=p+atom(r,d); k=r.random()
    if k<.30: a+=r.choice(['',' '])+r.choice(['==','!=','<','>','<=','>=','> =','= =','=','<<','>>','&','|','^','*','/','%'] if r.random()<.25 else ['==','!=','<','>','<=','>='])+r.choice(['',' '])+r.choice(['']*6+['-','!'])+atom(r,d)
    elif k<.38: a+=r.choice([' - ',' + ','-','+'])+atom(r,d)
    return a
def expr(r,d=0):
    e=rel(r,d)
    for _ in range(r.choice([0,0,1,1,1,2,3] if d else [0,0,1,1,2,3,6])): e+=r.choice(['',' ','  '])+r.choice(['&&','||'] if r.random()<.97 else ['& &','|','&','|||',','])+r.choice(['',' '])+rel(r,d)
    if r.random()<.05: e+=' ? '+rel(r,d)+' : '+rel(r,d)
    return e
def text(r):
    e=expr(r).replace('@','\0'); o=''
    for c in e:
        o+=r.choice(['ZERO','ONE','UNDEF','F','__STDC__','a_name_that_is_longer_than_twenty_four_bytes','x']) if c=='\0' else c
    i=0
    # close what `defined (` opened
    s='';d=False
    for j,c in enumerate(o): s+=c
    import re
    s=re.sub(r'defined(\s*)\((\s*)(\w+)',lambda m:'defined%s(%s%s%s'%(m.group(1),m.group(2),m.group(3),')' if r.random()<.98 else ''),s)
    if r.random()<.35:
        w=s.split(' '); q=''
        for x in w: q+=x+(r.choice([' ',' ',' \\\n ','\\\n ',' \\\n','\\\n',' \\\r\n ','\t']) if r.random()<.3 else ' ')
        s=q
    if r.random()<.12: s+=r.choice([' /* c */',' // c','/* a */ /* b */',' /* two\nlines */',' /* c */ x'])
    if r.random()<.04: k=r.randrange(len(s)+1); s=s[:k]+r.choice(['/* in */','\\\n','\v','\f','\x7f','\r'])+s[k:]
    return s
base_wrong=[]
def one(k):
    r=random.Random(seed*1000003+k); t=text(r); f=f'{D}/{seed}.{k}.c'
    body=HEAD+'#if '+t+'\nint taken = 1;\n#'+('elif '+text(r)+'\nint other = 2;\n#' if r.random()<.4 else '')+'else\nint taken = 0;\n#endif\n'+('#include <stddef.h>\n' if r.random()<.3 else '')
    open(f,'w',newline='').write(body); R=[]
    for x,o in ((b,'b'),(n,'n')):
        try: p=subprocess.run([x,'-c',f,'-o',f+'.'+o],capture_output=True,timeout=10); c=p.returncode; m=p.stderr
        except subprocess.TimeoutExpired: c=-99; m=b''
        R.append((c,m,open(f+'.'+o,'rb').read() if c==0 else b''))
        if os.path.exists(f+'.'+o): os.unlink(f+'.'+o)
    bad=R[0]!=R[1]
    if bad and R[1][0]==0:
        # clang decides
        def arms(o): d=subprocess.run(['llvm-objdump','-s','-j','.data','-j','.bss','-t',o],capture_output=True).stdout.decode(); return re.findall(r'(taken|other)$',d,re.M),re.findall(r'^ 0000 (\w+)',d,re.M)
        subprocess.run([n,'-c',f,'-o',f+'.n']); c=subprocess.run(['clang','-w','-c',f,'-o',f+'.c'],capture_output=True)
        if c.returncode==0 and arms(f+'.n')==arms(f+'.c'): bad=False; base_wrong.append(t)
    if not bad: os.unlink(f)
    return bad,f,t,R[0][:2],R[1][:2],R[0][0]
with cf.ThreadPoolExecutor(4) as ex:
    bad=ok=0
    for q in ex.map(one,range(count),chunksize=50):
        ok+=q[5]==0
        if q[0]:
            bad+=1
            if bad<=8: print(q[1],repr(q[2]),q[3][0],q[3][1][-120:],'|',q[4][0],q[4][1][-120:])
print('%d conditions, %d compiled, %d differ, %d where clang is with the new one'%(count,ok,bad,len(base_wrong)),base_wrong[:3])
