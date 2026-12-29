// Header declarations on demand (#4961).
//
// One process that compiles many units reads a header's text once: its recordings (WfHdrVariant, pp.c) hold the tokens
// that the header leaves. Those tokens are the largest class of work that a unit does not need. Of musl's 294,066 header
// declarations in 1,336 units, the units name 11,078.
//
// So a later unit does not take a segment's tokens. It notes that the segment is active and at which token of the tile
// it stands. Before a tile is lowered, wf_dm_fill_cold finds the header declarations that its tokens name, and what
// those name in turn, and puts them into the tile where they stood. The lowered token stream is then the one of a full
// replay less the declarations whose names occur nowhere in it, so nothing that is lowered can tell the difference. A
// unit that goes on into another tile takes all of them with its first one.
//
// - A segment is split once into items: a typedef, a prototype, an `extern` object, a struct, union or enum, an inline
//   function, or whatever else goes up to a `;` or a body's `}`. An index holds the items that declare each identifier.
// - What a unit has without naming it comes whenever its segment is active: a definition, an assertion, a pragma, or a
//   declaration with an attribute like `used`, `weak` or `constructor`. A segment that starts or ends inside a
//   declaration comes in full, and so does one with an alias.
// - An item is taken when any name that it declares is mentioned, in whatever name space, so the closure takes too
//   much at times and never too little. A tag is also declared by a mere mention at file scope: the first active item
//   that mentions it is taken with those that define it.
// - A header is read in full, with all its diagnostics, by the first unit that includes it. In a later unit the same
//   declarations could only fail for want of a type name, or of a complete struct for an array. So a segment waits only
//   where the type names that its declarations start with are typedefs that waiting segments declared, or its own; and
//   an array of a struct that its segment does not define comes with every unit.
// - `__builtin_f` mentions f, and so does the string of an alias attribute. The lowering calls a few functions that no
//   token names: a unit where a header declares one of them with a visibility or an assembler name is compiled again
//   without this (wf_dm_implicit_cold), as is a unit that fails, for its diagnostic.
//
// A header whose recordings all hold is walked as a small program (wf_dm_walk_cold): test the words of a segment's
// needs, set the words of its macros, note that it is active, go to the header at its next #include unless its guard is
// defined. A conditional header like musl's alltypes.h is one mask operation on the types that are needed and those
// that are there.
//
// The unit's own #include lines make a path through states: the state after one depends on nothing but the state before
// it. States are numbered by a hash over the unit's own #define and #undef and the headers so far, and a walk that is
// done for the second time from the same state is kept whole (WfDmEdge): its macros in one set of words, its segments
// in one list.
//
// Macros wait too, in every batch, whatever the declarations do. A segment's definitions set the bits that say which
// identifiers are macros, so every test of them is exact, and a definition is filled in when something first asks for it
// (wf_mid_of).
//
// The index and the recordings name identifiers by their numbers, so they live as long as those: until the units of a
// batch have used most of the table and it starts again (wf_idents_full).

#define BUSTER_WF_DM_MAX_SEGS 65535u
#define BUSTER_WF_DM_MAX_ITEMS 524288u
#define BUSTER_WF_DM_MAX_REFS (2u << 20)
#define BUSTER_WF_DM_MAX_MENTIONS (4u << 20)
#define BUSTER_WF_DM_SCAN 1024u // tokens that a scan takes at a time
#define BUSTER_WF_DM_MAX_ACTS 16384u
#define BUSTER_WF_DM_UNIT_ITEMS 262144u
#define BUSTER_WF_DM_MAX_WORDS 524288u
#define BUSTER_WF_DM_MAX_SHARES 131072u
#define BUSTER_WF_DM_TDEF_WORDS (BUSTER_WF_MAX_IDENTS / 64u)
#define BUSTER_WF_DM_MAX_CONDFX 8192u
#define BUSTER_WF_DM_MAX_EDGES 8192u
#define BUSTER_WF_DM_EDGE_HT 16384u
#define BUSTER_WF_DM_MAX_PATHS 262144u
#define BUSTER_WF_DM_MAX_PATH 1024u
#define BUSTER_WF_DM_MAX_OWN 32u
#define BUSTER_WF_DM_WEAK 0x80000000u
#define BUSTER_WF_DM_ONE 0x80000000u

BUSTER_WF_WARM_FE
static void wf_pp_undef_id(WfEngine* eng, uint32_t id);
BUSTER_WF_WARM_FE
static uint32_t wf_hdr_replay_seg_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t fill, uint32_t seg, uint32_t* io_i64_base, uint32_t* io_f64_base);

typedef struct WfDmItem WfDmItem;
struct WfDmItem
{
    uint32_t tok;     // its first token in the replay pool
    uint16_t tok_n;   // its tokens
    uint16_t seg;
};

// One item that declares an identifier. Weak: it only mentions a tag at file scope. A name that one item alone declares
// needs none: its head is the item itself, with the top bit.
typedef struct WfDmRef WfDmRef;
struct WfDmRef
{
    uint32_t item;
    uint32_t next;
};

typedef struct WfDmSeg WfDmSeg;
struct WfDmSeg
{
    uint32_t var;    // the variant and segment it came from, against a stale number after a reset
    uint32_t no;
    uint32_t item;   // its first item
    uint32_t item_n;
    uint32_t always; // those that come whenever it is active, in always
    uint32_t always_n;
    uint32_t unit;   // the unit in which it is active
    uint32_t act;    // its place in acts there
    bool lazy;
    bool has_lit;    // its tokens index the unit's literal pools
    bool macs_lazy;  // its definitions can wait
    uint32_t word;   // its macros' names as words of a set of identifiers, in words, then the names it undefines
    uint16_t word_n;
    uint16_t undef_n;
    uint32_t mac_n;
    uint32_t tok_n;
    uint32_t shared; // its macros that have another text in another segment, a list in shares
    uint32_t condfx; // what it does to the conditional header's names, in condfx; 0 for nothing
    uint32_t top;    // the words of a set of identifiers before it hold its macros
    uint32_t base;   // words of the typedef names that it needs from others, in words, then of those that it declares
    uint16_t base_n;
    uint16_t tdef_n;
};

// A name to which segments give different texts: which definition is the segment's.
typedef struct WfDmShare WfDmShare;
struct WfDmShare
{
    uint32_t id;
    uint32_t eff;    // in the replay pool's macs
    uint32_t next;
};

typedef struct WfDmAct WfDmAct;
struct WfDmAct
{
    uint32_t seg;
    uint32_t pos;    // the token of the tile before which its items stand
    uint32_t first;  // the number of its first item in the unit's order
    uint32_t i64_base; // UINT32_MAX while the variant's literals are not in the unit's pools
    uint32_t f64_base;
};

// What a segment does to the names of the conditional header that the index follows (WfDemand.cond).
typedef struct WfDmCondFx WfDmCondFx;
struct WfDmCondFx
{
    uint64_t need[4]; // by the header's guards: those whose first name it defines
    uint64_t have[4]; // ... whose second name it defines
    bool stir;        // it defines or undefines a macro that the header sets each time
    bool lost;        // it undefines a guard's name
};

// A header file, by its entry in vfs_entries.
typedef struct WfDmHdr WfDmHdr;
struct WfDmHdr
{
    uint32_t guard;   // the macro that keeps it from being read again, or 0
    uint16_t slot;    // its place in the replay pool's ino_ht
    uint16_t last;    // the recording that held last, + 1
    bool ready;
};

// The declared names that an item's tokens mention, in mentions: found at its first use, good while gen is mention_gen.
typedef struct WfDmMention WfDmMention;
struct WfDmMention
{
    uint32_t first;
    uint32_t n;
    uint32_t gen;
};

// One own #include from one state.
typedef struct WfDmEdge WfDmEdge;
struct WfDmEdge
{
    uint64_t env;     // the state before it
    uint32_t vidx;    // the header, in vfs_entries
    uint8_t state;    // 1 seen once, 2 kept, 3 can't be kept
    bool saw_float;
    bool quiet;       // cond_quiet after it
    uint32_t macs;    // the segment record with its whole effect on macros, on the followed conditional header and on typedefs
    uint32_t path;    // its segments, in paths: first those with tokens
    uint16_t op_n;
    uint16_t path_n;
    uint32_t item_n;
    uint32_t share_gen;
};

typedef struct WfDemand WfDemand;
struct WfDemand
{
    uint32_t unit;       // the unit's number: what a mark must equal
    uint32_t seg_count;
    uint32_t item_count;
    uint32_t ref_count;  // refs[0] ends a list
    uint32_t act_count;
    uint32_t unit_items; // items of the active segments
    uint32_t unit_always; // ... and how many of them come unasked
    uint32_t depth_pos;  // the tile's tokens before it have the nesting depth in depth
    int32_t depth;
    uint32_t mark;       // for the identifiers of one item
    bool filled;         // the unit's names were followed once: no new segment may join
    bool whole;          // all that waited came (wf_dm_fill_cold)
    uint32_t word_count;
    uint32_t share_count; // shares[0] ends a list
    uint32_t waits;      // at most so many macros wait
    uint32_t wait_top;   // the words of mac_wait before it can be set
    uint32_t stat_lazy;
    uint32_t stat_eager;
    uint32_t stat_taken;
    uint32_t stat_walks;
    uint32_t stat_handed;
    uint64_t has[BUSTER_WF_MAX_IDENTS / 64u]; // identifiers that an item declares
    uint32_t head[BUSTER_WF_MAX_IDENTS];
    uint32_t seen[BUSTER_WF_MAX_IDENTS];      // the unit that followed the name
    uint32_t in_item[BUSTER_WF_MAX_IDENTS];
    uint8_t attr[BUSTER_WF_MAX_IDENTS];       // as an attribute: 1 harmless, 2 it keeps a declaration from waiting, 3 visibility, 4 the whole segment
    uint32_t named;                           // identifiers up to it were asked for a meaning of their own (wf_dm_new_names_cold)
    uint64_t marked[BUSTER_WF_MAX_IDENTS / 64u]; // declared with a visibility or an assembler name
    uint64_t known[BUSTER_WF_MAX_IDENTS / 64u];  // typedef names of the unit's segments
    uint32_t known_top;                       // the words of known before it can be set
    uint32_t def_mark[BUSTER_WF_MAX_IDENTS];  // the segment, by def_no, that declared the name as a typedef or a complete tag
    uint32_t def_no;
    uint64_t mac_wait[BUSTER_WF_MAX_IDENTS / 64u]; // the unit's macros whose definitions are still to be filled in
    uint32_t mac_eff[BUSTER_WF_MAX_IDENTS];   // ... each one's definition in the replay pool's macs
    uint32_t mac_seg[BUSTER_WF_MAX_IDENTS];   // the segment that defined it first, + 1; the top bit: another gives it another text
    WfBakedBit words[BUSTER_WF_DM_MAX_WORDS];
    WfDmShare shares[BUSTER_WF_DM_MAX_SHARES];
    WfDmSeg segs[BUSTER_WF_DM_MAX_SEGS];
    WfDmItem items[BUSTER_WF_DM_MAX_ITEMS];
    uint32_t always_count;
    uint32_t always[BUSTER_WF_DM_MAX_ITEMS];
    WfBakedBit tdef_words[BUSTER_WF_DM_TDEF_WORDS + 1u]; // the typedef names of the segment that is being split
    uint64_t brk[BUSTER_WF_HR_REC_MAX_TOKS / 64u + 2u];   // ... its brackets, and the tokens at which a declaration can end or turn
    uint64_t stops[BUSTER_WF_HR_REC_MAX_TOKS / 64u + 2u];
    WfDmRef refs[BUSTER_WF_DM_MAX_REFS];
    WfDmAct acts[BUSTER_WF_DM_MAX_ACTS];
    uint64_t cond_live[BUSTER_WF_MAX_INC_DEPTH][4]; // by include depth: a conditional header's items still to come
    // The unit's state, 0 when it isn't known, and the names that its own text defined or undefined since.
    uint64_t env;
    uint32_t own_n;
    uint32_t own[BUSTER_WF_DM_MAX_OWN];
    bool walking;          // a walk takes segments: what they define isn't the unit's own
    uint32_t building;     // the edge whose walk is being kept, + 1
    uint32_t edge_count;
    uint32_t path_count;
    uint32_t share_gen;    // changes when a name gets a second definition
    uint32_t stat_edges;
    uint32_t stat_edge_hits;
    uint32_t walk_n;
    uint32_t walk[BUSTER_WF_DM_MAX_PATH];
    uint32_t tmp_no;
    uint32_t tmp_mark[BUSTER_WF_MAX_IDENTS / 64u];
    uint64_t tmp_a[BUSTER_WF_MAX_IDENTS / 64u];
    uint64_t tmp_b[BUSTER_WF_MAX_IDENTS / 64u];
    uint32_t tmp_words[4096];
    uint16_t edge_ht[BUSTER_WF_DM_EDGE_HT];
    WfDmEdge edges[BUSTER_WF_DM_MAX_EDGES];
    uint32_t paths[BUSTER_WF_DM_MAX_PATHS];
    // The conditional header that the walk runs by masks: its place in conds + 1, and the unit's state of its guards.
    uint32_t cond;
    uint32_t condfx_count; // condfx[0] is none
    bool cond_known;       // cond_need and cond_have are what is_defined_bits says
    bool cond_quiet;       // what it sets each time is as its last run left it
    bool cond_base;        // a unit starts with none of its names defined
    uint64_t cond_need[4];
    uint64_t cond_have[4];
    uint64_t cond_left[4]; // items that a run did not get to
    uint64_t cond_open[4]; // unconditional items with more than #define and #undef in them
    uint32_t cond_du_n;    // the macros that the others set each time
    uint32_t cond_du[32];
    uint64_t cond_names[BUSTER_WF_MAX_IDENTS / 64u];
    WfDmCondFx condfx[BUSTER_WF_DM_MAX_CONDFX];
    WfDmHdr hdrs[BUSTER_WF_MAX_VFS_HDRS];
    uint32_t mention_gen;   // from 1
    uint32_t mention_count;
    uint64_t watch[BUSTER_WF_MAX_IDENTS / 64u]; // names of which another declaration changes what some item mentions
    WfDmMention mentions_of[BUSTER_WF_DM_MAX_ITEMS];
    uint32_t mentions[BUSTER_WF_DM_MAX_MENTIONS + 16u];
    uint64_t need[BUSTER_WF_DM_UNIT_ITEMS / 64u]; // by the unit's order; zero between units
    uint32_t taken[BUSTER_WF_DM_UNIT_ITEMS]; // by the unit's order: the item, where need is set
    uint32_t names[BUSTER_WF_MAX_IDENTS + 64u]; // declared names that the unit mentions, each once
};

