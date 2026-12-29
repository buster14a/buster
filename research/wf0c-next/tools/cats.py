#!/usr/bin/env python3
# cats.py BUILD ROW...: a counted row's user cycles by kind of work (0.19 an instruction, 43 a mispredict)
import os,importlib.util,sys,re,collections
W=os.environ['WF_SCRATCH']
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
def cyc(v): return 0.19*v[0]+43*v[4]
P=[('skip untaken',r'warp|if_dead|open_else|skip_dead'),
('#if value',r'^wf_if_|ifx|eval_if|is_macro_defined|try_get_macro|pp_if_|int_binary|if_flat|int_cast|c23_int|pp_rewrite_if|eval_wf_if|has_attribute|has_builtin|has_inc'),
('#define/#undef',r'late_|define|parse_macro_body|params_check|undef|compile_tmpl|read_body|pp_plan_(make|install)|redef|register|spl_literal|copy_spliced|def_'),
('#include, files',r'include|open_in|open_or|push_fd|vfs|hdr_guard|detect_guard|hdr_fd|dep_|load_source|read_file|src_arena|path|openat|fstat|^read$|^close$|dir_fd|inc_dir'),
('directive lines',r'directive|skip_dir|dir_line|pragma|count_newlines|after_splice|hash_starts'),
('lexer',r'lex_|scan_string|skip_blank|skip_stars|str_lit|parse_ints|parse_num|spelled|number|unescape|char_tok'),
('names',r'intern|t1_|t1s|l2_|kw_kind|lazy_id|bloom|ident|name_is'),
('macro use',r'pp_|flat|paste|hs_|collect_args|expand_raw|soa'),
('structure',r'structure_tile|pair_'),
('file scope',r'^wf_fs_|lower_tile|decl|enum|struct|member|type|typedef|init_|fn_params|sym|inl_|inline|attr|array|tag|const_expr|global|bind_params|lazy_proto|proto|scope'),
('encode, object',r'encode|elf|flush|patch|reloc|section|sha|write_|label|fold_local'),
('bodies',r'eval_|apply_|stmt|lower_|expr|emit_|call|load|store|postfix|cond|return|switch|vstk|reg|addr|body|walk|incdec|conv|cast|binop|int_|find_|undo|case|loop'),
('libc',r'^mem|^str|_IO|malloc|printf|^_dl|_init|exit|^__')]
P=[(n,re.compile(r)) for n,r in P]
rows=[]; names=[n for n,_ in P]+['other']; oth=collections.Counter()
for c in sys.argv[2:]:
    f,t=m.load(f'{W}/bin/{sys.argv[1]}/buster-cc',f'{W}/out/{sys.argv[1]}.{c}'); T=cyc(t); C=collections.Counter(); M=collections.Counter()
    for k,v in f.items():
        g=next((n for n,r in P if r.search(k if k.startswith('wf_') else k)),'other'); C[g]+=cyc(v)
        if g=='other': oth[k]+=cyc(v)
    rows.append((c,T,C))
print('%-16s'%'','  '.join('%9s'%c for c,_,_ in rows)); print('%-16s'%'Mcycles','  '.join('%9.2f'%(T/1e6) for _,T,_ in rows))
for n in names: print('%-16s'%n,'  '.join('%8.1f%%'%(100*C[n]/T) for _,T,C in rows))
print('other:',', '.join('%s %.0fK'%(k,v/1e3) for k,v in oth.most_common(14)))
