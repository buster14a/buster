#!/usr/bin/env python3
# namefuzz.py BASE NEW COUNT SEED: programs about names: lengths around 8, 24, 32, 56, 64, 255 and 4095, names that differ in one byte, UTF-8, UCNs, `$`,
# keywords as macros, #define, #undef, #ifdef, stringizing, pasting; exit codes, messages and objects of two builds. BATCH=N: N files a process.
# SECONDS_MAX: ends after that. FLAGS: more options for both; NEWFLAGS: for NEW alone. A base of `-` asks only whether NEW reports something (a sanitizer build).
# Left out, as main is wrong there: a macro with 25 bytes or more in its name for __LINE__, and in a batch keywords as macros.
import random,sys,os,collections,subprocess,re,concurrent.futures as cf
W='/dev/shm/namefuzz'; KW='int char long unsigned static const struct if else while for return sizeof typeof __typeof__ asm __asm__ inline __inline __extension__ _Bool __attribute__ __builtin_expect __builtin_offsetof __func__ __real__ __imag __complex__ _Atomic __float128 _Float128 __signed__ __volatile__ __thread'.split()
PRE='__FILE__ __LINE__ __COUNTER__ __STDC_VERSION__ __INT_MAX__ __CHAR_BIT__ __x86_64__ __GNUC__ __BASE_FILE__ __INCLUDE_LEVEL__ __SIZEOF_LONG__ __DATE__ linux unix __linux__ NULL main printf memcpy strlen __builtin_memcpy __builtin_strlen'.split()
LEN=[1,2,3,7,8,9,10,15,16,17,23,24,25,26,31,32,33,40,55,56,57,58,63,64,65,66,100,127,128,129,254,255,256,257,300]
A='abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_'
UT=['é','ß','ñ','Ω','あ','中','𝒳','\\u00e9','\\u03a9','\\U0001d4b3','$']
def name(r,base):
    k=r.random()
    if base and k<.45: # like one that is there but for a byte
        b=r.choice(base); m=r.random()
        if m<.5 and len(b)>1: i=r.choice([len(b)-1,len(b)-1,r.randrange(1,len(b)),min(8,len(b)-1),min(24,len(b)-1),min(56,len(b)-1)]); c=b[:i]+r.choice(A)+b[i+1:]
        elif m<.75: c=b+r.choice(A)
        else: c=b[:max(1,len(b)-r.choice([1,1,2,8]))]
        return c if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',c) else 'x'+b
    n=r.choice(LEN) if k<.97 else r.choice([1000,4094,4095,4096,5000])
    s=r.choice(A[:52])+''.join(r.choice(A) for _ in range(n-1))
    if r.random()<.0005:
        u=r.choice(UT); i=r.choice([0,0,1,len(s)//2,len(s)]); s=s[:i]+u+s[i:]
    return s
def prog(r):
    o=[]; N=[]; V=['1']; used=set(); M={}; q=0; wild=r.random()<.12
    def fresh():
        for _ in range(6):
            n=name(r,N)
            if (n not in used and n not in M and n not in KW and n not in PRE) or r.random()<.002: break
        return n
    for _ in range(r.randrange(5,r.choice([20,60,400,1200]))):
        k=r.random(); q+=1
        if k<.50:
            n=fresh()
            if n in used: continue
            t=r.randrange(9); N.append(n); used.add(n)
            if t in (0,1,2): o.append(['int %s;','extern long %s;','static int %s = 3;'][t]%n); V.append(n)
            elif t==3: o.append('typedef int %s; %s w%d_;'%(n,n,q))
            elif t==4: o.append('struct %s { int %s; } s%d_; int g%d_(void) { struct %s z = { 1 }; return s%d_.%s + z.%s; }'%(n,n,q,q,n,q,n,n))
            elif t==5: o.append('enum { %s = %d };'%(n,r.randrange(99))); V.append(n)
            elif t==6: o.append('int %s(int); int h%d_(void) { return %s(%d); }'%(n,q,n,q))
            elif t==7: o.append('int f%d_(int %s) { return %s * 2; }'%(q,n,n)); used.discard(n)
            else: o.append('int l%d_(void) { goto %s; %s: return 0; }'%(q,n,n)); used.discard(n)
        elif k<.66:
            n=fresh() if r.random()<.85 or not M else r.choice(list(M))
            if n in used: continue
            N.append(n); M[n]=1; b=r.choice([str(r.randrange(999)),'','(1 + %s)'%r.choice(V),'__LINE__' if len(n)<25 else '7','"%s"'%n,'int']); o.append(('#undef %s\n'%n if r.random()<.9 else '')+'#define %s %s'%(n,b))
            if b not in ('','int') and b[0]!='"': V.append(n)
        elif k<.69 and M: n=r.choice(list(M)); del M[n]; o.append('#undef %s'%n); V=[v for v in V if v!=n]; used.add(n) if any('(1 + %s)'%n in x for x in o) else None
        elif k<.76: x=r.choice(N+PRE+KW); o.append(r.choice(['#ifdef %s','#ifndef %s','#if defined(%s)','#if !defined %s'])%x+'\nint i%d_ = %d;\n#else\nint e%d_;\n#endif'%(q,r.randrange(99),q))
        elif k<.78 and os.environ.get('BATCH','1')!='1': continue
        elif k<.78: w=r.choice(KW); o.append('#define %s %s\nint d%d_;\n#undef %s'%(w,r.choice([w,'',r.choice(KW),'__extension__']),q,w))
        elif k<.80: o.append('__extension__ typedef long T%d_; int k%d_ = sizeof(%s);'%(q,q,r.choice(['int','__LINE__','__FILE__','char','long','__INT_MAX__','__COUNTER__'])))
        elif k<.84:
            n=fresh(); z=r.choice(['1','_z','abcdefgh','x'*r.randrange(1,60)])
            if n+z in used or n+z in M: continue
            o.append('#undef S_\n#undef P_\n#define S_(x) #x\n#define P_(a, b) a##b\nconst char *s%d_ = S_(%s);\nint P_(%s, %s);'%(q,n,n,z)); N.append(n+z); used.add(n+z)
        elif k<.97: o.append('int u%d_(void) { return %s + %s; }'%(q,r.choice(V),r.choice(V)))
        else: o.append('int a%d_(void) { int t[] = { %s }; return t[1]; }'%(q,', '.join(r.choice(V) for _ in range(20))))
        if wild and r.random()<.05: o.append(r.choice(['int %s = %s;','%s %s;','typedef %s %s;'])%(r.choice(N+KW+['1']),r.choice(N+['1'])))
    t='\n'.join(o); return t if r.random()<.5 else t+'\n' if r.random()<.8 else t+' '+r.choice(N+['int'])
def run(b,fl,fs,o):
    import shutil; shutil.rmtree(o,ignore_errors=True); os.makedirs(o); r=subprocess.run([b]+fl+['-c']+fs+(['-o',o+'/o.o'] if len(fs)==1 else []),cwd=o,capture_output=True)
    return r.returncode,r.stderr+r.stdout,[(f,open(o+'/'+f,'rb').read()) for f in sorted(os.listdir(o))]
def one(a):
    B,N,i,nb,F1,F2=a; r=random.Random(i); d='%s/%d'%(W,os.getpid()); os.makedirs(d,exist_ok=True); fs=[]
    for j in range(nb): open('%s/t%d.c'%(d,j),'w',encoding='utf-8',newline='').write(prog(r)); fs.append('%s/t%d.c'%(d,j))
    b=run(N,F1+F2,fs,d+'/b')
    if B=='-': bad=b[0]<0 or b'Sanitizer' in b[1] or b'runtime error' in b[1]; a=b
    else: a=run(B,F1,fs,d+'/a'); bad=a!=b
    if bad:
        k='%s/diff/%d'%(W,i); os.makedirs(k,exist_ok=True); [open('%s/t%d.c'%(k,j),'wb').write(open(f,'rb').read()) for j,f in enumerate(fs)]
        return (i,a[0],b[0],(a[1] if a[1]!=b[1] else b'objects')[:150],b[1][:250],k)
    return 'ok' if a[0]==0 else 'refused' if a[0]>0 else 'crash of both'
if __name__=='__main__':
    B,N=[x if x=='-' or '/' in x else os.environ.get('WF0C','')+'/bin/%s/buster-cc'%x for x in sys.argv[1:3]]; n,s=int(sys.argv[3]),int(sys.argv[4]); C=collections.Counter(); nb=int(os.environ.get('BATCH','1'))
    F1,F2=os.environ.get('FLAGS','').split(),os.environ.get('NEWFLAGS','').split(); os.makedirs(W+'/diff',exist_ok=True)
    import time; end=time.time()+float(os.environ.get('SECONDS_MAX','1e9')); x=cf.ProcessPoolExecutor(int(os.environ.get('JOBS','4'))); at=0
    while at<n and time.time()<end:
        m=min(n-at,40)
        for v in x.map(one,[(B,N,s*1000000+i,nb,F1,F2) for i in range(at,at+m)],chunksize=5):
            if isinstance(v,tuple):
                C['DIFFERENT']+=1
                if C['DIFFERENT']<6: print(v,flush=True)
            else: C[v]+=1
        at+=m
    x.shutdown(); print(sys.argv[2],F1,F2,'batches of %d'%nb if nb>1 else '',dict(C),'of %d asked'%n,flush=True)