// The names of waiting macros are not entered in the filter of defined names one by one, so it lets every question through as long
// as macros can wait. It stays so until a unit starts with an empty one.
static inline void wf_dm_open_filter(WfEngine* eng)
{
    if (!eng->dm_bloom_full)
    {
        memset(eng->defined_bloom, 0xff, sizeof(eng->defined_bloom));
        eng->dm_bloom_full = true;
    }
}

// Empties the index, before its first use and when the identifiers lose their numbers or the replay pool its recordings.
BUSTER_WF_COLD
static void wf_dm_reset_cold(WfDemand* dm, WfHdrReplayPool* pool)
{
    if (dm->seg_count != 0u)
    {
        memset(dm->has, 0, sizeof(dm->has));
        memset(dm->head, 0, sizeof(dm->head));
        memset(dm->mac_seg, 0, sizeof(dm->mac_seg));
        memset(dm->hdrs, 0, sizeof(dm->hdrs));
        memset(dm->edge_ht, 0, sizeof(dm->edge_ht));
        memset(dm->watch, 0, sizeof(dm->watch));
        memset(dm->attr, 0, sizeof(dm->attr));
        memset(dm->marked, 0, sizeof(dm->marked));
        memset(dm->cond_names, 0, sizeof(dm->cond_names));
        for (uint32_t i = 0u; i < pool->var_count; i += 1u)
        {
            pool->vars[i].dm_seg0 = 0u;
        }
        for (uint32_t i = 0u; i < pool->ip_used; i += 1u)
        {
            pool->ips[i].dm_seg = 0u;
        }
    }
    dm->cond = 0u;
    dm->condfx_count = 1u;
    dm->named = 0u;
    dm->edge_count = 0u;
    dm->path_count = 0u;
    dm->mention_gen += 1u;
    dm->mention_count = 0u;
    dm->word_count = 0u;
    dm->share_count = 1u;
    dm->seg_count = 0u;
    dm->item_count = 0u;
    dm->always_count = 0u;
    dm->ref_count = 1u;
}

// The state is there from the first header on that a unit takes again, so it may come in the middle of a unit.
BUSTER_WF_COLD
static WfDemand* wf_dm_ensure_cold(WfEngine* eng)
{
    WfDemand* dm = eng->dm;
    if (dm == NULL)
    {
        void* const p = mmap(NULL, sizeof(WfDemand), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED)
        {
            // A unit touches some fifty of its pages, all over it. Where the kernel gives huge pages to every mapping, as
            // on the 9700X, each touch would clear 2 MiB: that made c-testsuite's batch 10% slower.
            (void)madvise(p, sizeof(WfDemand), MADV_NOHUGEPAGE);
            dm = (WfDemand*)p;
            eng->dm = dm;
            wf_dm_reset_cold(dm, eng->hdr_pool);
            wf_dm_open_filter(eng);
        }
    }
    return dm;
}

static inline void wf_dm_begin_unit(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    if (dm != NULL)
    {
        dm->unit += 1u;
        dm->act_count = 0u;
        dm->unit_items = 0u;
        dm->unit_always = 0u;
        dm->depth_pos = 0u;
        dm->depth = 0;
        dm->filled = false;
        dm->whole = false;
        memset(dm->mac_wait, 0, (size_t)dm->wait_top * sizeof(uint64_t));
        dm->wait_top = 0u;
        dm->waits = 0u;
        memset(dm->known, 0, (size_t)dm->known_top * sizeof(uint64_t));
        dm->known_top = 0u;
        dm->env = 1u;
        dm->own_n = 0u;
        dm->walking = false;
        dm->building = 0u;
        dm->cond_known = dm->cond_base;
        dm->cond_quiet = false;
        memset(dm->cond_need, 0, sizeof(dm->cond_need));
        memset(dm->cond_have, 0, sizeof(dm->cond_have));
        wf_dm_open_filter(eng);
    }
}

// ---------------------------------------------------------------------------
// Macros
// ---------------------------------------------------------------------------

static inline bool wf_dm_waits(const WfEngine* eng, uint32_t id)
{
    return id < BUSTER_WF_MAX_IDENTS && eng->dm != NULL && ((eng->dm->mac_wait[id >> 6] >> (id & 63u)) & 1u) != 0u;
}

// Makes id the macro of a recorded definition, as wf_hdr_replay_seg_cold does. The tables have room for all that wait.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_define_cold(WfEngine* eng, uint32_t id, uint32_t eff)
{
    const WfHdrMacEff* const me = &eng->hdr_pool->macs[eff];
    uint32_t mid = eng->macro_of_ident[id];
    if (mid == 0u)
    {
        mid = ++eng->macro_count;
        eng->macro_of_ident[id] = (uint16_t)mid;
        eng->macro_ident_id[mid] = id;
    }
    wf_note_mac_mut(eng, mid, id);
    uint64_t mf64 = 0u;
    if (me->eff_kind == 2u)
    {
        static const uint64_t wf_always_plain_bits[4] = {
            UINT64_C(0xfffffffffffffffd),
            UINT64_C(0x0000000000000001),
            UINT64_C(0xfffffffffff38000),
            UINT64_C(0x7fffffffffffffff),
        };
        const uint8_t vk = (uint8_t)me->val_a;
        const uint32_t vd = me->val_b;
        const uint32_t ap = (uint32_t)((wf_always_plain_bits[vk >> 6] >> (vk & 63u)) & 1u);
        eng->macros[mid] = (WfMacro){
            .ident_id = id,
            .mac_kind = WF_MAC_SINGLE,
            .single_kind = vk,
            .flags = (uint8_t)((vk == WF_TOK_INT ? BUSTER_WF_MAC_HAS_INT : 0u) | (ap ? BUSTER_WF_MAC_ALWAYS_PLAIN : 0u)),
            .single_data = vd,
            .single_len = 4u,
            .const_int_val = vk == WF_TOK_INT ? (int64_t)(int32_t)vd : 0,
        };
        mf64 = (uint64_t)(3u - ap) | ((uint64_t)vk << 8) | (UINT64_C(4) << 16) | ((uint64_t)vd << 32);
    }
    else if (me->eff_kind == 1u)
    {
        eng->macros[mid] = (WfMacro){ .ident_id = id, .mac_kind = WF_MAC_EMPTY, .flags = BUSTER_WF_MAC_ALWAYS_PLAIN };
        mf64 = 1u;
    }
    else
    {
        eng->macros[mid] = (WfMacro){ .ident_id = id, .mac_kind = WF_MAC_LAZY, .tok_start = me->val_a, .tok_count = me->val_b };
    }
    if (BUSTER_UNLIKELY(mid <= eng->macro_raw_span_max))
    {
        eng->macro_raw_span[mid] = 0u; // the text that it had before
    }
    memcpy(&eng->mac_fast[mid], &mf64, sizeof(mf64));
    memcpy(&eng->mac_fast_id[id], &mf64, sizeof(mf64));
    eng->macro_def_hash[mid] = me->def_hash;
    eng->macro_pdep[mid] = 0u;
    return mid;
}

BUSTER_WF_WARM_FE
static uint32_t wf_dm_macro_cold(WfEngine* eng, uint32_t id)
{
    uint32_t mid = 0u;
    if (wf_dm_waits(eng, id))
    {
        eng->dm->mac_wait[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
        mid = wf_dm_define_cold(eng, id, eng->dm->mac_eff[id]);
    }
    return mid;
}

// The number of the macro that id names, 0 for none. The first question fills a waiting definition in.
static inline uint32_t wf_mid_of(WfEngine* eng, uint32_t id)
{
    uint32_t mid = eng->macro_of_ident[id];
    if (BUSTER_UNLIKELY(mid == 0u && eng->dm != NULL))
    {
        mid = wf_dm_macro_cold(eng, id);
    }
    return mid;
}

BUSTER_WF_WARM_FE
static void wf_dm_touch_cold(WfEngine* eng, uint32_t id)
{
    WfDemand* const dm = eng->dm;
    if (((dm->cond_names[id >> 6] >> (id & 63u)) & 1u) != 0u)
    {
        dm->cond_known = false;
        dm->cond_quiet = false;
    }
    if (eng->inc_depth == 0u && !dm->walking)
    {
        dm->own[dm->own_n & (BUSTER_WF_DM_MAX_OWN - 1u)] = id;
        dm->own_n += 1u;
        dm->env = dm->own_n < BUSTER_WF_DM_MAX_OWN ? dm->env : 0u;
    }
}

// id is defined or undefined other than by a waiting segment.
static inline void wf_dm_touch(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->dm != NULL))
    {
        wf_dm_touch_cold(eng, id);
    }
}

// Another definition or none replaces id's: a waiting one is dropped.
static inline void wf_dm_forget(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->dm != NULL))
    {
        eng->dm->mac_wait[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
        wf_dm_touch(eng, id);
    }
}

// Whether id names a macro and, in *out, the hash of its definition, waiting or not.
static inline bool wf_mac_hash_of(const WfEngine* eng, uint32_t id, uint64_t* out)
{
    const uint32_t mid = eng->macro_of_ident[id];
    bool result = mid != 0u;
    *out = eng->macro_def_hash[mid];
    if (BUSTER_UNLIKELY(mid == 0u && wf_dm_waits(eng, id)))
    {
        *out = eng->hdr_pool->macs[eng->dm->mac_eff[id]].def_hash;
        result = true;
    }
    return result;
}

// Whether the effects [a, b) of a header give a macro that is there another text. A name's first effect says it: what
// follows was checked when the header was read, and an #undef makes room for any text.
BUSTER_WF_COLD
static bool wf_dm_redefines_cold(const WfEngine* eng, uint32_t a, uint32_t b)
{
    WfDemand* const dm = eng->dm;
    const WfHdrMacEff* const macs = eng->hdr_pool->macs;
    bool found = false;
    dm->mark += 1u;
    for (uint32_t e = a; e < b && !found; e += 1u)
    {
        const uint32_t id = macs[e].id;
        if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u && dm->in_item[id] != dm->mark)
        {
            uint64_t dh = 0u;
            dm->in_item[id] = dm->mark;
            found = macs[e].eff_kind != 0u && (!wf_mac_hash_of(eng, id, &dh) || dh != macs[e].def_hash);
        }
    }
    return found;
}

