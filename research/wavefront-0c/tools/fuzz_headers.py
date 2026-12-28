#!/usr/bin/env python3
# fuzz_headers.py NEW BASE SEED COUNT: random headers and units. Each unit alone by BASE, then all as one batch by NEW, with headers on demand and in full:
# the same objects, and the messages and exit codes of BASE's batch.
import sys,os,random,subprocess,shutil
new,base,seed,count=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4])
root=f'/dev/shm/fzh.{seed}'
KS=('structs','enums','funcs','inl','macs','fmacs','objs','tdefs')
class G:
    def __init__(s,r):
        s.r=r; s.n=0; s.types=['int','long','unsigned','char','short','unsigned long']
        for k in KS: setattr(s,k,[])
    def enter(s,seen):
        for k in KS: setattr(s,k,[x for v in seen for x in v[k]])
        for k in KS: setattr(s,k,list(dict.fromkeys(getattr(s,k))))
    def view(s): return {k:list(getattr(s,k)) for k in KS}
    def id(s,p): s.n+=1; return f'{p}{s.n}'
    def ty(s): 
        r=s.r; k=r.random()
        if k<.45 and s.tdefs: return r.choice(s.tdefs)
        if k<.55 and s.structs: return 'struct '+r.choice(s.structs)+' *'
        return r.choice(s.types)
    def attr(s):
        return s.r.choice(['','','','',' __attribute__((__nothrow__))',' __attribute__((__visibility__("hidden")))',' __attribute__((__nothrow__, __leaf__)) __attribute__((__pure__))'])
    def decl(s,local):
        r=s.r; k=r.random(); o=[]
        if k<.16:
            t=s.id('T'); o.append(f'typedef {s.ty()} {t};'); s.tdefs.append(t)
        elif k<.20:
            t=s.id('T'); o.append(f'typedef {s.ty()} (*{t})({s.ty()}, int);'); s.tdefs.append(t) if r.random()<.0 else None
        elif k<.32:
            n=s.id('S'); f=''.join(f' {s.ty()} m{i};' for i in range(r.randint(1,5))); 
            if r.random()<.3: n2=s.id('N'); f+=f' struct {n2} {{ int q; }} in;'
            if r.random()<.2: e=s.id('E'); f+=f' enum {{ {e} = {r.randint(1,90)} }} ee;'; s.enums.append(e)
            if r.random()<.3 and s.structs: f+=f' struct {r.choice(s.structs)} *lnk;'
            o.append(f'struct {n} {{{f} }}{r.choice(["",""," __attribute__((packed))"])};'); s.structs.append(n)
            if r.random()<.4: t=s.id('T'); o.append(f'typedef struct {n} {t};')
        elif k<.36:
            n=s.id('S'); o.append(f'struct {n};'); 
            if r.random()<.7: o.append(f'extern struct {n} *{s.id("g")};'); 
            if r.random()<.6: o.append(f'int {s.id("f")}(struct {n} *);'); 
            if r.random()<.7: o.append(f'struct {n} {{ int m0; long m1; }};'); s.structs.append(n)
        elif k<.44:
            a=[s.id('E') for _ in range(r.randint(1,4))]; o.append(f'enum {r.choice(["",s.id("En")])} {{ '+', '.join(x+(f' = {r.randint(0,99)}' if r.random()<.5 else '') for x in a)+' };'); s.enums+=a
        elif k<.62:
            f=s.id('f'); n=r.randint(0,3); lab=f' __asm__("{f}_x")' if r.random()<.08 else ''
            o.append(f'{r.choice(["","extern ","extern "])}{s.ty()} {f}({", ".join(s.ty()+r.choice([""," p%d"%i]) for i in range(n)) or "void"}){lab}{s.attr()};'); s.funcs.append((f,n))
        elif k<.68:
            g=s.id('g'); o.append(f'extern {s.ty()} {g}{r.choice(["","","[]","[4]"])};'); s.objs.append(g)
        elif k<.76:
            f=s.id('i'); e='a'
            if s.inl and r.random()<.5: e+=f' + {r.choice(s.inl)}(a)'
            if s.enums and r.random()<.4: e+=' + '+r.choice(s.enums)
            if s.funcs and r.random()<.3: fn,n=r.choice(s.funcs); e+=f' + (int)(long){fn}({", ".join("0" for _ in range(n))})'
            o.append(f'static {r.choice(["inline","__inline","__inline__"])} int {f}(int a){r.choice([""," "])}{{ return (int)({e}); }}'); s.inl.append(f)
        elif k<.90:
            m=s.id('M')
            if r.random()<.35: o.append(f'#define {m}(x) {r.choice(["((x) + 1)","((x) * 2 + "+(r.choice(s.macs) if s.macs else "3")+")","(x)"])}'); s.fmacs.append(m)
            else: o.append(f'#define {m} {r.choice([str(r.randint(0,999)),"("+(r.choice(s.macs) if s.macs else "7")+" + 1)", "0x%xL"%r.randint(1,1<<40), "%d.5"%r.randint(0,9)] if r.random()<.93 else ["__LINE__"])}'); s.macs.append(m)
        elif k<.94 and s.macs:
            m=r.choice(s.macs); o.append(f'#undef {m}\n#define {m} {r.randint(0,99)}')
        elif k<.97:
            o.append(f'#define SH {r.choice(["5","5","6"])}') if r.random()<.5 else o.append(f'typedef int Tsame;')
        else:
            o.append(r.choice([f'_Static_assert(sizeof(int) == 4, "x");', f'static const int {s.id("c")} = 3;', f'int {s.id("tent")};', ';']))
        return o
