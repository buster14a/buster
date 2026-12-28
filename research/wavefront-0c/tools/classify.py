#!/usr/bin/env python3
# Share of instructions and modelled cycles by class of work: each function by the source file that defines it, and lower.c, pp.c and
# unit.c by names. classify.py BIN SRC OUT...
import sys,re,os,collections
sys.path.insert(0,os.path.dirname(__file__)); import spmu
b,src=sys.argv[1:3]; own={}
for d,_,fs in os.walk(src):
    for f in fs:
        if f.endswith(('.c','.h')):
            for m in re.finditer(r'^(?:static |BUSTER\w+ |__attribute__\(\(.*?\)\) |inline |bool |void |uint\w+ |int\w+ |const |struct |enum |Wf\w+[ *]|WF\w+ |\w+ \*?)*?\*?(\w+)\(',open(d+'/'+f,errors='replace').read(),re.M): own.setdefault(m.group(1),f)
def cls(n):
    f=own.get(re.sub(r'\.(llvm|part|isra|constprop|cold|specialized)?\.?\d*$','',n),'?'); r=n
    P=lambda *a: any(re.search(x,r) for x in a)
    if f=='encode.c' or P('encode','flush_mops','flush_and_patch','eh_frame'): return 'encode'
    if P('build_elf','elf_','reloc','write_elf'): return 'elf'
    if f=='lex.c': 
        if P('warp_inactive','skip'): return 'dir: skip #if groups'
        if P('directive','cond','if_flat','eval_if','ifdef'): return 'dir: conditionals'
        return 'lex text'
    if f in('intern.c',): return 'intern'
    if f=='pp.c' or f=='predefs.h':
        if P('hdr_rec','hdr_replay','hdr_cont','hdr_','cond_hdr'): return 'hdr record/replay'
        if P('include','vfs','dir_','hdr_fd','path'): return 'dir: include'
        if P('eval_if','cond','ifdef','if_','elif','defined'): return 'dir: conditionals'
        if P('define','undef','parse_macro_body','register','lazy_id','materialize','macro_body','streak'): return 'dir: define'
        if P('directive','pragma','warp_dir'): return 'dir: other'
        if P('tmpl','plan'): return 'macro: templates'
        return 'macro: expand'
    if f=='unit.c':
        if P('pre_','pooled','preamble'): return 'preamble pool'
        if P('structure','scan_depths'): return 'structure'
        if P('reset','init','prepare','grow'): return 'init/reset'
        return 'unit driver'
    if f in('cc.c','cc_start.c','cli.c','cli_diagnostic.c','cli_manifest.c','os.h','?'): return 'libc-like' if P('^mem','^str') else 'driver/other'
    if f=='lower_decl_phrase.c' or P('^wf_fs_','lower_tile','file_scope','flush_queued','top_level','parse_struct','lazy_member','parse_type','parse_enum','parse_attr','consume_special','fn_params','declarator','bind_func','proto','static_assert','typedef'): return 'declarations'
    if P('ginit','init_global','init_','ldesc','static_init','string_init'): return 'initializers'
    if P('emit_referenced','deferred_inline','inl_'): return 'deferred bodies'
    if f in('constant.c','number.c','integer.c') or P('const','parse_int','real_parse'): return 'constants'
    if P('eval_expr$'): return 'body: wf_eval_expr'
    if P('call','arg'): return 'body: calls'
    if P('function_body','stmt','ctrl','cond','lower_function','brace','switch','loop'): return 'body: statements'
    return 'body: other expr'
tot=collections.OrderedDict(); allc=set()
for o in sys.argv[3:]:
    f,t=spmu.load(b,o); d=collections.defaultdict(lambda:[0]*8)
    for n,v in f.items():
        c=cls(n); allc.add(c)
        for k in range(8): d[c][k]+=v[k]
    tot[os.path.basename(o).split('.')[-1]]=(d,t)
print('%-22s'%'instructions, M',*['%9s'%k for k in tot])
S1=lambda c:-sum(d[c][0]/t[0] for d,t in tot.values())
for c in sorted(allc,key=S1): print('%-22s'%c,*['%9.2f'%(d[c][0]/1e6) for d,t in tot.values()])
print('%-22s'%'total',*['%9.2f'%(t[0]/1e6) for d,t in tot.values()]); print()
print('%-22s'%'modelled cycles, %',*['%9s'%k for k in tot],'     mean')
for c in sorted(allc,key=lambda c:-sum(spmu.cost(d[c])/spmu.cost(t) for d,t in tot.values())):
    x=[100*spmu.cost(d[c])/spmu.cost(t) for d,t in tot.values()]; print('%-22s'%c,*['%9.2f'%q for q in x],'%9.2f'%(sum(x)/len(x)))
if os.environ.get('LIST'):
    for o in sys.argv[3:]:
        f,t=spmu.load(b,o); L=[(spmu.cost(v),n,v) for n,v in f.items() if cls(n)==os.environ['LIST']]; print('--',o)
        for x,n,v in sorted(L,reverse=True)[:25]: print('  %5.2f%% ins %7.3fM misp %6.1fK  %s [%s]'%(100*x/spmu.cost(t),v[0]/1e6,v[4]/1e3,n,own.get(n,'?')))
