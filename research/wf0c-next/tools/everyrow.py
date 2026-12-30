# everyrow.py TREE [ROWS]: patches a copy of the repository so that a table never has a row more than somebody asked for. Each starts with ROWS (3)
# rows, grows to exactly what is needed, gets memory of its own, and frees the place that it leaves; ASan guards what lies behind each column. So who
# asks for a row, lets something else take it and then writes is caught at once, as is who holds an address while a table moves. macros/everymove.py
# does the latter for the macros' tables. The texts and plans of macros and the signatures of functions may be read on where they were.
# Build and run as everymove.py says; one process for each file, since a table keeps its room in a batch.
import sys
T=sys.argv[1]+'/src/buster/compiler/'; rows=int(sys.argv[2]) if len(sys.argv)>2 else 3
STAY='(c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG)'
def patch(name,reps):
    s=open(T+name).read()
    for a,b in reps: assert s.count(a)==1,(name,s.count(a),a); s=s.replace(a,b)
    open(T+name,'w').write(s)
patch('memory.c',[
('''        new_cap = ((need > old_cap ? need : old_cap) + old_cap / (old_cap < 4096u ? 16u : 4u) + 15u + part) & ~(part - 1u);
''','''        new_cap = need > old_cap ? need : old_cap + 1u;
'''),
('''        uint8_t* const to = (uint8_t*)wf_grow_alloc_cold(eng, wf_place_columns(eng, columns, room, NULL, 0u, 0u) + (labels ? BUSTER_WF_STR_POOL_LABELS : 0u));
''','''        // Two sections can take turns with one table, so a place is known by its address.
        static uint8_t* owned[4096];
        static uint32_t owned_count;
        uint8_t* first = NULL;
        for (uint32_t h = 2u; h > 0u; h -= 1u)
        {
            const uint64_t set = (uint64_t)(columns >> (64u * (h - 1u)));
            if (set != 0u) { memcpy(&first, (const uint8_t*)eng + (size_t)eng->memory_map->columns[64u * (h - 1u) + (uint32_t)_tzcnt_u64(set)].at * 8u, sizeof(first)); }
        }
        uint32_t slot = 0u;
        while (slot < owned_count && owned[slot] != first) { slot += 1u; }
        const uint64_t want = wf_place_columns(eng, columns, room, NULL, 0u, 0u) + (labels ? BUSTER_WF_STR_POOL_LABELS : 0u) + 64u;
        uint8_t* const to = (uint8_t*)aligned_alloc(64u, (want + 63u) & ~UINT64_C(63));
        if (to != NULL) { memset(to, 0, (size_t)want); }
        eng->hostile_owned = slot < owned_count;
'''),
('''            *cap = new_cap;
''','''            *cap = new_cap;
            if (table != WF_TABLE_PP_TOK && table != WF_TABLE_PP_TMPL && table != WF_TABLE_PP_BC && table != WF_TABLE_FN_SIG) { free(slot < owned_count ? first : NULL); }
            owned[slot] = to;
            owned_count += slot == owned_count && owned_count < 4095u ? 1u : 0u;
'''),
('''                if (c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG)
                {
                    wf_check_leave(from, old * c->bytes);
                }
                memset((uint8_t*)at + cap * c->bytes, BUSTER_WF_TABLE_MARK, BUSTER_WF_TABLE_ZONE);
''','''                if (!eng->hostile_owned && from != NULL && '''+STAY+''') { __asan_poison_memory_region(from, (size_t)(old * c->bytes)); }
                __asan_poison_memory_region((uint8_t*)at + cap * c->bytes, BUSTER_WF_TABLE_ZONE);
'''),
('''        if (place[room * column->bytes + i] != BUSTER_WF_TABLE_MARK)
''','''        if (false)
'''),
])
patch('tables.c',[
('''    cap = table < WF_TABLE_KEPT && wf_tables[table].most != 0u && small < cap ? small : cap;
''','''    cap = table < WF_TABLE_KEPT && wf_tables[table].most != 0u && small < cap ? small : cap;
    const bool full = table == WF_TABLE_IDENT || table == WF_TABLE_IDENT_WORD || table == WF_TABLE_MACRO || table == WF_TABLE_STR_POOL || table == WF_TABLE_LABEL_OFF ||
                      (table >= WF_TABLE_PP_TOK && table <= WF_TABLE_PP_PLAN_DEP && table != WF_TABLE_LAZY_TOK);
    cap = !full && table < WF_TABLE_KEPT && wf_tables[table].most != 0u && cap > %uu ? %uu : cap;
'''%(rows,rows)),
('''                memset(place + room * c->bytes, BUSTER_WF_TABLE_MARK, BUSTER_WF_TABLE_ZONE);
''','''                __asan_poison_memory_region(place + room * c->bytes, BUSTER_WF_TABLE_ZONE);
'''),
])
patch('engine.h',[('    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];\n','    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];\n    bool hostile_owned;\n')])
# The driver's own memory and string functions read whole blocks.
p=sys.argv[1]+'/src/buster/app/cc_start.c'; s=open(p).read(); a='#define BUSTER_WF_CC_LIBC __attribute__((noinline, no_builtin))'; assert s.count(a)==1
s=s.replace(a,a.replace('no_builtin','no_builtin, no_sanitize("address")')).replace('static inline int wf_cc_compare(','static inline __attribute__((no_sanitize("address"))) int wf_cc_compare(')
s=s.replace('static inline uint64_t wf_cc_block_equal(','static inline __attribute__((no_sanitize("address"))) uint64_t wf_cc_block_equal(')
open(p,'w').write(s)