// What a plan notes of an identifier that it depends on: whether it is a macro, and how often its definition changed.
static inline uint32_t wf_pp_ver_of(const WfEngine* eng, uint32_t id)
{
    return (eng->ident_mac_ver[id] << 1) | (uint32_t)((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u);
}

BUSTER_WF_COLD
static void wf_dm_share_cold(WfDemand* dm, uint32_t seg, uint32_t id, uint32_t eff)
{
    dm->shares[dm->share_count] = (WfDmShare){ .id = id, .eff = eff, .next = dm->segs[seg].shared };
    dm->segs[seg].shared = dm->share_count;
    dm->share_count += 1u;
}

// Adds id to the word_n words of a set of identifiers at words; returns their number.
BUSTER_WF_COLD
static uint32_t wf_dm_add_word_cold(WfBakedBit* words, uint32_t word_n, uint32_t id)
{
    uint32_t w = word_n;
    const uint32_t stop = word_n > 32u ? word_n - 32u : 0u;
    while (w > stop && words[w - 1u].w != id >> 6)
    {
        w -= 1u;
    }
    if (w == stop)
    {
        words[word_n] = (WfBakedBit){ .m = 0u, .w = id >> 6 };
        word_n += 1u;
        w = word_n;
    }
    words[w - 1u].m |= UINT64_C(1) << (id & 63u);
    return word_n;
}

// What a segment does to the names of the followed conditional header.
BUSTER_WF_COLD
static void wf_dm_condfx_cold(const WfHdrReplayPool* pool, WfDemand* dm, uint32_t seg)
{
    WfDmSeg* const sg = &dm->segs[seg];
    const WfCondHeader* const ch = &pool->conds[dm->cond - 1u];
    WfDmCondFx fx;
    memset(&fx, 0, sizeof(fx));
    bool any = false;
    for (uint32_t i = 0u; i < (uint32_t)sg->word_n + sg->undef_n; i += 1u)
    {
        const WfBakedBit b = dm->words[sg->word + i];
        for (uint64_t m = b.m & dm->cond_names[b.w]; m != 0u; m &= m - 1u)
        {
            const uint32_t id = (b.w << 6) + (uint32_t)__builtin_ctzll(m);
            any = true;
            for (uint32_t c = 0u; c < ch->cond_count; c += 1u)
            {
                const uint64_t bit = UINT64_C(1) << (c & 63u);
                if (ch->pos_id[c] == id || ch->neg_id[c] == id)
                {
                    fx.lost = fx.lost || i >= sg->word_n;
                    fx.need[c >> 6] |= ch->pos_id[c] == id ? bit : 0u;
                    fx.have[c >> 6] |= ch->neg_id[c] == id ? bit : 0u;
                }
            }
            for (uint32_t d = 0u; d < dm->cond_du_n; d += 1u)
            {
                fx.stir = fx.stir || dm->cond_du[d] == id;
            }
        }
    }
    sg->condfx = 0u;
    if (any && dm->condfx_count < BUSTER_WF_DM_MAX_CONDFX)
    {
        dm->condfx[dm->condfx_count] = fx;
        sg->condfx = dm->condfx_count;
        dm->condfx_count += 1u;
    }
    else if (any)
    {
        sg->macs_lazy = false;
    }
}

BUSTER_WF_COLD
static uint32_t wf_pp_intern_raw(WfEngine* eng, const uint8_t* p, uint32_t len);

// Whether the text [p, e) is nothing but blank lines, #define and #undef. Their names are added to cond_du.
BUSTER_WF_COLD
static bool wf_dm_only_defines_cold(WfEngine* eng, const uint8_t* p, const uint8_t* e)
{
    WfDemand* const dm = eng->dm;
    bool ok = true;
    while (ok && p < e)
    {
        const uint8_t* q = p;
        while (p < e && *p != '\n')
        {
            p += 1;
        }
        const uint8_t* const le = p;
        p += p < e ? 1 : 0;
        while (q < le && (*q == ' ' || *q == '\t' || *q == '\r'))
        {
            q += 1;
        }
        if (q < le)
        {
            ok = *q == '#' && le[-1] != '\\';
            q += 1;
            while (q < le && (*q == ' ' || *q == '\t'))
            {
                q += 1;
            }
            const uint32_t kw = le - q > 7 && memcmp(q, "define", 6u) == 0 ? 6u : (le - q > 6 && memcmp(q, "undef", 5u) == 0 ? 5u : 0u);
            ok = ok && kw != 0u && (q[kw] == ' ' || q[kw] == '\t');
            q += kw;
            while (q < le && (*q == ' ' || *q == '\t'))
            {
                q += 1;
            }
            const uint8_t* const nm = q;
            while (q < le && wf_ident_char_lut[*q] != 0u)
            {
                q += 1;
            }
            ok = ok && q != nm;
            if (ok)
            {
                const uint32_t id = wf_pp_intern_raw(eng, nm, (uint32_t)(q - nm));
                bool known = false;
                for (uint32_t i = 0u; i < dm->cond_du_n; i += 1u)
                {
                    known = known || dm->cond_du[i] == id;
                }
                ok = known || dm->cond_du_n < 32u;
                if (ok && !known)
                {
                    dm->cond_du[dm->cond_du_n] = id;
                    dm->cond_du_n += 1u;
                }
            }
        }
    }
    return ok;
}

// The walk meets conditional header cidx: from now on its guards' states are kept as masks. One header is followed.
BUSTER_WF_COLD
static void wf_dm_cond_follow_cold(WfEngine* eng, uint32_t cidx)
{
    WfDemand* const dm = eng->dm;
    const WfCondHeader* const ch = &eng->hdr_pool->conds[cidx];
    const WfPredefSnap* const snap = eng->predef_snap;
    dm->cond = cidx + 1u;
    dm->cond_du_n = 0u;
    memset(dm->cond_open, 0, sizeof(dm->cond_open));
    for (uint32_t i = 0u; i < ch->item_count; i += 1u)
    {
        if (((ch->span_mask[i >> 6] >> (i & 63u)) & 1u) != 0u)
        {
            const uint32_t du = dm->cond_du_n;
            if (!wf_dm_only_defines_cold(eng, eng->src + ch->items[i].src_start, eng->src + ch->items[i].src_end))
            {
                dm->cond_du_n = du;
                dm->cond_open[i >> 6] |= UINT64_C(1) << (i & 63u);
            }
        }
    }
    bool base = snap != NULL && snap->valid;
    for (uint32_t i = 0u; i < 2u * ch->cond_count + dm->cond_du_n; i += 1u)
    {
        const uint32_t id = i < ch->cond_count ? ch->pos_id[i] : (i < 2u * ch->cond_count ? ch->neg_id[i - ch->cond_count] : dm->cond_du[i - 2u * ch->cond_count]);
        if (id != 0u)
        {
            dm->cond_names[id >> 6] |= UINT64_C(1) << (id & 63u);
            base = base && (id > snap->ident_count || ((snap->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) == 0u);
        }
    }
    dm->cond_base = base;
    dm->cond_known = false;
    dm->cond_quiet = false;
    for (uint32_t i = 0u; i < dm->seg_count; i += 1u)
    {
        wf_dm_condfx_cold(eng->hdr_pool, dm, i);
    }
}

// Reads the guards' states from the names.
BUSTER_WF_WARM_FE
static void wf_dm_cond_read_cold(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    const WfCondHeader* const ch = &eng->hdr_pool->conds[dm->cond - 1u];
    const uint64_t* const def = eng->is_defined_bits;
    memset(dm->cond_need, 0, sizeof(dm->cond_need));
    memset(dm->cond_have, 0, sizeof(dm->cond_have));
    for (uint32_t c = 0u; c < ch->cond_count; c += 1u)
    {
        const uint32_t pos = ch->pos_id[c];
        const uint32_t neg = ch->neg_id[c]; // 0 for none, which is never defined
        dm->cond_need[c >> 6] |= ((def[pos >> 6] >> (pos & 63u)) & 1u) << (c & 63u);
        dm->cond_have[c >> 6] |= ((def[neg >> 6] >> (neg & 63u)) & 1u) << (c & 63u);
    }
    dm->cond_known = true;
}

// Whether two recorded definitions of a name are one text, as two recordings of a header give them: either serves for both.
static inline bool wf_dm_same_def(const WfHdrMacEff* a, const WfHdrMacEff* b)
{
    return a->def_hash == b->def_hash && a->eff_kind == b->eff_kind && (a->eff_kind != 2u || (a->val_a == b->val_a && a->val_b == b->val_b));
}

// id gets a second text in segment seg: each segment before it says from now on that it means the first one. There is
// room for that in shares.
BUSTER_WF_COLD
static void wf_dm_split_cold(WfDemand* dm, uint32_t seg, uint32_t id)
{
    for (uint32_t s = 0u; s < seg; s += 1u)
    {
        const WfBakedBit* const w = dm->words + dm->segs[s].word;
        const uint32_t n = dm->segs[s].var != UINT32_MAX ? dm->segs[s].word_n : 0u;
        bool defines = false;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            defines = defines || (w[i].w == id >> 6 && ((w[i].m >> (id & 63u)) & 1u) != 0u);
        }
        if (defines)
        {
            wf_dm_share_cold(dm, s, id, dm->mac_eff[id]);
        }
    }
    dm->mac_seg[id] |= 0x80000000u;
    dm->share_gen += 1u;
}

// Enters what a segment does to macros, macs [a, b) of the replay pool: for each name, its last definition or #undef.
BUSTER_WF_COLD
static void wf_dm_index_macs_cold(const WfHdrReplayPool* pool, WfDemand* dm, uint32_t seg, uint32_t a, uint32_t b)
{
    WfDmSeg* const sg = &dm->segs[seg];
    const uint32_t w0 = dm->word_count;
    bool ok = w0 + 2u * (b - a) <= BUSTER_WF_DM_MAX_WORDS && dm->share_count + 2u * (b - a) <= BUSTER_WF_DM_MAX_SHARES;
    for (uint32_t e = a; e < b && ok; e += 1u)
    {
        const uint32_t id = pool->macs[e].id;
        ok = id != 0u && id < BUSTER_WF_MAX_IDENTS;
    }
    if (ok)
    {
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            // Backwards, so that the first effect seen of a name is its last. The definitions, then the #undefs.
            dm->mark += 1u;
            uint32_t n = 0u;
            for (uint32_t e = b; e > a;)
            {
                e -= 1u;
                const uint32_t id = pool->macs[e].id;
                if (dm->in_item[id] != dm->mark)
                {
                    dm->in_item[id] = dm->mark;
                    const bool defines = pool->macs[e].eff_kind != 0u;
                    if (defines == (pass == 0u))
                    {
                        n = wf_dm_add_word_cold(dm->words + dm->word_count, n, id);
                    }
                    if (defines && pass == 0u)
                    {
                        sg->mac_n += 1u;
                        const uint32_t first = dm->mac_seg[id];
                        if (first == 0u)
                        {
                            dm->mac_seg[id] = seg + 1u;
                            dm->mac_eff[id] = e;
                        }
                        else if ((first & 0x80000000u) != 0u || !wf_dm_same_def(&pool->macs[e], &pool->macs[dm->mac_eff[id]]))
                        {
                            ok = ok && dm->share_count + seg + 2u * (b - a) <= BUSTER_WF_DM_MAX_SHARES;
                            if ((first & 0x80000000u) == 0u && ok)
                            {
                                wf_dm_split_cold(dm, seg, id);
                            }
                            if (ok)
                            {
                                wf_dm_share_cold(dm, seg, id, e);
                            }
                        }
                    }
                }
            }
            dm->word_count += n;
            sg->word_n = pass == 0u ? (uint16_t)n : sg->word_n;
            sg->undef_n = pass == 0u ? 0u : (uint16_t)n;
        }
        sg->word = w0;
        for (uint32_t i = w0; i < dm->word_count; i += 1u)
        {
            sg->top = dm->words[i].w >= sg->top ? dm->words[i].w + 1u : sg->top;
        }
    }
    sg->macs_lazy = ok;
    if (dm->cond != 0u)
    {
        wf_dm_condfx_cold(pool, dm, seg);
    }
}