def cond_header(r,g):
    names=[]; o=['#define _Ad long','#define ENDI 1234']
    for i in range(r.randint(8,14)):
        n=f'ct{i}'; names.append(n); b=r.choice(['typedef unsigned _Ad %s;','typedef int %s;','typedef struct { long _a; } %s;','typedef struct tag_%s *%%s;'%n])
        o+=['#if defined(__NEED_%s) && !defined(__DEFINED_%s)'%(n,n),b%n,'#define __DEFINED_%s'%n,'#endif','']
    if r.random()<.5: o+=['#ifdef __cplusplus','#if defined(__NEED_ctz) && !defined(__DEFINED_ctz)','typedef long ctz;','#define __DEFINED_ctz','#endif','#else','#if defined(__NEED_ctz) && !defined(__DEFINED_ctz)','typedef struct ztag *ctz;','#define __DEFINED_ctz','#endif','#endif']; names.append('ctz')
    if r.random()<.7: o.append('#undef _Ad')
    return names,'\n'.join(o)+'\n'
def shared(r,g):
    # names that every header may define, undefine and test: what an include did to them shows behind it
    x=f'X{r.randint(0,3)}'; k=r.random()
    if k<.3: return [f'#undef {x}',f'#define {x} {r.randint(0,6)}']
    if k<.4: return [f'#undef {x}']
    if k<.5: return [f'#ifndef {x}',f'#define {x} {r.randint(0,6)}','#endif']
    if k<.6: y=f'X{r.randint(0,3)}'; return [f'#ifdef {y}',f'#undef {x}',f'#define {x} {r.randint(0,6)}','#endif']
    c=r.choice([f'#ifdef {x}',f'#ifndef {x}',f'#if {x} + 0 > 3',f'#if defined({x}) && {x} == {r.randint(0,6)}',f'#if !defined {x} || {x} + 1 > 4'])
    n=g.id('sh'); return [c,f'static const int {n} = 1;',f'enum {{ {n}_e = {r.randint(1,9)} }};','#else',f'extern int {n}_f(void);',f'enum {{ {n}_e = {r.randint(10,19)} }};','#endif',f'static inline int {n}_g(void) {{ return {n}_e; }}']+(g.enums.append(n+'_e') or [])
