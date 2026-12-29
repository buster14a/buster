#!/usr/bin/env python3
# directives.py NEW BASE SEED FILES: random directive lines, skipped groups, comments, line ends and headers without tokens; the builds NEW and
# BASE against clang. Files that differ are kept. WF0C is the kit's directory.
import random,subprocess,sys,os,concurrent.futures as cf,collections,shutil
W=os.environ['WF0C']+'/bin/'; NEW,BASE=sys.argv[1:3]; D='/dev/shm/dirz.%d'%os.getpid(); os.makedirs(D)
def comment(R):
    return R.choice(['/* c */','/**/','/***/','/* a * / b */','/* x\n y */','/* \\\n */','/* *\\\n/','/* "q */','/* // */','/* # */','/*\n#else\n*/','/* '+'z'*R.choice([10,50,58,59,60,61,62,63,64,70,130])+'*/',"/* it's */",'/*/ x */','/* a\r*/','/*\r\n*\\\r\n/'])
def blank(R): return R.choice(['','',' ','\t','  ',' \\\n ','\f','\v' if R.random()<.3 else ''])
def name(R): return R.choice(['A','B','C1','LONG_NAME_OF_A_MACRO','a_name_of_twenty_five_byte','A_NAME_THAT_HAS_FORTY_BYTES_IN_IT_TO_TEST_X','A_NAME_THAT_HAS_SIXTY_BYTES_IN_IT_SO_THAT_IT_CANNOT_WAIT_FOR_','x','_y','D$'])
def word(R):
    if R.random()<.12:
        w=R.choice(['if','ifdef','ifndef','else','elif','endif','define','undef','x']); return w+'x'*(R.choice([1,2,30,31,32,33,34,35,36,37,38,64,66])-1 if R.random()<.5 else 1)
    return None
def define(R):
    n=name(R); k=R.random()
    if k<.2: b=''
    elif k<.5: b=' '+R.choice(['1','0','42','0x10','007','1u','1.5','"s"',"'c'",'100000','2147483648'])
    elif k<.6: b='(p) '+R.choice(['p','(p)','#p','p##1'])
    elif k<.8: b=' '+R.choice(['(1 + 2)','B','A','x y','"//" ','"/*"',"'\"' 1",'a \\\n b','1 /* t */ + 2','__LINE__'])
    else: b=' '+'z'*R.choice([5,40,58,60,62,64,66,120])
    t=R.random()
    if t<.15: b+=' '+comment(R)
    elif t<.22: b+=' // l "x'
    elif t<.25: b+=' // l \\\n more'
    return 'define'+R.choice([' ','\t','  ',' /**/ '])+n+b
def item(R,d,sk):
    k=R.random(); h=R.choice(['#','#','#','#',' #','# ','#\t','%:','/**/#',' /* c */ # ' ,'??='if 0 else '#'])
    if k<.28: return h+define(R)+'\n'
    if k<.34: return h+'undef '+name(R)+R.choice(['',' ',' /* u */',' // u'])+'\n'
    if k<.46: return comment(R)+blank(R)+R.choice(['\n','\n','\n\n','']) 
    if k<.50: return blank(R)+'\n'
    if k<.60: return 'int v%d;%s\n'%(R.randrange(10**6),R.choice(['','',' // e',' /* e */',' /* e\n e2 */']))
    if k<.64 and sk:
        w=word(R) or 'garbage'; return h+w+R.choice(['',' 1',' "x',"  it's",' /* c */'])+'\n'
    if k<.68 and sk: return R.choice(["it's not C\n",'"open\n','` @ $\n','/ / *\n','a # b\n','\\\n'+'#x y\n'])
    if k<.72: return '#include "%s"\n'%R.choice(['e1.h','e2.h','e3.h'])
    if d>0:
        c=R.choice(['ifdef '+name(R),'ifndef '+name(R),'if 0','if 1','if defined '+name(R),'if %s'%name(R) if 0 else 'if 0 || 1','if 0 /* c */','if 1 // c'])
        dead=c.startswith('if 0') and '||' not in c
        s=h+c+'\n'+''.join(item(R,d-1,sk or dead or R.random()<.0) for _ in range(R.randrange(5)))
        for _ in range(R.randrange(3)): s+=h+'elif '+R.choice(['0','1','defined('+name(R)+')'])+R.choice(['',' /* c */'])+'\n'+''.join(item(R,d-1,sk) for _ in range(R.randrange(4)))
        if R.random()<.5: s+=h+'else'+R.choice(['',' ',' /* e */',' // e'])+'\n'+''.join(item(R,d-1,sk) for _ in range(R.randrange(4)))
        return s+h+'endif'+R.choice(['',' ',' /* e */',' // e'])+'\n'
    return 'int w%d;\n'%R.randrange(10**6)