// The definitions of a segment take effect: its names become macros, and what they expand to waits.
BUSTER_WF_WARM_FE
static void wf_dm_apply_macs_cold(WfEngine* eng, const WfDmSeg* sg)
{
    WfDemand* const dm = eng->dm;
    uint64_t* const restrict imb = eng->is_macro_bits;
    uint64_t* const restrict idb = eng->is_defined_bits;
    uint64_t* const restrict wait = dm->mac_wait;
    const WfBakedBit* const restrict words = dm->words + sg->word;
    const uint32_t n = sg->word_n;
    if (sg->undef_n != 0u)
    {
        const bool known = dm->cond_known; // condfx says what becomes of them
        const bool quiet = dm->cond_quiet;
        for (uint32_t i = n; i < n + sg->undef_n; i += 1u)
        {
            // A macro that still waits is no more than its bits.
            const uint32_t w = words[i].w;
            const uint64_t waits = wait[w] & words[i].m;
            const uint64_t dep = eng->pp_plan_dep_used != 0u ? eng->pp_plan_dep_bits[w] & waits : 0u;
            imb[w] &= ~waits;
            idb[w] &= ~waits;
            wait[w] &= ~waits;
            eng->pp_macro_gen += dep != 0u ? 1u : 0u;
            for (uint64_t m = (imb[w] | idb[w]) & words[i].m; m != 0u; m &= m - 1u)
            {
                wf_pp_undef_id(eng, (w << 6) + (uint32_t)__builtin_ctzll(m));
            }
        }
        dm->cond_known = known;
        dm->cond_quiet = quiet;
    }
    dm->waits += sg->mac_n;
    if (BUSTER_UNLIKELY(eng->macro_count + dm->waits + 2u >= eng->macro_cap))
    {
        (void)wf_grow_macro_tables_cold(eng, eng->macro_count + dm->waits + 3u);
        if (eng->macro_count + dm->waits + 2u >= eng->macro_cap)
        {
            wf_fail_cold(eng, "macro table capacity exceeded");
        }
    }
    // Of a name that several segments define, the last one says which definition it is. A name that is a macro already
    // keeps its definition when this one is the same text.
    for (uint32_t s = sg->shared; s != 0u; s = dm->shares[s].next)
    {
        const uint32_t id = dm->shares[s].id;
        const uint32_t eff = dm->shares[s].eff;
        if (((imb[id >> 6] >> (id & 63u)) & 1u) == 0u)
        {
            dm->mac_eff[id] = eff;
        }
        else
        {
            uint64_t dh = 0u;
            (void)wf_mac_hash_of(eng, id, &dh);
            if (dh != eng->hdr_pool->macs[eff].def_hash)
            {
                wait[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
                (void)wf_dm_define_cold(eng, id, eff);
                wf_pp_bump_macro_ver(eng, id);
            }
        }
    }
    if (BUSTER_UNLIKELY(eng->pp_plan_dep_used != 0u))
    {
        uint64_t hit = 0u;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            hit |= eng->pp_plan_dep_bits[words[i].w] & words[i].m & ~imb[words[i].w];
        }
        eng->pp_macro_gen += hit != 0u ? 1u : 0u;
    }
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint32_t w = words[i].w;
        const uint64_t add = words[i].m & ~imb[w];
        // Those that are macros already and not only wait: the unit's own text or a header read as text defined them.
        uint64_t old = words[i].m & imb[w] & ~wait[w];
        imb[w] |= add;
        idb[w] |= add;
        wait[w] |= add;
        while (BUSTER_UNLIKELY(old != 0u))
        {
            const uint32_t id = (w << 6) + (uint32_t)__builtin_ctzll(old);
            old &= old - 1u;
            if ((dm->mac_seg[id] & 0x80000000u) == 0u && eng->macro_def_hash[eng->macro_of_ident[id]] != eng->hdr_pool->macs[dm->mac_eff[id]].def_hash)
            {
                (void)wf_dm_define_cold(eng, id, dm->mac_eff[id]);
                wf_pp_bump_macro_ver(eng, id);
            }
        }
    }
    dm->wait_top = sg->top > dm->wait_top ? sg->top : dm->wait_top;
    if (sg->condfx != 0u)
    {
        const WfDmCondFx* const fx = &dm->condfx[sg->condfx];
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            dm->cond_need[w] |= fx->need[w];
            dm->cond_have[w] |= fx->have[w];
        }
        dm->cond_quiet = dm->cond_quiet && !fx->stir;
        dm->cond_known = dm->cond_known && !fx->lost;
    }
    eng->has_macros = true;
    eng->has_defines = true;
}

// ---------------------------------------------------------------------------
// The index
// ---------------------------------------------------------------------------

typedef struct WfDmScan WfDmScan;
struct WfDmScan
{
    WfDemand* dm;
    const uint8_t* k;
    const uint32_t* d;
    WfEngine* eng;
    const uint64_t* brk; // the brackets among the segment's tokens
    uint32_t item;
    uint32_t base_n;     // words of the segment's typedef names from others, from the first free one in words on
    uint32_t tdef_n;     // words of those that it declares, in tdef_words
    bool ok;             // the item may wait for a mention
    bool whole;          // ... or no item of the segment may
    bool marks;          // an attribute or an assembler name of the item belongs to its symbol
};

// The first set bit of bits from p on, or n.
static inline uint32_t wf_dm_next_bit(const uint64_t* bits, uint32_t p, uint32_t n)
{
    uint32_t w = p >> 6;
    uint64_t m = p < n ? bits[w] & (~UINT64_C(0) << (p & 63u)) : 0u;
    while (m == 0u && (w << 6) + 64u < n)
    {
        w += 1u;
        m = bits[w];
    }
    const uint32_t r = m != 0u ? (w << 6) + (uint32_t)__builtin_ctzll(m) : n;
    return r < n ? r : n;
}

static inline uint32_t wf_dm_group_end(const uint8_t* k, const uint64_t* brk, uint32_t p, uint32_t e)
{
    // p is at an opening bracket; returns the place after the one that closes it, or e. Opening kinds are even.
    uint32_t depth = 1u;
    uint32_t j = p;
    while (depth != 0u && j < e)
    {
        j = wf_dm_next_bit(brk, j + 1u, e);
        depth += j < e ? ((k[j] & 1u) == 0u ? 1u : UINT32_MAX) : 0u;
    }
    return j < e ? j + 1u : e;
}

// id gets another declaration: what the items mention is found again if one of them has the name.
BUSTER_WF_COLD
static void wf_dm_changed_cold(WfDemand* dm, uint32_t id)
{
    if (((dm->watch[id >> 6] >> (id & 63u)) & 1u) != 0u)
    {
        memset(dm->watch, 0, sizeof(dm->watch));
        dm->mention_gen += 1u;
        dm->mention_count = 0u;
    }
}

BUSTER_WF_COLD
static void wf_dm_declare_cold(WfDmScan* s, uint32_t id, bool weak)
{
    WfDemand* const dm = s->dm;
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS || dm->ref_count + 2u >= BUSTER_WF_DM_MAX_REFS)
    {
        s->ok = false;
    }
    else
    {
        const uint32_t item = s->item | (weak ? BUSTER_WF_DM_WEAK : 0u);
        uint32_t head = dm->head[id];
        if (head == 0u && !weak)
        {
            dm->head[id] = s->item | BUSTER_WF_DM_ONE;
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
            wf_dm_changed_cold(dm, id);
        }
        else if (head != (s->item | BUSTER_WF_DM_ONE))
        {
            if ((head & BUSTER_WF_DM_ONE) != 0u)
            {
                dm->refs[dm->ref_count] = (WfDmRef){ .item = head & ~BUSTER_WF_DM_ONE, .next = 0u };
                head = dm->ref_count;
                dm->ref_count += 1u;
            }
            // A tag that one item mentions many times needs one entry.
            if (head == 0u || dm->refs[head].item != item)
            {
                dm->refs[dm->ref_count] = (WfDmRef){ .item = item, .next = head };
                head = dm->ref_count;
                dm->ref_count += 1u;
            }
            dm->head[id] = head;
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
            wf_dm_changed_cold(dm, id);
        }
    }
}

// Whether an attribute makes a declaration more than a declaration.
BUSTER_WF_COLD
static uint8_t wf_dm_attr_class_cold(const WfEngine* eng, uint32_t id)
{
    // The first three name another declaration by a string.
    static const char* const wf_dm_acts[] = {
        "alias", "ifunc", "weakref", "constructor", "destructor", "section", "used", "weak", "cleanup", "retain", "init_priority", "tls_model",
    };
    const uint8_t* b = wf_ident_ptr(eng, id);
    uint32_t n = (uint32_t)eng->ident_str_len[id];
    if (n > 4u && b[0] == '_' && b[1] == '_' && b[n - 1u] == '_' && b[n - 2u] == '_')
    {
        b += 2;
        n -= 4u;
    }
    uint8_t result = 1u;
    for (uint32_t a = 0u; a < sizeof(wf_dm_acts) / sizeof(wf_dm_acts[0]); a += 1u)
    {
        result = strlen(wf_dm_acts[a]) == n && memcmp(wf_dm_acts[a], b, n) == 0 ? (a < 3u ? 4u : 2u) : result;
    }
    return n == 10u && memcmp(b, "visibility", 10u) == 0 ? 3u : result;
}

// An attribute group from p, after its keyword; returns the place after it. An attribute that makes a declaration
// more than a declaration keeps the item from waiting.
BUSTER_WF_COLD
static uint32_t wf_dm_attribute_cold(WfDmScan* s, uint32_t p, uint32_t e)
{
    uint32_t r = p;
    if (p < e && s->k[p] == WF_TOK_LPAREN)
    {
        r = wf_dm_group_end(s->k, s->brk, p, e);
        for (uint32_t j = p; j < r; j += 1u)
        {
            if (s->k[j] == WF_TOK_IDENT)
            {
                uint8_t* const cls = &s->dm->attr[s->d[j]];
                if (*cls == 0u)
                {
                    *cls = wf_dm_attr_class_cold(s->eng, s->d[j]);
                }
                s->ok = s->ok && *cls != 2u;
                s->whole = s->whole || *cls == 4u;
                s->marks = s->marks || *cls == 3u;
            }
        }
    }
    else
    {
        s->ok = false;
    }
    return r;
}

// A declaration starts with typedef name id: another segment has to have declared it, unless this one did or the
// engine itself does.
BUSTER_WF_COLD
static void wf_dm_base_cold(WfDmScan* s, uint32_t id)
{
    WfDemand* const dm = s->dm;
    const WfPredefSnap* const snap = s->eng->predef_snap;
    const bool own = dm->def_mark[id] == dm->def_no || (snap != NULL && snap->valid && id <= snap->ident_count && snap->binds[id] != 0u);
    if (!own && dm->word_count + s->base_n + 1u < BUSTER_WF_DM_MAX_WORDS)
    {
        s->base_n = wf_dm_add_word_cold(dm->words + dm->word_count, s->base_n, id);
    }
    else if (!own)
    {
        s->ok = false;
    }
}

// The tags and enumerators that the declaration specifiers in [p, e) declare.
BUSTER_WF_COLD
static void wf_dm_tags_cold(WfDmScan* s, uint32_t p, uint32_t e)
{
    const uint8_t* const k = s->k;
    for (uint32_t j = p; j < e; j += 1u)
    {
        const uint8_t t = k[j];
        if (t == WF_TOK_KW_STRUCT || t == WF_TOK_KW_UNION || t == WF_TOK_KW_ENUM)
        {
            uint32_t q = j + 1u;
            while (q < e && k[q] == WF_TOK_KW_ATTRIBUTE)
            {
                q = wf_dm_attribute_cold(s, q + 1u, e);
            }
            uint32_t tag = 0u;
            if (q < e && k[q] == WF_TOK_IDENT)
            {
                tag = s->d[q];
                q += 1u;
            }
            const bool defines = q < e && k[q] == WF_TOK_LBRACE;
            if (tag != 0u)
            {
                wf_dm_declare_cold(s, tag, !defines);
            }
            if (defines && t == WF_TOK_KW_ENUM)
            {
                const uint32_t end = wf_dm_group_end(k, s->brk, q, e);
                uint32_t depth = 0u;
                bool at = true;
                for (uint32_t c = q + 1u; c + 1u < end; c += 1u)
                {
                    const uint8_t u = k[c];
                    if (at && u == WF_TOK_IDENT)
                    {
                        wf_dm_declare_cold(s, s->d[c], false);
                    }
                    at = false;
                    if (u == WF_TOK_LPAREN || u == WF_TOK_LBRACE || u == WF_TOK_LBRACKET)
                    {
                        depth += 1u;
                    }
                    else if (u == WF_TOK_RPAREN || u == WF_TOK_RBRACE || u == WF_TOK_RBRACKET)
                    {
                        depth -= 1u;
                    }
                    else if (u == WF_TOK_COMMA && depth == 0u)
                    {
                        at = true;
                    }
                }
            }
        }
    }
}

