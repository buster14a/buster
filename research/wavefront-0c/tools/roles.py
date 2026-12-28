#!/usr/bin/env python3
# roles.py BIN0 OUT0 BIN1 OUT1: instructions and modelled cycles by role, and the difference
import sys,re,collections,importlib.util
S='/tmp/claude-0/s/744440734721/scratchpad'
sp=importlib.util.spec_from_file_location('spmu',S+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
f,t=m.load(sys.argv[1],sys.argv[2]); g,u=m.load(sys.argv[3],sys.argv[4])
def role(n):
    if re.search(r'wf_dm_(index|item|attribute|tags|declare|add_word|group|share)',n): return 'demand: index'
    if re.search(r'wf_dm_(walk|seg_holds|step|run_cond|cond|apply|activate|take_seg|hand)',n): return 'demand: walk'
    if re.search(r'wf_dm_(fill|follow|mention)',n): return 'demand: closure'
    if n.startswith('wf_dm_'): return 'demand: per unit'
    if ('_hdr_' in n or 'batch_pmac' in n or 'batch_tmpl' in n) and ('rec' in n or 'bake' in n or 'store' in n): return 'header record'
    if '_hdr_' in n or 'include' in n: return 'header walk'
    if re.search(r'directive|_if|warp|define|dir_|undef|macro_defined|guard',n): return 'directives'
    if n.startswith('wf_pp') or 'pp_' in n: return 'expansion'
    if 'lex' in n: return 'lex'
    if 'intern' in n or '_t1' in n or 'ident' in n or '_l2' in n or 'kw_kind' in n: return 'intern'
    if re.search(r'^(mem|str)',n): return 'mem/str'
    if 'reset' in n or 'prepare' in n or 'compile_memory' in n or 'start_engine' in n or 'load_source' in n: return 'unit overhead'
    if 'encode' in n or 'elf' in n or 'symtab' in n: return 'encode/elf'
    return 'lowering and rest'
A=collections.defaultdict(lambda:[0,0,0,0])
for n,v in f.items(): a=A[role(n)]; a[0]+=v[0]; a[1]+=m.cost(v)
for n,v in g.items(): a=A[role(n)]; a[2]+=v[0]; a[3]+=m.cost(v)
for k,a in sorted(A.items(),key=lambda x:-(x[1][3]-x[1][1])): print('%-20s %7.2fM %6.2fMcy   %7.2fM %6.2fMcy   %+7.2fM %+6.2fMcy'%(k,a[0]/1e6,a[1]/1e6,a[2]/1e6,a[3]/1e6,(a[2]-a[0])/1e6,(a[3]-a[1])/1e6))
print('%-20s %7.2fM %6.2fMcy   %7.2fM %6.2fMcy'%('total',t[0]/1e6,m.cost(t)/1e6,u[0]/1e6,m.cost(u)/1e6))
