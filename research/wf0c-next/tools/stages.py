#!/usr/bin/env python3
# stages.py BIN OUT TOKENS: instructions, mispredicts and modelled cycles by stage, and each per lowered token. The price is spmu.py's:
# 0.17 cycles an instruction, 26 a mispredict, 8 an L1I miss.
import sys,re,collections,importlib.util,os
H=os.path.dirname(os.path.abspath(__file__))
def mod(n):
    sp=importlib.util.spec_from_file_location(n,f'{H}/{n}.py'); m=importlib.util.module_from_spec(sp); return sp,m
sp,m=mod('spmu'); sp.loader.exec_module(m)
f,t=m.load(sys.argv[1],sys.argv[2]); T=float(sys.argv[3])
def stage(n):
    if n.startswith('wf_dm_'): return 'headers: demand'
    if ('_hdr_' in n or 'batch_pmac' in n or 'batch_tmpl' in n) and ('rec' in n or 'bake' in n or 'store' in n): return 'headers: record'
    if '_hdr_' in n or 'include' in n or n.startswith('wf_pre_'): return 'headers: walk, replay, preamble'
    if re.search(r'directive|_if|warp|define|dir_|undef|macro_defined|guard',n): return 'directives'
    if n.startswith('wf_pp') or 'pp_' in n: return 'expansion'
    if 'lex' in n: return 'lex'
    if 'intern' in n or '_t1' in n or 'ident' in n or '_l2' in n or 'kw_kind' in n: return 'intern'
    if re.search(r'^(mem|str)',n) or 'reset' in n or 'prepare' in n or 'compile_memory' in n or 'start_engine' in n or 'load_source' in n: return 'unit overhead, copies'
    if 'encode' in n or 'elf' in n or 'symtab' in n: return 'encode, ELF'
    if 'structure' in n: return 'structure'
    return 'lowering'
A=collections.defaultdict(lambda:[0]*len(next(iter(f.values()))))
for n,v in f.items():
    a=A[stage(n)]
    for i,x in enumerate(v): a[i]+=x
print('| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |\n|---|---:|---:|---:|---:|---:|---:|---:|')
C=m.cost(t); I=4
def row(k,v): print('| %s | %.2f | %.0f | %.2f | %.1f | %.3f | %.1f | %.0f%% |'%(k,v[0]/1e6,v[I]/1e3,m.cost(v)/1e6,v[0]/T,v[I]/T,m.cost(v)/T,100*m.cost(v)/C))
for k,v in sorted(A.items(),key=lambda x:-m.cost(x[1])): row(k,v)
row('all',t)