// Whether the item in [i, e) may wait for a mention, and which names it declares. body: it ends in a function's body.
BUSTER_WF_COLD
static bool wf_dm_item_cold(WfDmScan* s, uint32_t i, uint32_t e, bool body)
{
    const uint8_t* const k = s->k;
    const uint32_t* const d = s->d;
    uint32_t p = i;
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    bool is_inline = false;
    bool typed = false;
    uint32_t tag = 0u;
    bool tag_defined = false;
    bool more = true;
    while (more && p < e && s->ok)
    {
        const uint8_t t = k[p];
        if (t == WF_TOK_KW_TYPEDEF || t == WF_TOK_KW_EXTERN || t == WF_TOK_KW_STATIC || t == WF_TOK_KW_INLINE)
        {
            is_typedef = is_typedef || t == WF_TOK_KW_TYPEDEF;
            is_extern = is_extern || t == WF_TOK_KW_EXTERN;
            is_static = is_static || t == WF_TOK_KW_STATIC;
            is_inline = is_inline || t == WF_TOK_KW_INLINE;
            p += 1u;
        }
        else if (t == WF_TOK_KW_CONST || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_RESTRICT || t == WF_TOK_KW_NORETURN || t == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else if ((t >= WF_TOK_KW_FLOAT128 && t <= WF_TOK_KW_SIGNED) || t == WF_TOK_KW_BOOL || t == WF_TOK_KW_FLOAT || t == WF_TOK_KW_DOUBLE ||
                 t == WF_TOK_KW_INT128 || t == WF_TOK_KW_COMPLEX)
        {
            typed = true;
            p += 1u;
        }
        else if (t == WF_TOK_KW_ATTRIBUTE)
        {
            p = wf_dm_attribute_cold(s, p + 1u, e);
        }
        else if (t == WF_TOK_KW_TYPEOF && p + 1u < e && k[p + 1u] == WF_TOK_LPAREN)
        {
            typed = true;
            p = wf_dm_group_end(k, s->brk, p + 1u, e);
        }
        else if (wf_tok_is_atomic_kw(t, d[p]))
        {
            // A qualifier, or with parentheses the type: `_Atomic(T)`.
            uint32_t q = p + 1u;
            if (q < e && k[q] == WF_TOK_LPAREN)
            {
                typed = true;
                q += 1u;
                while (q < e && (k[q] == WF_TOK_KW_CONST || k[q] == WF_TOK_KW_VOLATILE))
                {
                    q += 1u;
                }
                if (q < e && k[q] == WF_TOK_IDENT)
                {
                    wf_dm_base_cold(s, d[q]);
                }
                q = wf_dm_group_end(k, s->brk, p + 1u, e);
            }
            p = q;
        }
        else if (t == WF_TOK_KW_STRUCT || t == WF_TOK_KW_UNION || t == WF_TOK_KW_ENUM)
        {
            typed = true;
            p += 1u;
            while (p < e && k[p] == WF_TOK_KW_ATTRIBUTE)
            {
                p = wf_dm_attribute_cold(s, p + 1u, e);
            }
            if (p < e && k[p] == WF_TOK_IDENT)
            {
                tag = d[p];
                p += 1u;
            }
            if (p < e && k[p] == WF_TOK_LBRACE)
            {
                tag_defined = true;
                p = wf_dm_group_end(k, s->brk, p, e);
            }
        }
        else if (t == WF_TOK_IDENT && !typed)
        {
            typed = true;
            wf_dm_base_cold(s, d[p]);
            p += 1u;
        }
        else
        {
            more = false;
        }
    }
    const uint32_t spec_end = p;
    if (s->ok)
    {
        wf_dm_tags_cold(s, i, spec_end);
    }
    s->ok = s->ok && typed;
    if (s->ok && p < e && k[p] == WF_TOK_SEMI)
    {
        // Only a tag is declared: `struct tag;` declares it like a definition does.
        s->ok = !is_static && !is_extern && !is_typedef && !is_inline && p + 1u == e && (tag_defined || tag != 0u);
        if (s->ok && !tag_defined)
        {
            wf_dm_declare_cold(s, tag, false);
        }
    }
    else
    {
        bool done = false;
        while (s->ok && !done)
        {
            uint32_t name = 0u;
            bool plain = true; // no `*` or `(` before the name
            while (s->ok && name == 0u)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_STAR || t == WF_TOK_LPAREN || t == WF_TOK_KW_CONST || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_RESTRICT ||
                    (p < e && wf_tok_is_atomic_kw(t, d[p])))
                {
                    plain = plain && t != WF_TOK_STAR && t != WF_TOK_LPAREN;
                    p += 1u;
                }
                else if (t == WF_TOK_KW_ATTRIBUTE)
                {
                    p = wf_dm_attribute_cold(s, p + 1u, e);
                }
                else if (t == WF_TOK_IDENT)
                {
                    name = d[p];
                    p += 1u;
                }
                else
                {
                    s->ok = false;
                }
            }
            const bool is_fn = p < e && k[p] == WF_TOK_LPAREN;
            if (s->ok)
            {
                wf_dm_declare_cold(s, name, false);
                // An object that is not `extern` is a definition; a static one waits only as an inline function.
                s->ok = is_typedef || is_fn || (is_extern && !is_static);
                // An array needs a complete struct, whose definition has to come with it.
                s->ok = s->ok && !(plain && p < e && k[p] == WF_TOK_LBRACKET && tag != 0u && !tag_defined && s->dm->def_mark[tag] != s->dm->def_no);
                if (is_typedef && s->ok)
                {
                    s->dm->def_mark[name] = s->dm->def_no;
                    s->tdef_n = wf_dm_add_word_cold(s->dm->tdef_words, s->tdef_n, name);
                    s->whole = s->whole || s->tdef_n >= BUSTER_WF_DM_TDEF_WORDS;
                    s->tdef_n -= s->tdef_n >= BUSTER_WF_DM_TDEF_WORDS ? 1u : 0u;
                }
            }
            const uint32_t declared = name;
            bool next = false;
            while (s->ok && !done && !next)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_LBRACE)
                {
                    // Only a static inline function emits nothing when nothing calls it, whatever else declares it.
                    s->ok = body && is_fn && is_inline && is_static;
                    p = wf_dm_group_end(k, s->brk, p, e);
                    s->ok = s->ok && p == e;
                    done = true;
                }
                else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
                {
                    p = wf_dm_group_end(k, s->brk, p, e);
                }
                else if (t == WF_TOK_KW_ATTRIBUTE)
                {
                    p = wf_dm_attribute_cold(s, p + 1u, e);
                }
                else if (t == WF_TOK_KW_ASM && p + 1u < e && k[p + 1u] == WF_TOK_LPAREN)
                {
                    s->marks = true;
                    p = wf_dm_group_end(k, s->brk, p + 1u, e);
                }
                else if (t == WF_TOK_COMMA)
                {
                    p += 1u;
                    next = true;
                }
                else if (t == WF_TOK_SEMI)
                {
                    p += 1u;
                    s->ok = p == e && !body;
                    done = true;
                }
                else if (t == WF_TOK_RPAREN || t == WF_TOK_KW_NORETURN || t == WF_TOK_KW_CONST || t == WF_TOK_KW_VOLATILE)
                {
                    p += 1u;
                }
                else
                {
                    s->ok = false;
                }
            }
            if (s->marks && declared != 0u)
            {
                s->dm->marked[declared >> 6] |= UINT64_C(1) << (declared & 63u);
            }
        }
    }
    if (s->ok && tag_defined && tag != 0u)
    {
        s->dm->def_mark[tag] = s->dm->def_no;
    }
    return s->ok;
}

// The end of the item that starts at i: after its `;`, or after its body's `}`. 0 when it does not end before n. stops
// are the tokens that matter: brackets, `;`, `=` and the keywords of tags.
BUSTER_WF_COLD
static uint32_t wf_dm_item_end_cold(const uint8_t* k, const uint64_t* brk, const uint64_t* stops, uint32_t i, uint32_t n, bool* out_body)
{
    uint32_t end = 0u;
    bool init = false;
    bool stop = false;
    uint32_t tag = UINT32_MAX; // the last `struct`, `union` or `enum`
    *out_body = false;
    uint32_t j = i;
    while (!stop)
    {
        j = wf_dm_next_bit(stops, j, n);
        const uint8_t t = j < n ? k[j] : (uint8_t)WF_TOK_EOF;
        if (t == WF_TOK_SEMI)
        {
            end = j + 1u;
            stop = true;
        }
        else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
        {
            // An attribute group between `struct` and its tag leaves a brace the member list.
            const uint32_t g = wf_dm_group_end(k, brk, j, n);
            tag = tag != UINT32_MAX && k[j - 1u] == WF_TOK_KW_ATTRIBUTE ? tag + (g - j) + 1u : UINT32_MAX;
            j = g;
        }
        else if (t == WF_TOK_LBRACE)
        {
            const uint32_t g = wf_dm_group_end(k, brk, j, n);
            // Members follow the keyword at once, or its tag.
            const bool members = tag != UINT32_MAX && (j == tag + 1u || (j == tag + 2u && k[j - 1u] == WF_TOK_IDENT));
            if (k[g - 1u] != WF_TOK_RBRACE || j == i)
            {
                stop = true;
            }
            else if (!members && !init)
            {
                *out_body = true;
                end = g;
                stop = true;
            }
            j = g;
            tag = UINT32_MAX;
        }
        else if (t == WF_TOK_ASSIGN)
        {
            init = true;
            j += 1u;
        }
        else if (t == WF_TOK_KW_STRUCT || t == WF_TOK_KW_UNION || t == WF_TOK_KW_ENUM)
        {
            tag = j;
            j += 1u;
        }
        else
        {
            stop = true; // a closing bracket that nothing opened, or the end
        }
    }
    return end;
}

// Splits the segment's tokens [a, b) of the replay pool into items and enters the names that they declare, and those
// of its macro definitions [mac_a, mac_b). Its number + 1.
BUSTER_WF_COLD
static uint32_t wf_dm_index_seg_cold(WfEngine* eng, WfDemand* dm, uint32_t var, uint32_t no, uint32_t a, uint32_t b,
                                     uint32_t mac_a, uint32_t mac_b, bool has_lit)
{
    uint32_t result = 0u;
    if (dm->seg_count < BUSTER_WF_DM_MAX_SEGS)
    {
        const WfHdrReplayPool* const pool = eng->hdr_pool;
        const uint8_t* const k = pool->tok_kind + a;
        const uint32_t* const d = pool->tok_data + a;
        const uint32_t n = b - a;
        const uint32_t seg = dm->seg_count;
        const uint32_t item0 = dm->item_count;
        uint64_t* const brk = dm->brk;
        uint64_t* const stops = dm->stops;
        bool pragmas = false;
        for (uint32_t j = 0u; j < n; j += 64u)
        {
            const uint32_t r = n - j;
            const __mmask64 in = r >= 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << r) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi8(in, (const void*)(k + j));
            // The six brackets are the kinds 16 to 21, then comes `;`.
            const uint64_t m = (uint64_t)_mm512_mask_cmplt_epu8_mask(in, _mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)), _mm512_set1_epi8(6));
            brk[j >> 6] = m;
            stops[j >> 6] = m | (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_ASSIGN))) |
                            (uint64_t)_mm512_mask_cmplt_epu8_mask(in, _mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)), _mm512_set1_epi8(3));
            pragmas = pragmas || _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) != 0u;
        }
        uint32_t i = 0u;
        WfDmScan s = { .dm = dm, .k = k, .d = d, .eng = eng, .brk = brk };
        const uint32_t always0 = dm->always_count;
        bool lazy = eng->dm_items;
        dm->def_no += 1u;
        while (lazy && i < n)
        {
            bool body = false;
            const bool pragma = k[i] == WF_TOK_PRAGMA_PACK;
            const uint32_t e = pragma ? i + 1u : wf_dm_item_end_cold(k, brk, stops, i, n, &body);
            lazy = e != 0u && dm->item_count < BUSTER_WF_DM_MAX_ITEMS && e - i <= UINT16_MAX;
            if (lazy && (pragma || e > i + 1u))
            {
                const uint32_t it = dm->item_count;
                s.item = it;
                s.ok = !pragma;
                s.marks = false;
                // What isn't known to wait well comes with every unit: a definition, an assertion, a pragma or a declaration around one.
                if (pragma || !wf_dm_item_cold(&s, i, e, body) || (pragmas && memchr(k + i, WF_TOK_PRAGMA_PACK, e - i) != NULL))
                {
                    dm->always[dm->always_count] = it;
                    dm->always_count += 1u;
                }
                lazy = !s.whole;
                dm->items[it] = (WfDmItem){ .tok = a + i, .tok_n = (uint16_t)(e - i), .seg = (uint16_t)seg };
                dm->item_count += 1u;
            }
            i = e != 0u ? e : n;
        }
        // The names of a segment that is not lazy stay in the index: their items' segment is never active.
        dm->segs[seg] = (WfDmSeg){
            .var = var,
            .no = no,
            .item = item0,
            .item_n = dm->item_count - item0,
            .always = always0,
            .always_n = dm->always_count - always0,
            .lazy = lazy,
            .has_lit = has_lit,
            .tok_n = n,
        };
        dm->seg_count += 1u;
        result = seg + 1u;
        {
            // The typedef names that it needs are in words already; those that it declares follow.
            WfDmSeg* const sg = &dm->segs[seg];
            sg->base = dm->word_count;
            sg->base_n = (uint16_t)s.base_n;
            dm->word_count += s.base_n;
            const uint32_t tn = dm->word_count + s.tdef_n < BUSTER_WF_DM_MAX_WORDS ? s.tdef_n : 0u;
            memcpy(dm->words + dm->word_count, dm->tdef_words, (size_t)tn * sizeof(WfBakedBit));
            sg->tdef_n = (uint16_t)tn;
            dm->word_count += tn;
        }
        wf_dm_index_macs_cold(pool, dm, seg, mac_a, mac_b);
    }
    return result;
}