def make(d,r):
    os.makedirs(d); os.makedirs(d+'/sub'); g=G(r); H=[]; V={}; nh=r.randint(3,11); cn,ct=cond_header(r,g); open(d+'/ct.h','w').write(ct); info=[]
    for i in range(4):
        x=f'X{r.randint(0,3)}'; y=f'X{r.randint(0,3)}'; f=r.choice(['FEAT_A','FEAT_B','FEAT_C',y])
        open(f'{d}/x{i}.h','w').write(r.choice([f'#ifdef {f}\n#undef {x}\n#define {x} {r.randint(0,6)}\n#endif\n',f'#ifndef {f}\n#undef {x}\n#endif\n',f'#undef {x}\n#define {x} {y}\n',f'#if {y} + 0 > 2\n#undef {x}\n#define {x} {r.randint(0,6)}\n#else\n#undef {x}\n#endif\n']))
    for h in range(nh):
        name=(r.choice(['','','sub/']))+f'h{h}.h'; b=[]; guard=r.random()
        if guard<.1: b.append('#pragma once')
        elif guard<.85: b+=[f'#ifndef _H{h}',f'#define _H{h}']
        inc=[r.choice(H) for _ in range(r.randint(0,3)) if H and r.random()<.7]; g.enter([V[x] for x in inc])
        for x in inc:
            if True:
                b.append(f'#include <{x}>' if r.random()<.6 else f'#include "{os.path.relpath(x,os.path.dirname(name) or ".")}"')
        if r.random()<.45:
            use=r.sample(cn,r.randint(1,min(5,len(cn)))); b+=[f'#define __NEED_{x}' for x in use]+['#include <ct.h>']; b+=[f'{x} *{g.id("fc")}({x} a);' for x in use if r.random()<.8]
            b+=[f'extern {x} {g.id("gc")};' for x in use if r.random()<.3]
        for _ in range(r.randint(2,14)):
            if r.random()<.14: b+=shared(r,g); continue
            if r.random()<.08:
                # an include in the middle, often of a header without a guard that only changes the shared names
                if r.random()<.6 or not H: b.append(f'#include <x{r.randint(0,3)}.h>'); continue
                x=r.choice(H); inc.append(x); b.append(f'#include <{x}>'); keep=g.view(); g.enter([keep,V[x]]); continue
            if r.random()<.12:
                f=r.choice(['FEAT_A','FEAT_B','FEAT_C']); keep=g.view(); b.append(f'#if{r.choice(["def","ndef"])} {f}'); b+=g.decl(False)
                if r.random()<.4:
                    for k in KS: setattr(g,k,list(keep[k]))
                    b.append('#else'); b+=g.decl(False)
                b.append('#endif')
                for k in KS: setattr(g,k,list(keep[k]))
            elif r.random()<.08 and (g.macs or g.fmacs):
                m=r.choice(g.macs) if g.macs else 'NOPE'; keep=g.view()
                b.append(r.choice([f'#ifdef {m}',f'#ifndef {m}',f'#if defined({m}) && !defined(FEAT_A)',f'#if defined {m} || defined FEAT_B']+([f'#if {r.choice(g.fmacs)}(3) > 5',f'#if {r.choice(g.fmacs)}({m}0) == 0'] if g.fmacs else [])))
                b+=g.decl(False); b.append('#endif')
                for k in KS: setattr(g,k,list(keep[k]))
            else: b+=g.decl(False)
        if r.random()<.03: b.append(r.choice(['typedef undefined_t bad1;','undefined_t bad2(void);','int bad3(','struct { int a','#error stop','#if 1']))
        if .1<=guard<.85: b.append('#endif')
        open(d+'/'+name,'w').write('\n'.join(b)+'\n'); H.append(name); V[name]=g.view()
    os.makedirs(d+'/nx')
    if H and r.random()<.4:
        for x in r.sample(H,r.randint(1,len(H))):
            if '/' not in x: open(d+'/nx/'+x,'w').write(f'#ifndef _NX{x[1:-2]}\n#define _NX{x[1:-2]}\n{r.choice(["","typedef long nxt;","#define NXM 4"])}\n#include_next <{x}>\n#endif\n')
    U=[]
    for u in range(r.randint(4,16)):
        b=[]; 
        for f in ('FEAT_A','FEAT_B','FEAT_C'):
            if r.random()<.18: b.append(f'#define {f}'+r.choice([' 1','']))
        for i in range(4):
            if r.random()<.2: b.append(f'#define X{i} {r.randint(0,6)}')
        if r.random()<.1: b.append(f'typedef int own{u};')
        inc=r.sample(H,r.randint(0,min(5,len(H))))
        for x in inc: b.append(f'#include <{x}>' if r.random()<.7 else f'#include "{x}"'); 
        if inc and r.random()<.2: x=r.choice(H); inc.append(x); b.append(f'#define LATE{u} 1'); b.append(f'#include <{x}>')
        g.enter([V[x] for x in inc])
        if r.random()<.1: b+=[f'#define __NEED_{r.choice(cn)}','#include <ct.h>']
        def E():
            k=r.random()
            if k<.2 and g.enums: return r.choice(g.enums)
            if k<.4 and g.macs: return '(int)('+r.choice(g.macs)+')'
            if k<.5 and g.fmacs: return f'(int)({r.choice(g.fmacs)}({r.randint(1,9)}))'
            if k<.7 and g.inl: return f'{r.choice(g.inl)}({r.randint(1,9)})'
            if k<.85 and g.funcs: f,n=r.choice(g.funcs); return f'(int)(long){f}({", ".join("0" for _ in range(n))})'
            if k<.9 and g.structs: return f'(int)sizeof(struct {r.choice(g.structs)})'
            if k<.95 and g.tdefs: return f'(int)sizeof({r.choice(g.tdefs)})'
            return str(r.randint(0,99))
        # only names that exist in the unit's headers compile; a wrong one is an error in both, which ends the batch: keep those rare by checking with ifdefs of visibility
        body=[]
        for _ in range(r.randint(0,7)): body.append(E())
        if g.macs and r.random()<.2: m=r.choice(g.macs); b.append(f'#undef {m}'); b.append(f'#define {m} {r.randint(0,9)}') if r.random()<.8 else None
        if g.macs and r.random()<.1: b.append(f'#define {r.choice(g.macs)} {r.randint(0,9)}')
        if g.macs and r.random()<.2: m=r.choice(g.macs); b+= [f'#ifdef {m}',f'int have{u} = 1;','#else',f'int have{u} = 2;','#endif']
        if g.macs and r.random()<.25:
            m=r.choice(g.macs); k=r.randint(1,len(m)-1); b.append('#define PASTE(a,b) a##b\n#define STR1(a) #a\n#define STR(a) STR1(a)'); body.append(f'(int)PASTE({m[:k]},{m[k:]})' if not m[k:][0].isdigit() or True else '0'); b.append(f'const char *st{u} = STR({m});')
        if inc and r.random()<.15:
            b.append(f'int early{u}(int q) {{ return q + {E()}; }}'); x=r.choice(H); b.append(f'#include <{x}>'); g.enter([V[y] for y in inc+[x]]); body.append(E())
        b.append(f'int unit{u}(int z)\n{{\n    int r = z;')
        for e in body: b.append(f'    r += {e};')
        if r.random()<.15: b.append('    char bf[64], bg[64]; __builtin_memcpy(bf, bg, 64); r += bf[z & 63];')
        b.append('    return r;\n}')
        if r.random()<.15: b.append(f'int al{u}(int) __attribute__((alias("unit{u}")));')
        if r.random()<.1 and g.inl: b.append(f'int ial{u}(int) __attribute__((alias("{r.choice(g.inl)}")));')
        p=d+f'/u{u}.c'; open(p,'w').write('\n'.join(b)+'\n'); U.append(p)
    return U,H
