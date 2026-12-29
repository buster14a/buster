#!/usr/bin/env python3
# strictnames.py TREE: changes a scratch TREE so that mistakes between the fast and the slow ways of the interner show soon. One name in eight, and some whole
# lists, go the slow way; a batch gives its identifiers up after 1,200 instead of 98,304; and the reset ends the process if a set of a table still has a name.
# Build it, then compare with it: run.sh objects and units, bignames.py, batchfuzz.py, deffuzz.py. Never commit the changed tree.
import sys
def change(path, pairs):
    s = open(path).read()
    for a, b in pairs:
        assert s.count(a) == 1, (path, s.count(a), a)
        s = s.replace(a, b)
    open(path, 'w').write(s)
odd = ' & (((eng->ident_count * 0x9e3779b1u) ^ (eng->t1s_used * 0x85ebca77u)) >> 29 != 3u)'
check = '''        for (uint32_t s = 0u; s < %s; s += 1u) for (uint32_t w = 0u; w < %s; w += 1u) if (%s[w] != 0u) { fprintf(stderr, "STALE %s set %%u\\n", s); abort(); }
'''
T = sys.argv[1] + '/src/buster/compiler/'
change(T + 'intern.c', [
    ('(eng->str_pool_used + 96u <= eng->str_pool_cap) & !eng->pipe_active;', '(eng->str_pool_used + 96u <= eng->str_pool_cap) & !eng->pipe_active' + odd + ';'),
    ('(eng->l2_used < (eng->l2_mask + 1u) * 6u) & !eng->pipe_active;', '(eng->l2_used < (eng->l2_mask + 1u) * 6u) & !eng->pipe_active' + odd + ';'),
    ('return eng->ident_count + count + 1u < eng->ident_cap &&', 'return ((eng->ident_count * 0x9e3779b1u) >> 29) != 5u && eng->ident_count + count + 1u < eng->ident_cap &&')])
s = '        eng->t1s_dirty_count = eng->t1s_shift <= 16u'
change(T + 'unit.c', [
    ('return eng->ident_count >= BUSTER_WF_MAX_IDENTS / 4u * 3u ||', 'return eng->ident_count >= 1200u ||'),
    (s, check % ('(1u << eng->t1s_shift)', '4u', 'eng->t1s_sets[s].k', 'short') + s),
    ('        eng->l2_dirty_count = 0u;\n        eng->l2_used = 0u;\n', check % ('eng->l2_mask + 1u', '8u', 'eng->l2_idents[s].hash', 'long') + '        eng->l2_dirty_count = 0u;\n        eng->l2_used = 0u;\n')])