// ---------------------------------------------------------------------------
// A unit
// ---------------------------------------------------------------------------

// Whether the tile's tokens before fill end between two declarations.
static bool wf_dm_at_file_scope(WfEngine* eng, WfDemand* dm, uint32_t fill)
{
    const uint8_t* const k = eng->tile->kind;
    uint32_t i = dm->depth_pos;
    int32_t depth = dm->depth;
    const __m512i open_a = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    while (i < fill)
    {
        // The six brackets have the kinds 16 to 21, the opening ones even.
        const uint32_t r = fill - i;
        const __mmask64 m = r >= 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << r) - 1u);
        const __m512i v = _mm512_sub_epi8(_mm512_maskz_loadu_epi8(m, (const void*)(k + i)), open_a);
        const uint64_t br = (uint64_t)_mm512_mask_cmplt_epu8_mask(m, v, _mm512_set1_epi8(6));
        const uint64_t odd = (uint64_t)_mm512_test_epi8_mask(v, _mm512_set1_epi8(1));
        depth += (int32_t)__builtin_popcountll(br & ~odd) - (int32_t)__builtin_popcountll(br & odd);
        i += 64u;
    }
    dm->depth_pos = fill;
    dm->depth = depth;
    while (fill > 0u && k[fill - 1u] == WF_TOK_PRAGMA_PACK)
    {
        fill -= 1u;
    }
    return depth == 0 && (fill == 0u || k[fill - 1u] == WF_TOK_SEMI);
}

// The index's record of a variant's segment, made at its first replay. NULL when this replay can't use one.
BUSTER_WF_WARM_FE
static WfDmSeg* wf_dm_seg_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t seg_no, uint16_t* slot, uint32_t a, uint32_t b, uint32_t mac_a, uint32_t mac_b)
{
    WfDmSeg* result = NULL;
    WfDemand* const dm = wf_dm_ensure_cold(eng);
    if (dm != NULL)
    {
        uint32_t s = *slot;
        if (BUSTER_UNLIKELY(s == 0u))
        {
            s = wf_dm_index_seg_cold(eng, dm, (uint32_t)(v - eng->hdr_pool->vars), seg_no, a, b, mac_a, mac_b, v->i64_count != 0u || v->has_float != 0u);
            *slot = (uint16_t)s;
        }
        result = s != 0u ? &dm->segs[s - 1u] : NULL;
    }
    return result;
}

// A replayed segment reaches the tile at fill. True when it is active and its tokens wait.
BUSTER_WF_WARM_FE
static bool wf_dm_activate_cold(WfEngine* eng, WfDmSeg* sg, uint32_t fill, uint32_t i64_base, uint32_t f64_base)
{
    WfDemand* const dm = eng->dm;
    // A header without a guard may come twice: its second copy joins the tile.
    bool result = sg->lazy && !eng->dm_full && !dm->filled && sg->unit != dm->unit && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail &&
                  dm->act_count < BUSTER_WF_DM_MAX_ACTS && dm->unit_items + sg->item_n <= BUSTER_WF_DM_UNIT_ITEMS && wf_dm_at_file_scope(eng, dm, fill);
    const WfBakedBit* const base = dm->words + sg->base;
    uint64_t missing = 0u;
    for (uint32_t i = 0u; i < sg->base_n; i += 1u)
    {
        missing |= base[i].m & ~dm->known[base[i].w];
    }
    result = result && missing == 0u;
    for (uint32_t i = sg->base_n; i < (uint32_t)sg->base_n + sg->tdef_n; i += 1u)
    {
        dm->known[base[i].w] |= base[i].m;
        dm->known_top = base[i].w >= dm->known_top ? base[i].w + 1u : dm->known_top;
    }
    if (result)
    {
        sg->unit = dm->unit;
        sg->act = dm->act_count;
        dm->acts[dm->act_count] = (WfDmAct){ .seg = (uint32_t)(sg - dm->segs), .pos = fill, .first = dm->unit_items, .i64_base = i64_base, .f64_base = f64_base };
        dm->act_count += 1u;
        dm->unit_items += sg->item_n;
        dm->unit_always += sg->always_n;
        dm->stat_lazy += 1u;
    }
    else
    {
        dm->stat_eager += 1u;
    }
    return result;
}

// ---------------------------------------------------------------------------
// Edges: a whole own #include from a known state
// ---------------------------------------------------------------------------

static inline uint64_t wf_dm_mix(uint64_t env, uint64_t x)
{
    const uint64_t h = (env ^ x) * UINT64_C(0x9e3779b97f4a7c15);
    return env != 0u ? (h ^ (h >> 29)) | 1u : 0u;
}

// The unit's own text is at an #include of header vidx, which it will enter. Returns the edge to take, + 1, or 0.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_own_include_cold(WfEngine* eng, uint32_t vidx, bool usable)
{
    WfDemand* const dm = eng->dm;
    uint32_t result = 0u;
    uint64_t env = dm->env;
    for (uint32_t i = 0u; i < dm->own_n && env != 0u; i += 1u)
    {
        const uint32_t id = dm->own[i];
        uint64_t dh = 0u;
        const bool defined = ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u && wf_mac_hash_of(eng, id, &dh);
        env = wf_dm_mix(env, ((uint64_t)id << 1) + (defined ? 1u : 0u));
        env = wf_dm_mix(env, defined ? dh : 0u);
    }
    dm->own_n = 0u;
    dm->building = 0u;
    if (env != 0u && usable)
    {
        uint32_t slot = (uint32_t)((env ^ ((uint64_t)vidx * UINT64_C(0xbf58476d1ce4e5b9))) >> 40) & (BUSTER_WF_DM_EDGE_HT - 1u);
        uint32_t e = dm->edge_ht[slot];
        while (e != 0u && (dm->edges[e - 1u].env != env || dm->edges[e - 1u].vidx != vidx))
        {
            slot = (slot + 1u) & (BUSTER_WF_DM_EDGE_HT - 1u);
            e = dm->edge_ht[slot];
        }
        if (e == 0u && dm->edge_count + 1u < BUSTER_WF_DM_MAX_EDGES)
        {
            dm->edges[dm->edge_count] = (WfDmEdge){ .env = env, .vidx = vidx, .state = 1u };
            dm->edge_count += 1u;
            dm->edge_ht[slot] = (uint16_t)dm->edge_count;
        }
        else if (e != 0u && dm->edges[e - 1u].state == 1u)
        {
            dm->building = e;
        }
        else if (e != 0u && dm->edges[e - 1u].state == 2u)
        {
            result = e;
        }
    }
    dm->env = wf_dm_mix(env, (uint64_t)vidx + (UINT64_C(1) << 40));
    return result;
}

// Word w of the temporary sets, cleared at its first use.
static inline uint32_t wf_dm_tmp_word(WfDemand* dm, uint32_t w, uint32_t n)
{
    if (dm->tmp_mark[w] != dm->tmp_no)
    {
        dm->tmp_mark[w] = dm->tmp_no;
        dm->tmp_a[w] = 0u;
        dm->tmp_b[w] = 0u;
        dm->tmp_words[n] = w;
        n += 1u;
    }
    return n;
}

// Of the names that several segments define, which definition the edge's segments leave.
BUSTER_WF_WARM_FE
static void wf_dm_edge_shares_cold(WfDemand* dm, WfDmEdge* e)
{
    WfDmSeg* const macs = &dm->segs[e->macs];
    const uint32_t* const path = dm->paths + e->path + e->op_n;
    macs->shared = 0u;
    dm->mark += 1u;
    for (uint32_t i = e->path_n; i > 0u;)
    {
        i -= 1u;
        for (uint32_t h = dm->segs[path[i]].shared; h != 0u && dm->share_count + 1u < BUSTER_WF_DM_MAX_SHARES; h = dm->shares[h].next)
        {
            const uint32_t id = dm->shares[h].id;
            if (dm->in_item[id] != dm->mark)
            {
                dm->in_item[id] = dm->mark;
                wf_dm_share_cold(dm, e->macs, id, dm->shares[h].eff);
            }
        }
    }
    e->share_gen = dm->share_gen;
}

// The walk that building asked for took the segments in walk, all of them waiting: keeps it.
BUSTER_WF_WARM_FE
static void wf_dm_edge_keep_cold(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    WfDmEdge* const e = &dm->edges[dm->building - 1u];
    dm->building = 0u;
    e->state = 3u;
    if (dm->walk_n <= BUSTER_WF_DM_MAX_PATH && dm->seg_count + 1u < BUSTER_WF_DM_MAX_SEGS && dm->path_count + 2u * dm->walk_n <= BUSTER_WF_DM_MAX_PATHS &&
        dm->word_count + 8192u <= BUSTER_WF_DM_MAX_WORDS && dm->condfx_count + 1u < BUSTER_WF_DM_MAX_CONDFX)
    {
        WfDmSeg macs = { .var = UINT32_MAX, .word = dm->word_count, .macs_lazy = true };
        WfDmCondFx fx;
        memset(&fx, 0, sizeof(fx));
        // The names that are macros after it, and those that are not.
        uint32_t n = 0u;
        dm->tmp_no += 1u;
        for (uint32_t i = 0u; i < dm->walk_n; i += 1u)
        {
            const WfDmSeg* const sg = &dm->segs[dm->walk[i]];
            const WfBakedBit* const w = dm->words + sg->word;
            for (uint32_t j = 0u; j < (uint32_t)sg->word_n + sg->undef_n && n < 4000u; j += 1u)
            {
                n = wf_dm_tmp_word(dm, w[j].w, n);
                uint64_t* const on = j < sg->word_n ? &dm->tmp_a[w[j].w] : &dm->tmp_b[w[j].w];
                uint64_t* const off = j < sg->word_n ? &dm->tmp_b[w[j].w] : &dm->tmp_a[w[j].w];
                *on |= w[j].m;
                *off &= ~w[j].m;
            }
            if (sg->condfx != 0u)
            {
                const WfDmCondFx* const f = &dm->condfx[sg->condfx];
                for (uint32_t q = 0u; q < 4u; q += 1u)
                {
                    fx.need[q] |= f->need[q];
                    fx.have[q] |= f->have[q];
                }
                fx.lost = fx.lost || f->lost;
            }
            e->path_n += 1u;
        }
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                const uint32_t w = dm->tmp_words[i];
                const uint64_t m = pass == 0u ? dm->tmp_a[w] : dm->tmp_b[w];
                if (m != 0u)
                {
                    dm->words[dm->word_count] = (WfBakedBit){ .m = m, .w = w };
                    dm->word_count += 1u;
                    macs.word_n += pass == 0u ? 1u : 0u;
                    macs.undef_n += pass == 0u ? 0u : 1u;
                    macs.mac_n += pass == 0u ? (uint32_t)__builtin_popcountll(m) : 0u;
                    macs.top = pass == 0u && w >= macs.top ? w + 1u : macs.top;
                }
            }
        }
        // The typedef names that it needs from before it, and those that it declares.
        n = 0u;
        dm->tmp_no += 1u;
        e->path = dm->path_count;
        for (uint32_t i = 0u; i < dm->walk_n; i += 1u)
        {
            const WfDmSeg* const sg = &dm->segs[dm->walk[i]];
            if (sg->tok_n != 0u)
            {
                const WfBakedBit* const b = dm->words + sg->base;
                for (uint32_t j = 0u; j < (uint32_t)sg->base_n + sg->tdef_n && n < 4000u; j += 1u)
                {
                    n = wf_dm_tmp_word(dm, b[j].w, n);
                    dm->tmp_a[b[j].w] |= j < sg->base_n ? b[j].m & ~dm->tmp_b[b[j].w] : 0u;
                    dm->tmp_b[b[j].w] |= j < sg->base_n ? 0u : b[j].m;
                }
                dm->paths[dm->path_count] = dm->walk[i];
                dm->path_count += 1u;
                e->op_n += 1u;
                e->item_n += sg->item_n;
            }
        }
        macs.base = dm->word_count;
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                const uint32_t w = dm->tmp_words[i];
                const uint64_t m = pass == 0u ? dm->tmp_a[w] : dm->tmp_b[w];
                if (m != 0u)
                {
                    dm->words[dm->word_count] = (WfBakedBit){ .m = m, .w = w };
                    dm->word_count += 1u;
                    macs.base_n += pass == 0u ? 1u : 0u;
                    macs.tdef_n += pass == 0u ? 0u : 1u;
                }
            }
        }
        memcpy(dm->paths + dm->path_count, dm->walk, (size_t)dm->walk_n * sizeof(uint32_t));
        dm->path_count += dm->walk_n;
        dm->condfx[dm->condfx_count] = fx;
        macs.condfx = dm->condfx_count;
        dm->condfx_count += 1u;
        e->macs = dm->seg_count;
        dm->segs[dm->seg_count] = macs;
        dm->seg_count += 1u;
        wf_dm_edge_shares_cold(dm, e);
        e->quiet = dm->cond_quiet;
        e->state = 2u;
        dm->stat_edges += 1u;
    }
}

