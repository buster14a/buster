# roles_of.py: the stage that a function of the engine belongs to, by its name (stages.py, localceiling.py)
import re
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
