# everymove.py TREE: patches a copy of the repository so that a table that moves is really gone. Each growth of the macros' tables is by one row, each
# table gets memory of its own, and the place that it leaves is freed or poisoned, so ASan names who reads or writes on in it and what moved it.
# The texts and plans of macros and the signatures of functions are left out: memory.c lets their old places be read.
# Build TREE's src/buster/app/cc.c with `./build.sh print-host-flags`, -O1 -g -fno-omit-frame-pointer -fsanitize=address -fsanitize-recover=address
# and -DBUSTER_WF_CHECK_TABLES=1; run it with ASAN_OPTIONS=detect_leaks=0:halt_on_error=0:exitcode=0:log_path=DIR/r; movedreports.py DIR sums it up.
import sys
p=sys.argv[1]+'/src/buster/compiler/memory.c'; s=open(p).read()
def rep(a,b):
    global s
    assert s.count(a)==1,(s.count(a),a); s=s.replace(a,b)
rep('''        new_cap = ((need > old_cap ? need : old_cap) + old_cap / (old_cap < 4096u ? 16u : 4u) + 15u + part) & ~(part - 1u);
''','''        const bool each = table == WF_TABLE_MACRO || table == WF_TABLE_PP_TOK || table == WF_TABLE_PP_TMPL || table == WF_TABLE_PP_BC || table == WF_TABLE_PP_PLAN_DEP || table == WF_TABLE_FN_SIG;
        new_cap = each ? (need > old_cap ? need : old_cap + 1u) : ((need > old_cap ? need : old_cap) + old_cap / 16u + 15u + part) & ~(part - 1u);
''')
i=s.index('        uint8_t* const to = (uint8_t*)wf_grow_alloc_cold(eng, wf_place_columns(eng, columns, room, NULL'); j=s.index(';\n',i)+2
s=s[:i]+'''        static uint8_t* owned[4096];
        static uint32_t owned_count;
        const uint64_t want = wf_place_columns(eng, columns, room, NULL, 0u, 0u) + (labels ? BUSTER_WF_STR_POOL_LABELS : 0u) + 64u;
        uint8_t* const to = (uint8_t*)aligned_alloc(64u, (want + 63u) & ~UINT64_C(63));
        if (to != NULL) { memset(to, 0, (size_t)want); }
        uint8_t* before = NULL;
        uint32_t slot = owned_count;
        for (uint32_t h = 0u, seen = 0u; h < 2u && seen == 0u; h += 1u)
        {
            const uint64_t set = (uint64_t)(columns >> (64u * h));
            if (set != 0u)
            {
                uint8_t* first;
                memcpy(&first, (const uint8_t*)eng + (size_t)eng->memory_map->columns[64u * h + (uint32_t)_tzcnt_u64(set)].at * 8u, sizeof(first));
                seen = 1u;
                for (uint32_t i = 0u; i < owned_count && first != NULL; i += 1u)
                {
                    slot = owned[i] == first ? i : slot;
                    before = owned[i] == first ? first : before;
                }
            }
        }
        eng->hostile_owned = before != NULL;
'''+s[j:]
rep('''            *cap = new_cap;
''','''            *cap = new_cap;
            owned[slot] = to;
            owned_count += slot == owned_count && owned_count < 4095u ? 1u : 0u;
            if (table != WF_TABLE_PP_TOK && table != WF_TABLE_PP_TMPL && table != WF_TABLE_PP_BC && table != WF_TABLE_FN_SIG) { free(before); }
''')
rep('''                if (c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG)
                {
                    wf_check_leave(from, old * c->bytes);
                }
''','''                if (!eng->hostile_owned && from != NULL && c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG) { __asan_poison_memory_region(from, (size_t)(old * c->bytes)); }
''')
rep('''        memset(from, BUSTER_WF_TABLE_MARK, (size_t)bytes);
''','''        (void)bytes;
''')
open(p,'w').write(s)
p=sys.argv[1]+'/src/buster/compiler/engine.h'; e=open(p).read(); a='    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];\n'; assert e.count(a)==1; open(p,'w').write(e.replace(a,a+'    bool hostile_owned;\n'))