// Takes edge e at fill. False, with nothing done, when some segment of it can't wait here.
BUSTER_WF_WARM_FE
static bool wf_dm_edge_take_cold(WfEngine* eng, WfDmEdge* e, uint32_t fill)
{
    WfDemand* const dm = eng->dm;
    const WfDmSeg* const macs = &dm->segs[e->macs];
    const uint32_t* const ops = dm->paths + e->path;
    const WfBakedBit* const base = dm->words + macs->base;
    uint64_t missing = 0u;
    for (uint32_t i = 0u; i < macs->base_n; i += 1u)
    {
        missing |= base[i].m & ~dm->known[base[i].w];
    }
    bool ok = missing == 0u && !dm->filled && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail &&
              dm->act_count + e->op_n <= BUSTER_WF_DM_MAX_ACTS && dm->unit_items + e->item_n <= BUSTER_WF_DM_UNIT_ITEMS &&
              (e->op_n == 0u || (!eng->dm_full && wf_dm_at_file_scope(eng, dm, fill)));
    const uint32_t unit = dm->unit;
    for (uint32_t i = 0u; i < e->op_n; i += 1u)
    {
        ok = ok && dm->segs[ops[i]].unit != unit;
    }
    if (ok)
    {
        uint32_t a = dm->act_count;
        uint32_t first = dm->unit_items;
        for (uint32_t i = 0u; i < e->op_n; i += 1u)
        {
            WfDmSeg* const sg = &dm->segs[ops[i]];
            sg->unit = unit;
            sg->act = a;
            dm->acts[a] = (WfDmAct){ .seg = ops[i], .pos = fill, .first = first, .i64_base = UINT32_MAX, .f64_base = UINT32_MAX };
            a += 1u;
            first += sg->item_n;
            dm->unit_always += sg->always_n;
        }
        dm->act_count = a;
        dm->unit_items = first;
        dm->stat_lazy += e->op_n;
        for (uint32_t i = macs->base_n; i < (uint32_t)macs->base_n + macs->tdef_n; i += 1u)
        {
            dm->known[base[i].w] |= base[i].m;
            dm->known_top = base[i].w >= dm->known_top ? base[i].w + 1u : dm->known_top;
        }
        if (BUSTER_UNLIKELY(e->share_gen != dm->share_gen))
        {
            wf_dm_edge_shares_cold(dm, e);
        }
        wf_dm_apply_macs_cold(eng, macs);
        dm->cond_quiet = e->quiet;
        eng->tile->saw_float = eng->tile->saw_float || e->saw_float;
        dm->stat_edge_hits += 1u;
    }
    return ok;
}

// The place of an item in the unit's order, or UINT32_MAX when its segment is not active.
static inline uint32_t wf_dm_order(const WfDemand* dm, uint32_t item)
{
    const WfDmItem* const it = &dm->items[item];
    const WfDmSeg* const sg = &dm->segs[it->seg];
    return sg->unit == dm->unit ? dm->acts[sg->act].first + (item - sg->item) : UINT32_MAX;
}

static inline uint32_t wf_dm_take(WfDemand* dm, uint32_t item, uint32_t order)
{
    // The tokens that it adds, 0 when it was taken before.
    const uint64_t bit = UINT64_C(1) << (order & 63u);
    const uint32_t result = (dm->need[order >> 6] & bit) == 0u ? dm->items[item].tok_n : 0u;
    dm->need[order >> 6] |= bit;
    dm->taken[order] = item;
    return result;
}

// Appends to names, from n on, those of the c identifiers at ids that the unit did not mention before.
static inline uint32_t wf_dm_note(WfDemand* dm, const uint32_t* restrict ids, uint32_t c, uint32_t n)
{
    uint32_t* const restrict seen = dm->seen;
    uint32_t* const restrict names = dm->names;
    const uint32_t unit = dm->unit;
    for (uint32_t j = 0u; j < c; j += 1u)
    {
        const uint32_t id = ids[j];
        const uint32_t was = seen[id];
        seen[id] = unit;
        names[n] = id;
        n += was != unit ? 1u : 0u;
    }
    return n;
}

// The identifiers among cnt tokens, at most BUSTER_WF_DM_SCAN, at out, which has room for 16 more. Returns their number.
static inline uint32_t wf_dm_idents(const uint8_t* restrict kind, const uint32_t* restrict data, uint32_t cnt, uint32_t* restrict out)
{
    const __m128i v_id = _mm_set1_epi8((char)WF_TOK_IDENT);
    const __m128i v_mac = _mm_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint32_t c = 0u;
    for (uint32_t i = 0u; i < cnt; i += 16u)
    {
        const uint32_t r = cnt - i;
        const __mmask16 in = r >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << r) - 1u);
        const __m128i k = _mm_maskz_loadu_epi8(in, (const void*)(kind + i));
        const __mmask16 m = (__mmask16)(_mm_cmpeq_epi8_mask(k, v_id) | _mm_cmpeq_epi8_mask(k, v_mac));
        _mm512_storeu_si512((void*)(out + c), _mm512_maskz_compress_epi32(m, _mm512_maskz_loadu_epi32(m, (const void*)(data + i))));
        c += (uint32_t)__builtin_popcount(m);
    }
    return c;
}

// Appends to names, from n on, the identifiers among the tile's first cnt tokens that some item declares and that the unit
// did not mention before. No branch depends on a token: most names are the unit's own, and which are not is as good as
// random. So all identifiers are gathered first, then the declared ones among them, then the new ones.
static inline uint32_t wf_dm_scan(WfDemand* dm, const uint8_t* restrict kind, const uint32_t* restrict data, uint32_t cnt, uint32_t n)
{
    const uint64_t* const restrict has = dm->has;
    uint32_t ids[BUSTER_WF_DM_SCAN + 16u];
    for (uint32_t i = 0u; i < cnt; i += BUSTER_WF_DM_SCAN)
    {
        const uint32_t c = wf_dm_idents(kind + i, data + i, cnt - i < BUSTER_WF_DM_SCAN ? cnt - i : BUSTER_WF_DM_SCAN, ids);
        uint32_t d = 0u;
        for (uint32_t j = 0u; j < c; j += 1u)
        {
            const uint32_t id = ids[j];
            ids[d] = id;
            d += (uint32_t)((has[id >> 6] >> (id & 63u)) & 1u);
        }
        n = wf_dm_note(dm, ids, d, n);
    }
    return n;
}

// Finds the declared names that an item mentions. A name that is not declared yet, and one that nothing but the item
// declares, is watched instead.
BUSTER_WF_WARM_FE
static void wf_dm_mentions_cold(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t item)
{
    const WfDmItem* const it = &dm->items[item];
    WfDmMention* const me = &dm->mentions_of[item];
    uint32_t ids[BUSTER_WF_DM_SCAN + 16u];
    dm->mark += 1u;
    *me = (WfDmMention){ .first = dm->mention_count, .gen = dm->mention_gen };
    for (uint32_t i = 0u; i < it->tok_n; i += BUSTER_WF_DM_SCAN)
    {
        const uint32_t left = it->tok_n - i;
        const uint32_t c = wf_dm_idents(pool->tok_kind + it->tok + i, pool->tok_data + it->tok + i, left < BUSTER_WF_DM_SCAN ? left : BUSTER_WF_DM_SCAN, ids);
        for (uint32_t j = 0u; j < c; j += 1u)
        {
            const uint32_t id = ids[j];
            const uint64_t bit = UINT64_C(1) << (id & 63u);
            if (dm->in_item[id] != dm->mark)
            {
                dm->in_item[id] = dm->mark;
                const bool own = dm->head[id] == (item | BUSTER_WF_DM_ONE) && (dm->marked[id >> 6] & bit) == 0u;
                if ((dm->has[id >> 6] & bit) == 0u || own)
                {
                    dm->watch[id >> 6] |= bit;
                }
                else
                {
                    dm->mentions[me->first + me->n] = id;
                    me->n += 1u;
                }
            }
        }
    }
    dm->mention_count += me->n;
}

// Appends to names what a taken item mentions.
static inline uint32_t wf_dm_scan_item(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t item, uint32_t n)
{
    if (BUSTER_LIKELY(dm->mentions_of[item].gen == dm->mention_gen))
    {
        n = wf_dm_note(dm, dm->mentions + dm->mentions_of[item].first, dm->mentions_of[item].n, n);
    }
    else if (dm->mention_count + dm->items[item].tok_n <= BUSTER_WF_DM_MAX_MENTIONS)
    {
        wf_dm_mentions_cold(dm, pool, item);
        n = wf_dm_note(dm, dm->mentions + dm->mentions_of[item].first, dm->mentions_of[item].n, n);
    }
    else
    {
        n = wf_dm_scan(dm, pool->tok_kind + dm->items[item].tok, pool->tok_data + dm->items[item].tok, dm->items[item].tok_n, n);
    }
    return n;
}

// The unit mentions id: the active items that declare it are taken. Returns the tokens that they add.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_follow_cold(WfDemand* dm, uint32_t id)
{
    uint32_t first = UINT32_MAX;
    uint32_t first_item = 0u;
    uint32_t added = 0u;
    for (uint32_t r = dm->head[id]; r != 0u; r = dm->refs[r].next)
    {
        const uint32_t item = dm->refs[r].item & ~BUSTER_WF_DM_WEAK;
        const uint32_t order = wf_dm_order(dm, item);
        if (order != UINT32_MAX)
        {
            if ((dm->refs[r].item & BUSTER_WF_DM_WEAK) == 0u)
            {
                added += wf_dm_take(dm, item, order);
            }
            if (order < first)
            {
                first = order;
                first_item = item;
            }
        }
    }
    if (first != UINT32_MAX)
    {
        added += wf_dm_take(dm, first_item, first);
    }
    return added;
}