def ends(R,s):
    k=R.random()
    if k<.55: return s
    if k<.70: return s.replace('\r','').replace('\n','\r\n')
    if k<.85:
        o=''
        for c in s: o+=R.choice(['\n','\r\n','\r']) if c=='\n' else c
        return o
    i=R.randrange(len(s)+1); return s[:i]+s[i:].replace('\n','\r')
def one(seed):
    R=random.Random(seed); d=f'{D}/{seed}'; os.mkdir(d)
    for h in ('e1.h','e2.h','e3.h'):
        s=''.join(item(R,1,False) for _ in range(R.randrange(6))) if h!='e1.h' else ''.join(R.choice([h2+define(R)+'\n' for h2 in ('#','# ')]+[comment(R)+'\n','#pragma once\n','\n']) for _ in range(R.randrange(8)))
        s=s.replace('#include "e1.h"','').replace('#include "e2.h"','').replace('#include "e3.h"','')
        if R.random()<.15: s=s.rstrip('\n')
        open(f'{d}/{h}','w',newline='').write(ends(R,s))
    s=''.join(item(R,3,False) for _ in range(R.randrange(3,22)))+'int last;\n'
    for n in ('A','B','C1','LONG_NAME_OF_A_MACRO','a_name_of_twenty_five_byte','A_NAME_THAT_HAS_FORTY_BYTES_IN_IT_TO_TEST_X','x','_y'): s+=f'#ifdef {n}\nint has_{n};\n#define S_(q) #q\n#define S(q) S_(q)\nchar t_{n}[] = S({n});\n#undef S\n#undef S_\n#endif\n'
    open(f'{d}/u.c','w',newline='').write(ends(R,s))
    def syms(cmd,o):
        p=subprocess.run(cmd+['-w','-c','u.c','-o',o],cwd=d,capture_output=True)
        if p.returncode not in (0,1): return ('CRASH',p.returncode)
        if p.returncode: return ('refused',)
        q=subprocess.run(['objdump','-s','-j','.data',o],cwd=d,capture_output=True,text=True).stdout.split('.data:')[-1]
        return tuple(sorted(subprocess.run(['nm','-S',o],cwd=d,capture_output=True,text=True).stdout.split('\n')))+(tuple(l.split('  ')[-1] for l in q.split('\n')),)
    fl=['-std=gnu17']; c=syms(['clang','-fno-common']+fl,'c.o'); n=syms([W+NEW+'/buster-cc']+fl,'n.o'); b=syms([W+BASE+'/buster-cc']+fl,'b.o')
    names=lambda t:t if t[0] in('refused','CRASH') else (tuple(sorted(x.split()[-1] for x in t[:-1] if x)),)
    k=('new=main ' if n==b else 'new!=main ')+('new~clang' if names(n)==names(c) else 'new!~clang')+(' main~clang' if names(b)==names(c) else ' main!~clang')+(' (clang refuses)' if c==('refused',) else '')
    if n==b or names(n)==names(b)==('refused',): shutil.rmtree(d)
    return k,d,n!=b
K=collections.Counter(); X={}
with cf.ThreadPoolExecutor(4) as p:
    for k,d,x in p.map(one,range(int(sys.argv[3]),int(sys.argv[3])+int(sys.argv[4]))):
        K[k]+=1
        if x: X.setdefault(k,[]).append(d)
for k,v in K.most_common(): print(v,k,X.get(k,[])[:4])