def run(bin,d,U,out,extra=()):
    os.makedirs(out); r=subprocess.run([bin,'-c','-std=gnu17','-nostdinc',f'-I{d}/nx',f'-I{d}',f'-I{d}/sub',*extra,*U],cwd=out,capture_output=True)
    return r.returncode,r.stderr.replace(out.encode(),b'OUT')
bad=0; okunits=0; fails=0; basewrong=0
for i in range(count):
    r=random.Random(seed*1000003+i); d=f'{root}/{i}'; shutil.rmtree(d,ignore_errors=True); U,H=make(d,r)
    # drop the units that the base refuses alone, but for a few: errors are part of the test
    good=[]; alone={}
    for u in U:
        rc,_=run(base,d,[u],d+'/t'); o=os.path.basename(u)[:-1]+'o'
        if rc==0: alone[o]=open(d+'/t/'+o,'rb').read()
        shutil.rmtree(d+'/t')
        if rc==0 or r.random()<.04: good.append(u)
    if len(good)<2: shutil.rmtree(d); continue
    a=run(base,d,good,d+'/a'); fa=sorted(os.listdir(d+'/a')); okunits+=len(fa); fails+=a[0]!=0; wrong=False
    basewrong+=sum(open(f'{d}/a/{f}','rb').read()!=alone.get(f) for f in fa)
    for mode,extra in (('b',()),('c',('--no-demand',)),('d',('-MD',))):
        b=run(new,d,good,f'{d}/{mode}',extra); fb=sorted(x for x in os.listdir(f'{d}/{mode}') if x.endswith('.o'))
        diff=[f for f in fb if open(f'{d}/{mode}/{f}','rb').read()!=alone.get(f)]
        if a!=b or fa!=fb or diff:
            wrong=True; print(f'case {seed}/{i} {mode}: exit {a[0]}/{b[0]} objects {len(fa)}/{len(fb)} differ from alone {diff[:4]}\n   base {a[1][:160]}\n   new  {b[1][:160]}\n   units {" ".join(os.path.basename(x) for x in good)} in {d}'); sys.stdout.flush()
    if wrong:
        bad+=1
        if bad>=6: break
    else: shutil.rmtree(d)
print(f'seed {seed}: {i+1} batches, {okunits} objects compared, {fails} batches with an error, {bad} differ; {basewrong} objects of the base\'s batches differ from alone')
