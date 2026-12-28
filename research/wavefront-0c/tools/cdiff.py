import sys,os,collections; sys.argv0=sys.argv; S='/tmp/claude-0/s/744440734721/scratchpad'; sys.path.insert(0,S+'/tools'); import spmu
b='/tmp/claude-0/s/744440734721/scratchpad/base/buster-cc'; a=sys.argv[1:]; sys.argv=['x',b,'/home/user/buster/src/buster']; src=open(S+'/tools/classify.py').read().split("tot=collections")[0]; exec(src)
EX={'wf_lex_tile_core':'lex text','wf_lex_tile':'lex text','wf_pp_expand_raw_to_tile':'macro: expand','wf_structure_tile':'structure','wf_define_streak_batch':'dir: define','wf_register_define_prehashed':'dir: define','wf_pp_compile_tmpl_complex_cold':'macro: templates','wf_pp_compile_tmpl_cold':'macro: templates','wf_pre_capture_cold':'preamble pool','memmove':'libc-like','wf_parse_fast_type_warm':'declarations','wf_lower_global_decl_slow':'declarations','wf_parse_decl_item_cold':'declarations','wf_lower_tile_slow_decl_cold':'declarations','wf_member_insert':'declarations','wf_fs_learn_phrase':'declarations','wf_warp_directive_line':'dir: define'}
c2=lambda n: EX.get(n) or ('intern' if 'intern' in n or n.startswith('wf_t1_') or 'kw_kind' in n else 'macro: expand' if n.startswith('wf_pp_exec') or 'paste' in n else 'hdr record/replay' if '_hdr_' in n or 'pp_batch' in n else cls(n))
T=collections.OrderedDict()
for q in a:
    x,y,nm=q.split(':'); f,t=spmu.load(b,S+'/out/'+x); g,u=spmu.load(b,S+'/out/'+y); d=collections.Counter(); m=collections.Counter()
    for n in set(f)|set(g): d[c2(n)]+=f.get(n,[0]*8)[0]-g.get(n,[0]*8)[0]; m[c2(n)]+=f.get(n,[0]*8)[4]-g.get(n,[0]*8)[4]
    T[nm]=(d,m,t[0],u[0])
ks=sorted({k for v in T.values() for k in v[0]},key=lambda k:-sum(v[0][k]/v[2] for v in T.values()))
print('%-22s'%'header cost, % of all',*['%9s'%n for n in T]); 
for k in ks: print('%-22s'%k,*['%9.2f'%(100*v[0][k]/v[2]) for v in T.values()])
print('%-22s'%'total',*['%9.2f'%(100*(v[2]-v[3])/v[2]) for v in T.values()])
