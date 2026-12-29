#!/usr/bin/env python3
# growth.py patch TREE: makes a scratch copy of the tree whose tables can start with STRESS_START entries (the table's number in STRESS_TABLE)
#   and that says "STALE column N" when a column that a growth has left is written to. Without NOPOISON=1 such a column is overwritten, too, which
#   shows who still reads it: the plans' and texts' readers may, since a left column stays as it is.
# growth.py sweep TREE STRESSED REFERENCE: sweeps the start of each table over files with headers; objects against REFERENCE's.
# Build the scratch copy with the kit's build.sh in between. WF0C is the kit's directory.
import collections, concurrent.futures as cf, os, re, subprocess, sys

def patch(t):
    c=t+'/src/buster/compiler/'
    def rep(f,a,b,first=False):
        s=open(c+f).read(); assert s.count(a)==1,(f,s.count(a),a); open(c+f,'w').write(s.replace(a,b))
    line='                    memcpy(at, from, (size_t)(live * c->bytes)); // one that has nothing yet can be nowhere\n'
    rep('memory.c',line,line+'                    if (getenv("NOPOISON") == NULL) memset(from, 0xa5, (size_t)(live * c->bytes));\n'
        '                    stale_note(from, (size_t)(live * c->bytes), (uint32_t)(64u * half + (uint32_t)_tzcnt_u64(left)));\n')
    rep('memory.c','// Places COLUMNS, a bit each,',"""static struct { const uint8_t* at; uint8_t* copy; size_t n; uint32_t column; } stale[65536];
static uint32_t stale_count;
static void stale_check(void)
{
    for (uint32_t i = 0u; i < stale_count; i += 1u)
    {
        if (memcmp(stale[i].at, stale[i].copy, stale[i].n) != 0) fprintf(stderr, "STALE column %u\\n", stale[i].column);
    }
}
static void stale_note(const void* at, size_t n, uint32_t column)
{
    if (stale_count < 65536u && n != 0u)
    {
        stale[stale_count].at = at; stale[stale_count].copy = malloc(n); stale[stale_count].n = n; stale[stale_count].column = column;
        memcpy(stale[stale_count].copy, at, n);
        stale_count += 1u;
    }
}

// Places COLUMNS, a bit each,""")
    rep('tables.c','        *wf_table_field(eng, wf_tables[i].cap) = wf_plan_caps[plan][i];\n',"""        uint32_t first = wf_plan_caps[plan][i];
        const char* const which = getenv("STRESS_TABLE");
        const char* const start = getenv("STRESS_START");
        first = which != NULL && start != NULL && (uint32_t)atoi(which) == i && wf_tables[i].most != 0u && first > (uint32_t)atoi(start) ? (uint32_t)atoi(start) : first;
        *wf_table_field(eng, wf_tables[i].cap) = first;
""")
    for f in ('memory.c','tables.c'): s=open(c+f).read(); open(c+f,'w').write('#include <stdio.h>\n#include <stdlib.h>\n'+s)
    s=open(c+'unit.c').read(); i=s.index('static bool wf_compile_memory(WfEngine* eng, bool timed)\n{'); j=s.index('    return built;\n}\n',i); open(c+'unit.c','w').write(s[:j]+'    stale_check();\n'+s[j:])
    f=t+'/src/buster/app/drivers.flags'; s=open(f).read().split('\n'); open(f,'w').write('\n'.join(l.replace(' -Wl,-e,wf_cc_start','') if l.startswith('buster-cc link') else l for l in s))

def sweep():
    S=os.environ['WF0C']; T,STRESSED,REFERENCE=sys.argv[2:5]; rd=lambda p:[x.decode() for x in open(p,'rb').read().split(b'\0') if x]; tables=open(T+'/src/buster/compiler/tables.c').read()
    COL={str(i):'%s.%s'%x for i,x in enumerate(re.findall(r'X\((\w+), (\w+),',tables.split('#define BUSTER_WF_COLUMNS(X)')[1].split('#undef')[0]))}
    names=re.findall(r'    X\((\w+), \w+_cap',tables.split('#define BUSTER_WF_TABLES(X)')[1].split('#undef')[0])
    F=[]
    for c,pick in (('lua33',('lapi.c','lstate.c','lvm.c','loslib.c','lparser.c')),('ctest220',('00156.c','00161.c','00206.c','00204.c')),('musl1336',('dup.c','vfprintf.c','getaddrinfo.c','aio.c','regcomp.c'))):
        fl,un=rd(f'{S}/args/{c}.flags'),rd(f'{S}/args/{c}.units')
        for p in pick: F+=[(fl,u) for u in un if u.endswith('/'+p)][:1]
    os.makedirs('/dev/shm/sw',exist_ok=True)
    def run(b,f,env):
        o='/dev/shm/sw/%d.%s.o'%(f,'.'.join(env.values()) or b); p=subprocess.run([f'{S}/bin/{b}/buster-cc']+F[f][0]+[F[f][1],'-o',o],cwd='/dev/shm',capture_output=True,env={**os.environ,'NOPOISON':'1',**env})
        d=open(o,'rb').read() if p.returncode==0 else None
        if os.path.exists(o): os.remove(o)
        return p.returncode,d,{COL[x] for x in re.findall(r'STALE column (\d+)',p.stderr.decode('latin1'))}
    low={'IDENT':513,'MACRO':425,'STR_POOL':8193,'IDENT_WORD':9,'PP_TOK':65,'LAZY_TOK':65}
    R={'MACRO':range(425,1000,1),'IDENT':range(513,2400,11),'STR_POOL':range(8193,24000,97)}
    skip=('INL_PARAM','PP_PARAM','PP_WORK','PP_SPILL','DATA','RODATA','TDATA','RAW_BYTES','RAW_BYTE_BUF','INL_TOK','INL_KIND','LABEL_OFF','ELF_WINDOW','ELF_OUT')
    with cf.ThreadPoolExecutor(4) as p:
        ref=list(p.map(lambda f:run(REFERENCE,f,{}),range(len(F)))); own=list(p.map(lambda f:run(STRESSED,f,{}),range(len(F)))); print('as built:',[(F[f][1].split('/')[-1],x[2]) for f,x in enumerate(own) if x[2] or x[:2]!=ref[f][:2]])
        for t,n in enumerate(names):
            if n in skip: continue
            r=R.get(n) or sorted({low.get(n,1)+int(1.09**k)+k for k in range(1,72)})
            J=[(s,f) for s in r for f in range(len(F))]; bad=0; K=collections.Counter(); ex={}
            for (s,f),x in zip(J,p.map(lambda j:run(STRESSED,j[1],{'STRESS_TABLE':str(t),'STRESS_START':str(j[0])}),J)):
                bad+=x[:2]!=ref[f][:2]
                for c in x[2]: K[c]+=1; ex.setdefault(c,(s,F[f][1].split('/')[-1]))
            print(n,len(J),'compiles',bad,'differ; writes to old copies:',[(c,v,ex[c]) for c,v in K.most_common(6)],flush=True)

if sys.argv[1]=='patch': patch(sys.argv[2])
else: sweep()
