# everyrow.py TREE [ROWS [MORE]]: patches a copy of the repository so that a table never has a row more than somebody asked for. Each starts with ROWS (3)
# rows, grows to exactly what is needed, gets memory of its own, and frees the place that it leaves; ASan guards what lies behind each column. So who
# asks for a row, lets something else take it and then writes is caught at once, as is who holds an address while a table moves. macros/everymove.py
# does the latter for the macros' tables. The short ways ask for room for many rows at once and are never taken then: with MORE a table grows by up to
# that many rows more, another number each time, from the environment's ROWSEED on. The texts and plans of macros and the signatures of functions may be read on where they were.
# Build and run as everymove.py says; one process for each file, since a table keeps its room in a batch.
import sys
T=sys.argv[1]+'/src/buster/compiler/'; rows=int(sys.argv[2]) if len(sys.argv)>2 else 3; more=int(sys.argv[3]) if len(sys.argv)>3 else 0
STAY='(c->table != WF_TABLE_PP_TOK && c->table != WF_TABLE_PP_TMPL && c->table != WF_TABLE_PP_BC && c->table != WF_TABLE_FN_SIG)'
def patch(name,reps):
    s=open(T+name).read()
    for a,b in reps: assert s.count(a)==1,(name,s.count(a),a); s=s.replace(a,b)
    open(T+name,'w').write(s)
LOOK='''
// The first columns of the tables whose old places may be read on, as they were when the table left: nobody may write there. Without a PLACE it looks.
static __attribute__((noinline)) void wf_old_place_was_written(const uint8_t* at)
{
    uint8_t* volatile trap = malloc(1u); // ASan doesn't look at what is plainly inside an object
    free(trap);
    *(volatile uint8_t*)trap = *at;
}

static void wf_old_places_look(WfEngine* eng, uint32_t table, uint8_t* place, uint64_t bytes)
{
    static struct { uint8_t* place; uint8_t* copy; uint64_t bytes; uint32_t table; } was[4096];
    static uint32_t count;
    (void)eng;
    for (uint32_t i = 0u; i < count && place == NULL; i += 1u)
    {
        const uint64_t step = was[i].table == WF_TABLE_FN_SIG ? sizeof(WfFnSig) : was[i].bytes;
        // A signature's row also keeps how it is called, which whoever reads on there may note.
        const bool sig = was[i].table == WF_TABLE_FN_SIG;
        const uint64_t part = sig ? sizeof(((WfFnSig*)0)->param_words) : was[i].bytes;
        const uint64_t rest = offsetof(WfFnSig, ext_off);
        for (uint64_t at = 0u; at < was[i].bytes; at += step)
        {
            if (memcmp(was[i].place + at, was[i].copy + at, part) != 0 || (sig && memcmp(was[i].place + at + rest, was[i].copy + at + rest, 3u) != 0)) { wf_old_place_was_written(was[i].place + at); }
        }
    }
    if (place != NULL && count < 4096u)
    {
        was[count].place = place; was[count].bytes = bytes; was[count].table = table;
        was[count].copy = malloc(bytes); memcpy(was[count].copy, place, bytes); count += 1u;
    }
}

'''
patch('memory.c',[
('''// Gives TABLE room for NEED entries and at least twice what it had.''',LOOK+'''// Gives TABLE room for NEED entries and at least twice what it had.'''),
('''        new_cap = ((need > old_cap ? need : old_cap) + old_cap / (old_cap < 4096u ? 16u : 4u) + 15u + part) & ~(part - 1u);
''','''        new_cap = need > old_cap ? need : old_cap + 1u;
'''+('''        static uint64_t state;
        if (state == 0u) { const char* const seed = getenv("ROWSEED"); state = seed != NULL ? strtoull(seed, NULL, 10) * 2u + 1u : 1u; }
        state = state * 6364136223846793005u + 1442695040888963407u;
        new_cap += (uint32_t)((state >> 33) %% %uu);
'''%(more+1) if more else '')),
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
            else if (first != NULL) { wf_old_places_look(eng, table, first, (uint64_t)old_cap * eng->memory_map->columns[wf_table_columns(eng, table) >> 64u != 0u ? 64u + (uint32_t)_tzcnt_u64((uint64_t)(columns >> 64u)) : (uint32_t)_tzcnt_u64((uint64_t)columns)].bytes); }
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
    const bool full = table == WF_TABLE_IDENT || table == WF_TABLE_IDENT_WORD || table == WF_TABLE_MACRO || table == WF_TABLE_STR_POOL || table == WF_TABLE_LABEL_OFF || table == WF_TABLE_I64 || table == WF_TABLE_F64 ||
                      (table >= WF_TABLE_PP_TOK && table <= WF_TABLE_PP_PLAN_DEP && table != WF_TABLE_LAZY_TOK);
    cap = !full && table < WF_TABLE_KEPT && wf_tables[table].most != 0u && cap > %uu ? %uu : cap;
'''%(rows,rows)),
('''                memset(place + room * c->bytes, BUSTER_WF_TABLE_MARK, BUSTER_WF_TABLE_ZONE);
''','''                __asan_poison_memory_region(place + room * c->bytes, BUSTER_WF_TABLE_ZONE);
'''),
])
patch('unit.c',[('''    wf_check_tables(eng, false);
''','''    wf_check_tables(eng, false);
    wf_old_places_look(eng, 0u, NULL, 0u);
''')])
patch('engine.h',[('    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];\n','    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];\n    bool hostile_owned;\n')])
# The driver's own memory and string functions read whole blocks.
p=sys.argv[1]+'/src/buster/app/cc_start.c'; s=open(p).read(); a='#define BUSTER_WF_CC_LIBC __attribute__((noinline, no_builtin))'; assert s.count(a)==1
s=s.replace(a,a.replace('no_builtin','no_builtin, no_sanitize("address")')).replace('static inline int wf_cc_compare(','static inline __attribute__((no_sanitize("address"))) int wf_cc_compare(')
s=s.replace('static inline uint64_t wf_cc_block_equal(','static inline __attribute__((no_sanitize("address"))) uint64_t wf_cc_block_equal(')
open(p,'w').write(s)
# These read a whole vector at a column's end and mask what lies behind it.
import re
for name,functions in (('encode.c',['wf_find_unnamed_symbols']),('pp.c',['wf_pp_plan_add_deps','wf_pp_plans_share_macro']),('lower_constant.c',['wf_ce_find_object']),('type.c',['wf_enum_refresh_names_cold'])):
    s=open(T+name).read()
    for f in functions:
        s,n=re.subn(r'^static ([^\n;]*\b'+f+r'\([^\n;]*)$',r'static __attribute__((no_sanitize("address"))) \1',s,flags=re.M); assert n>=1,f
    open(T+name,'w').write(s)