// Copies a variant's literals into the unit's pools: where they start there.
BUSTER_WF_WARM_FE
static void wf_hdr_copy_lits_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t* i64_base, uint32_t* f64_base)
{
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    *i64_base = eng->i64_count;
    *f64_base = eng->f64_count;
    if (eng->i64_count + v->i64_count >= BUSTER_WF_MAX_I64_POOL || eng->f64_count + v->f64_count >= BUSTER_WF_MAX_F64_POOL)
    {
        wf_fail_cold(eng, "literal pool exhausted");
    }
    else
    {
        for (uint32_t i = 0u; i < v->i64_count; i += 1u)
        {
            const WfHdrI64Lit lit = pool->i64s[v->i64_start + i];
            const uint32_t dst = wf_literal_slot(eng, &eng->i64_count);
            eng->i64_pool[dst] = lit.val;
            eng->i64_type[dst] = lit.ty;
            eng->i64_is_ll[dst] = lit.is_ll;
            eng->i64_src[dst] = 0u;
        }
        for (uint32_t i = 0u; i < v->f64_count; i += 1u)
        {
            const WfHdrF64Lit flt = pool->f64s[v->f64_start + i];
            const uint32_t dst = wf_literal_slot(eng, &eng->f64_count);
            eng->f64_pool[dst] = flt.bits;
            eng->f64_kind[dst] = flt.kind;
            eng->f64_ld_hi[dst] = flt.ld_hi;
            eng->f64_src[dst] = 0u;
        }
    }
}

// Asks each identifier once whether mentioning it mentions another name. `__builtin_f` stands for f, too: its list is
// one entry with f in place of an item. An attribute that takes a function's name as a string has an empty list.
BUSTER_WF_WARM_FE
static void wf_dm_new_names_cold(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    if (dm->named == 0u)
    {
        static const char* const wf_dm_quoting[] = { "alias", "__alias__", "ifunc", "__ifunc__", "weakref", "__weakref__" };
        for (uint32_t a = 0u; a < sizeof(wf_dm_quoting) / sizeof(wf_dm_quoting[0]); a += 1u)
        {
            const uint32_t id = wf_intern_one(eng, (const uint8_t*)wf_dm_quoting[a], (uint32_t)strlen(wf_dm_quoting[a]), NULL);
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
        }
    }
    const uint32_t end = eng->ident_count;
    for (uint32_t id = dm->named + 1u; id <= end; id += 1u)
    {
        // Every spelling has eight readable bytes: the string pool and the source are padded.
        uint64_t head8;
        const uint8_t* const p = wf_ident_ptr(eng, id);
        memcpy(&head8, p, 8u);
        const uint32_t n = (uint32_t)eng->ident_str_len[id];
        if (BUSTER_UNLIKELY(head8 == UINT64_C(0x69746c6975625f5f) && n > 10u && p[8] == 'n' && p[9] == '_' && dm->head[id] == 0u && dm->ref_count + 1u < BUSTER_WF_DM_MAX_REFS))
        {
            char name[256];
            const uint32_t len = n - 10u < sizeof(name) ? n - 10u : (uint32_t)sizeof(name);
            memcpy(name, p + 10u, len);
            const uint32_t to = wf_intern_one(eng, (const uint8_t*)name, len, NULL);
            dm->refs[dm->ref_count] = (WfDmRef){ .item = to, .next = UINT32_MAX };
            dm->head[id] = dm->ref_count;
            dm->ref_count += 1u;
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
        }
    }
    dm->named = end;
}

// The tile has an attribute that names a function by a string: every string after a `(` counts as a mention.
BUSTER_WF_COLD
static uint32_t wf_dm_strings_cold(WfEngine* eng, uint32_t end, uint32_t n)
{
    WfDemand* const dm = eng->dm;
    const WfTile* const tile = eng->tile;
    for (uint32_t i = 1u; i < end; i += 1u)
    {
        if (tile->kind[i] == WF_TOK_STR && tile->kind[i - 1u] == WF_TOK_LPAREN && tile->data[i] < eng->src_arena_cap)
        {
            const uint8_t* const p = eng->src + tile->data[i];
            uint32_t len = 1u;
            while (p[0] == '"' && len < 256u && wf_ident_char_lut[p[len]] != 0u)
            {
                len += 1u;
            }
            if (len > 1u && p[len] == '"')
            {
                const uint32_t id = wf_intern_one(eng, p + 1, len - 1u, NULL);
                const uint8_t kind = WF_TOK_IDENT;
                n = wf_dm_scan(dm, &kind, &id, 1u, n);
            }
        }
    }
    return n;
}

// Whether the unit has a symbol that no token named and that a waiting header declared with a visibility or an
// assembler name.
BUSTER_WF_WARM_FE
static bool wf_dm_implicit_cold(const WfEngine* eng)
{
    const WfDemand* const dm = eng->dm;
    bool result = false;
    if (dm != NULL && dm->filled && !dm->whole)
    {
        for (uint32_t i = 0u; i < eng->sym_dirty_count && i < 2048u; i += 1u)
        {
            const uint32_t id = eng->sym_dirty_ids[i];
            result = result || (((dm->marked[id >> 6] >> (id & 63u)) & 1u) != 0u && dm->seen[id] != dm->unit);
        }
    }
    return result;
}

// Copies n tokens; what stands after them stays. Most items have fewer than 64: no branch depends on how many.
static inline void wf_dm_copy_toks(uint8_t* restrict dk, uint32_t* restrict dd, const uint8_t* restrict sk, const uint32_t* restrict sd, uint32_t n)
{
    uint32_t i = 0u;
    while (BUSTER_UNLIKELY(n - i > 64u))
    {
        _mm512_storeu_si512((void*)(dk + i), _mm512_loadu_si512((const void*)(sk + i)));
        for (uint32_t q = 0u; q < 64u; q += 16u)
        {
            _mm512_storeu_si512((void*)(dd + i + q), _mm512_loadu_si512((const void*)(sd + i + q)));
        }
        i += 64u;
    }
    const __mmask64 m = (__mmask64)(~UINT64_C(0) >> (64u - (n - i)));
    _mm512_mask_storeu_epi8((void*)(dk + i), m, _mm512_maskz_loadu_epi8(m, (const void*)(sk + i)));
    for (uint32_t q = 0u; q < 64u; q += 16u)
    {
        const __mmask16 mq = (__mmask16)((uint64_t)m >> q);
        _mm512_mask_storeu_epi32((void*)(dd + i + q), mq, _mm512_maskz_loadu_epi32(mq, (const void*)(sd + i + q)));
    }
}

// Puts the header declarations that the tile's tokens [0, end) name, and what those name, into the tile. Returns how
// many tokens that adds; the tokens after end are the caller's to move. If the unit goes on behind this tile, what the
// rest names isn't known yet: then all of them come, and later tiles find none that waits.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_fill_cold(WfEngine* eng, uint32_t end, bool goes_on)
{
    WfDemand* const dm = eng->dm;
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    WfTile* const tile = eng->tile;
    uint8_t* const tk = tile->kind;
    uint32_t* const td = tile->data;
    uint32_t added = 0u;
    dm->filled = true;
    dm->whole = goes_on;
    for (uint32_t a = 0u; a < dm->act_count && goes_on; a += 1u)
    {
        const WfDmSeg* const sg = &dm->segs[dm->acts[a].seg];
        for (uint32_t i = 0u; i < sg->item_n; i += 1u)
        {
            added += wf_dm_take(dm, sg->item + i, dm->acts[a].first + i);
        }
    }
    uint32_t names = 0u;
    if (BUSTER_LIKELY(!goes_on))
    {
        wf_dm_new_names_cold(eng);
        names = wf_dm_scan(dm, tk, td, end, 0u);
        for (uint32_t a = 0u; a < dm->act_count && BUSTER_UNLIKELY(dm->unit_always != 0u); a += 1u)
        {
            const WfDmSeg* const sg = &dm->segs[dm->acts[a].seg];
            for (uint32_t i = 0u; i < sg->always_n; i += 1u)
            {
                const uint32_t item = dm->always[sg->always + i];
                added += wf_dm_take(dm, item, dm->acts[a].first + (item - sg->item));
                names = wf_dm_scan_item(dm, pool, item, names);
            }
        }
    }
    for (uint32_t w = 0u; w < names; w += 1u)
    {
        const uint32_t id = dm->names[w];
        const uint32_t head = dm->head[id];
        if (BUSTER_LIKELY((head & BUSTER_WF_DM_ONE) != 0u))
        {
            const uint32_t item = head & ~BUSTER_WF_DM_ONE;
            const uint32_t order = wf_dm_order(dm, item);
            const uint32_t n = order != UINT32_MAX ? wf_dm_take(dm, item, order) : 0u;
            if (n != 0u)
            {
                added += n;
                names = wf_dm_scan_item(dm, pool, item, names);
            }
        }
        else if (head == 0u)
        {
            names = wf_dm_strings_cold(eng, end, names);
        }
        else if (dm->refs[head].next == UINT32_MAX)
        {
            const uint8_t kind = WF_TOK_IDENT;
            names = wf_dm_scan(dm, &kind, &dm->refs[head].item, 1u, names);
        }
        else
        {
            // Which items are new is seen by the set of needed ones before and after, a word at a time.
            const uint32_t more = wf_dm_follow_cold(dm, id);
            added += more;
            for (uint32_t r = more != 0u ? head : 0u; r != 0u; r = dm->refs[r].next)
            {
                const uint32_t item = dm->refs[r].item & ~BUSTER_WF_DM_WEAK;
                const uint32_t order = wf_dm_order(dm, item);
                if (order != UINT32_MAX && ((dm->need[order >> 6] >> (order & 63u)) & 1u) != 0u)
                {
                    names = wf_dm_scan_item(dm, pool, item, names);
                }
            }
        }
    }
    if (added != 0u)
    {
        if (end + added + 1024u > BUSTER_WF_TILE_MAX)
        {
            // The unit is compiled again with its headers in full; nothing stays marked for the next one.
            memset(dm->need, 0, (size_t)((dm->unit_items + 63u) >> 6) * sizeof(dm->need[0]));
            wf_fail_cold(eng, "demanded header declarations exceed tile capacity");
        }
        else
        {
            uint32_t src_end = end;
            uint32_t dst = end + added;
            for (uint32_t w = (dm->unit_items + 63u) >> 6; w > 0u;)
            {
                w -= 1u;
                uint64_t m = dm->need[w];
                dm->need[w] = 0u;
                while (m != 0u)
                {
                    const uint32_t b = 63u - (uint32_t)__builtin_clzll(m);
                    m &= ~(UINT64_C(1) << b);
                    const WfDmItem* const it = &dm->items[dm->taken[(w << 6) + b]];
                    const WfDmSeg* const sg = &dm->segs[it->seg];
                    WfDmAct* const act = &dm->acts[sg->act];
                    if (src_end != act->pos)
                    {
                        const uint32_t n = src_end - act->pos;
                        dst -= n;
                        memmove(tk + dst, tk + act->pos, n);
                        memmove(td + dst, td + act->pos, (size_t)n * sizeof(uint32_t));
                        src_end = act->pos;
                    }
                    const uint32_t n = it->tok_n;
                    dst -= n;
                    wf_dm_copy_toks(tk + dst, td + dst, pool->tok_kind + it->tok, pool->tok_data + it->tok, n);
                    if (BUSTER_UNLIKELY(sg->has_lit))
                    {
                        if (act->i64_base == UINT32_MAX)
                        {
                            wf_hdr_copy_lits_cold(eng, &pool->vars[sg->var], &act->i64_base, &act->f64_base);
                        }
                        for (uint32_t j = 0u; j < n; j += 1u)
                        {
                            const uint8_t t = tk[dst + j];
                            td[dst + j] += t == WF_TOK_INT64 ? act->i64_base : (t == WF_TOK_FLOAT ? act->f64_base : 0u);
                        }
                    }
                    dm->stat_taken += 1u;
                }
            }
        }
    }
    dm->act_count = 0u;
    dm->unit_items = 0u;
    return added;
}

BUSTER_MAYBE_UNUSED BUSTER_WF_COLD
static void wf_dm_report_cold(const WfDemand* dm)
{
    if (dm == NULL)
    {
        fprintf(stderr, "headers on demand: none\n");
    }
    else
    {
        fprintf(stderr, "headers on demand: segments=%u items=%u waited=%u full=%u taken=%u walks=%u handed_over=%u includes_kept=%u includes_taken=%u\n",
                dm->seg_count, dm->item_count, dm->stat_lazy, dm->stat_eager, dm->stat_taken, dm->stat_walks, dm->stat_handed, dm->stat_edges, dm->stat_edge_hits);
    }
}
