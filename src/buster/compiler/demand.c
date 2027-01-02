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
// - A header is read in full, with all its diagnostics, by the first unit that includes it. In a later unit the same declarations
//   can fail only where a name that they use means something else, or nothing. So a segment's items wait only in a context in
//   which they were all compiled before: with the same segments behind each name that it mentions, and behind each that those
//   mention (wf_dm_enter_cold). In a new context all of them come once more.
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

#define BUSTER_WF_DM_SCAN 1024u // tokens that a scan takes at a time
#define BUSTER_WF_DM_LAZY_SEGS 16384u // whose items can wait
#define BUSTER_WF_DM_BLOCKS (BUSTER_WF_DM_LAZY_SEGS / 512u)
#define BUSTER_WF_DM_SEG_CHECKS 64u // the contexts of one segment that are looked at
#define BUSTER_WF_DM_MAX_PATH 1024u
#define BUSTER_WF_DM_MAX_OWN 32u
#define BUSTER_WF_DM_WEAK 0x80000000u
#define BUSTER_WF_DM_ONE 0x80000000u
#define BUSTER_WF_DM_LOOSE 0x80000000u // in mentioned: the segment mentions the name before it declares it, or doesn't declare it

// The index's tables: their entries' type, their name, and how many entries they have in a batch, in a large one and at most. They
// stand in the pool's arena behind the recordings. BUSTER_WF_DM_FITS makes room for more, which moves the table: no address into it may
// be kept across that. Only the segments' records stay where they are while a unit is compiled. When their place is full, the headers that
// have none come in full, and there is more of it for the next unit (wf_dm_more_segs_cold).
#define BUSTER_WF_DM_TABLES(X)                                                                                                      \
    X(WfDmItem, items, 1536u, 5120u, 524288u)                                                                                       \
    X(WfDmMention, mentions_of, 1536u, 5120u, 524288u) /* the declared names that an item's tokens mention, in mentions */          \
    X(uint32_t, always, 1536u, 5120u, 524288u)         /* the items that come unasked, segment by segment */                        \
    X(WfDmRef, refs, 512u, 4096u, 2u << 20)            /* refs[0] ends a list */                                                    \
    X(WfDmMentioner, mentioners, 4096u, 8192u, 4u << 20) /* mentioners[0] ends a list */                                            \
    X(uint32_t, mentions, 1024u, 2048u, 4u << 20)                                                                                   \
    X(WfBakedBit, words, 1024u, 6144u, 524288u)                                                                                     \
    X(WfDmShare, shares, 256u, 512u, 131072u)          /* shares[0] ends a list */                                                  \
    X(WfDmCheck, checks, 512u, 1024u, 1u << 20)        /* checks[0] ends a list */                                                  \
    X(WfDmCheck, pending, 256u, 512u, 16384u)          /* what this unit adds to them if it compiles */                             \
    X(WfDmCheck, kept, 256u, 6144u, 1u << 20)                                                                                       \
    X(WfDmText, texts, 256u, 512u, 16384u)                                                                                          \
    X(WfDmAct, acts, 256u, 512u, 16384u)                                                                                            \
    X(uint32_t, taken, 4096u, 8192u, 262144u)          /* by the unit's order: the item, where need is set */                       \
    X(uint32_t, scratch, 1024u, 2048u, 1u << 20)                                                                                    \
    X(uint64_t, need, 64u, 128u, 4096u)                /* ... the set of those that come; zero between units */                     \
    X(WfDmEdge, edges, 256u, 1152u, 8192u)                                                                                          \
    X(uint32_t, paths, 1024u, 10240u, 262144u)                                                                                      \
    X(WfDmCondFx, condfx, 64u, 512u, 8192u)            /* condfx[0] is none */                                                      \
    X(WfDmHdr, hdrs, 512u, 1024u, BUSTER_WF_MAX_VFS_HDRS)

BUSTER_WF_COLD
static void* wf_hr_alloc_cold(WfHdrReplayPool* pool, uint64_t bytes, uint64_t align);
BUSTER_WF_COLD
static void* wf_hr_alloc_behind_cold(WfHdrReplayPool* pool, uint64_t bytes, uint64_t align);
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

// A segment. A walk reads the first part for each one that it meets.
typedef struct WfDmSeg WfDmSeg;
struct WfDmSeg
{
    uint32_t need;   // what its recording needs, in the pool's needs, plain and exact
    uint32_t plain;
    uint32_t exact;
    uint16_t need_n;
    uint16_t plain_n;
    uint16_t exact_n;
    uint16_t word_n;
    uint32_t word;   // its macros' names as words of a set of identifiers, in words, then the names it undefines
    uint16_t undef_n;
    bool lazy;
    bool macs_lazy;  // its definitions can wait
    uint32_t mac_n;
    uint32_t top;    // the words of a set of identifiers before it hold its macros
    uint32_t shared; // its macros that have another text in another segment, a list in shares
    uint32_t condfx; // what it does to the conditional header's names, in condfx; 0 for nothing
    uint32_t tok_n;
    uint32_t unit;   // the unit in which it is active
    uint32_t act;    // its place in acts there
    uint32_t first;  // ... and the number of its first item in the unit's order
    uint64_t good;   // the last context in which all its items were known to be compiled
    uint32_t item;   // its first item
    uint32_t item_n;
    uint32_t always; // those that come whenever it is active, in always
    uint32_t always_n;
    uint32_t checked; // the contexts in which all its items were compiled, a list in checks, the newest first
    uint32_t own;    // the unit in which it depends on the unit's own text
    uint32_t var;    // the variant and segment it came from, against a stale number after a reset
    uint32_t no;
    bool has_lit;    // its tokens index the unit's literal pools
    bool macs_steps; // it defines or undefines some name more than once
    bool open;       // which names it declares isn't known, or it has a #pragma: all that comes after it depends on it
};

// A segment in a list of those that mention a name.
typedef struct WfDmMentioner WfDmMentioner;
struct WfDmMentioner
{
    uint32_t seg;
    uint32_t next;
};

typedef struct WfDmCheck WfDmCheck;
struct WfDmCheck
{
    uint64_t context;
    uint32_t seg;
    uint32_t next;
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
    uint32_t i64_base; // UINT32_MAX while the variant's literals are not in the unit's pools
    uint32_t f64_base;
};

// A segment that the unit read as text, by where its tokens stand in the tile: the recording that it is a part of, by number while it is
// made and as var + 1 when it is complete.
typedef struct WfDmText WfDmText;
struct WfDmText
{
    uint32_t recording;
    uint32_t var;
    uint32_t no;
    uint32_t pos;
    uint32_t end;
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
    uint8_t if_peak;  // maximum active #if levels opened across this edge's walked tree
    WfDmSeg macs;     // a record with its whole effect on macros and on the followed conditional header
    uint32_t path;    // its segments, in paths: first those with tokens
    uint16_t op_n;
    uint16_t path_n;
    uint32_t item_n;
    uint32_t share_gen;
    uint32_t kept;    // the contexts of the unit's active segments after it, kept_n of them in kept
    uint32_t kept_n;
    uint64_t context_all;
};

// What 64 tokens of the text that is being split are, a bit for each.
typedef struct WfDmMarks WfDmMarks;
struct WfDmMarks
{
    uint64_t brackets;
    uint64_t level;  // outside all brackets, or the outermost ones
    uint64_t closes; // ... the closing ones among those
    uint64_t stops;  // ... and those at which a declaration can end or turn: brackets, `;`, `=` and the keywords of tags
    uint64_t braces; // `{`, at any level
};

// Of 64 identifiers, those that a walk leaves as macros and those that it undefines, in run number no.
typedef struct WfDmWord WfDmWord;
struct WfDmWord
{
    uint64_t on;
    uint64_t off;
    uint32_t no;
    uint32_t pad;
};

typedef struct WfDemand WfDemand;
struct WfDemand
{
    uint32_t unit;       // the unit's number: what a mark must equal
    uint32_t seg_count;
    uint32_t item_count;
    uint32_t always_count;
    uint32_t ref_count;
    uint32_t mentioner_count;
    uint32_t mention_count;
    uint32_t mention_gen; // from 1
    uint32_t word_count;
    uint32_t share_count;
    uint32_t check_count;
    uint32_t pending_n;
    uint32_t kept_count;
    uint32_t act_count;
    uint32_t edge_count;
    uint32_t path_count;
    uint32_t condfx_count;
    uint32_t unit_items; // items of the active segments
    uint32_t unit_always; // ... and how many of them come unasked
    uint32_t depth_pos;  // the tile's tokens before it have the nesting depth in depth
    int32_t depth;
    uint32_t mark;       // for the identifiers of one item
    bool filled;         // the unit's names were followed once: no new segment may join
    bool whole;          // all that waited came (wf_dm_fill_cold)
    bool segs_full;      // some segment got no record
    uint32_t wait_top;   // the words of mac_wait before it can be set
    uint32_t stat_lazy;
    uint32_t stat_eager;
    uint32_t stat_taken;
    uint32_t stat_walks;
    uint32_t stat_handed;
    uint32_t stat_new;
    WfHdrReplayPool* pool;
    WfHdrIdent* ids;     // the pool's rows
    uint32_t ids_top;    // those before it were used since the index is empty
    uint32_t named;      // identifiers up to it were asked for a meaning of their own (wf_dm_new_names_cold)
    uint32_t told_no;
#define BUSTER_WF_X(type, name, few, many, most) type* name;
    BUSTER_WF_DM_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
#define BUSTER_WF_X(type, name, few, many, most) uint32_t name##_cap;
    BUSTER_WF_DM_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
    // Which segments declare a name that a segment mentions, and which ones mention a name that it declares: sets of segments, in blocks
    // of 512. A row (wf_dm_row) is a block of one segment's set. The rows of all segments stand block by block, so that a few hundred
    // segments fill a few pages.
    WfDmSeg* segs;
    uint32_t segs_cap;
    uint32_t lazy_cap;
    uint64_t (*uses)[8];
    uint64_t (*users)[8];
    // The contexts of the unit's first context_n active segments are known: contexts has them, and before those segments.
    uint64_t* contexts;
    uint32_t context_n;
    uint32_t before_top;                      // the blocks of before that can be set
    uint64_t before[BUSTER_WF_DM_BLOCKS][8];
    uint64_t context_all;                     // of its open segments
    uint32_t own_end;                         // the tile's tokens before it were asked for what they declare, or are known segments
    bool own_open;                            // ... and that isn't known of some
    bool own_used;                            // some active segment depends on them
    bool own_met;                             // ... or some segment of the index does
    uint32_t last_edge;                       // the edge that the unit took last, + 1, while its contexts were not looked at
    uint32_t text_count;                      // the unit's segments that it read as text
    uint32_t text_n;                          // ... those before it were entered
    bool text_used;                           // some segment came as text
    bool rest;                                // unit rest_unit compiled, some of its were not, and its contexts are still there
    uint32_t rest_unit;
    uint32_t act_total;                       // ... with as many active segments
    WfDmMarks* marks;                         // of the segment that is being split
    uint32_t marks_cap;
    uint32_t* names;                          // declared names that the unit mentions, each once
    uint32_t names_cap;
    uint64_t cond_live[BUSTER_WF_MAX_INC_DEPTH][4]; // by include depth: a conditional header's items still to come
    // The unit's state, 0 when it isn't known, and the names that its own text defined or undefined since.
    uint64_t env;
    uint32_t own_n;
    uint32_t own[BUSTER_WF_DM_MAX_OWN];
    bool walking;          // a walk takes segments: what they define isn't the unit's own
    uint32_t building;     // the edge whose walk is being kept, + 1
    uint32_t share_gen;    // changes when a name gets a second definition
    uint32_t stat_edges;
    uint32_t stat_edge_hits;
    uint32_t walk_n;
    uint32_t walk[BUSTER_WF_DM_MAX_PATH];
    uint32_t tmp_no;
    uint32_t edge_slots;
    uint16_t* edge_ht;
    // The conditional header that the walk runs by masks: its place in conds + 1, and the unit's state of its guards.
    uint32_t cond;
    bool cond_known;       // cond_need and cond_have are what is_defined_bits says
    bool cond_quiet;       // what it sets each time is as its last run left it
    bool cond_base;        // a unit starts with none of its names defined
    uint64_t cond_need[4]; // and cond_have behind it, as in WfDmCondFx
    uint64_t cond_have[4];
    uint64_t cond_left[4]; // items that a run did not get to
    uint64_t cond_open[4]; // unconditional items with more than #define and #undef in them
    uint32_t cond_du_n;    // the macros that the others set each time
    uint32_t cond_du[32];
    uint64_t has[BUSTER_WF_MAX_IDENTS / 64u];      // identifiers that an item declares
    uint64_t marked[BUSTER_WF_MAX_IDENTS / 64u];   // declared with a visibility or an assembler name
    uint64_t mac_wait[BUSTER_WF_MAX_IDENTS / 64u]; // the unit's macros whose definitions are still to be filled in
    uint64_t watch[BUSTER_WF_MAX_IDENTS / 64u];    // names of which another declaration changes what some item mentions
    uint64_t cond_names[BUSTER_WF_MAX_IDENTS / 64u];
    uint64_t texts_of[BUSTER_WF_MAX_IDENTS / 64u]; // macros that segments give different texts
    uint32_t word_no;
    WfHdrWordAt* word_at; // where a set of words that is being made has each word (wf_hdr_add_word): BUSTER_WF_MAX_IDENTS / 64
    WfDmWord* tmp;        // ... the words of the macros that a walk defines and undefines
    uint32_t tmp_words[4096];
};

#define BUSTER_WF_X(type, name, few, many, most) enum { WF_DM_MOST_##name = (most) };
BUSTER_WF_DM_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
enum
{
    WF_DM_MOST_segs = 65535,
};

// Moves a table of cap entries to where it has room for need of them, and for twice as many as before. False: it can't have so many.
BUSTER_WF_COLD
static bool wf_dm_grow_cold(WfDemand* dm, void** table, uint32_t* cap, uint32_t need, uint32_t most, size_t size)
{
    uint32_t more = *cap < most / 2u ? *cap * 2u : most;
    more = more < need ? need : more;
    void* const place = need <= most ? wf_hr_alloc_cold(dm->pool, ((uint64_t)more + 16u) * size, 64u) : NULL;
    if (place != NULL)
    {
        memcpy(place, *table, (size_t)*cap * size);
        *table = place;
        *cap = more;
    }
    return place != NULL;
}

// Whether a table has room for so many entries, or gets it.
#define BUSTER_WF_DM_FITS(dm, table, entries) \
    (BUSTER_LIKELY((entries) <= (dm)->table##_cap) || wf_dm_grow_cold((dm), (void**)&(dm)->table, &(dm)->table##_cap, (entries), WF_DM_MOST_##table, sizeof(*(dm)->table)))

// Whether a unit can have so many items that wait.
static inline bool wf_dm_items_fit(WfDemand* dm, uint32_t items)
{
    return BUSTER_WF_DM_FITS(dm, taken, items) && BUSTER_WF_DM_FITS(dm, need, (items + 63u) >> 6);
}

// Block b of segment seg's row in uses or users.
static inline uint64_t* wf_dm_row(const WfDemand* dm, uint64_t (*sets)[8], uint32_t b, uint32_t seg)
{
    return sets[(size_t)b * dm->lazy_cap + seg];
}

// Adds id to the word_n words of a set of identifiers at words; returns their number. at says where set number no has a word.
static inline uint32_t wf_hdr_add_word(WfHdrWordAt* at, uint32_t no, WfBakedBit* words, uint32_t word_n, uint32_t id)
{
    WfHdrWordAt* const place = &at[id >> 6];
    const bool has = place->no == no;
    WfBakedBit* const word = &words[has ? place->at : word_n];
    *word = (WfBakedBit){ .m = (has ? word->m : 0u) | (UINT64_C(1) << (id & 63u)), .w = id >> 6 };
    place->at = has ? place->at : word_n;
    place->no = no;
    return word_n + (has ? 0u : 1u);
}

// A recording's segment: the part before its first include point (seg 0), between two of them or behind the last.
typedef struct WfHdrSeg WfHdrSeg;
struct WfHdrSeg
{
    WfHdrEnds a; // from there in the pool's tables
    WfHdrEnds b; // up to there
};

static inline WfHdrEnds wf_hdr_ends_from(WfHdrEnds start, WfHdrEnds n)
{
    return (WfHdrEnds){
        .tok = start.tok + n.tok,
        .mac = start.mac + n.mac,
        .need = start.need + n.need,
        .exact = start.exact + n.exact,
        .plain = start.plain + n.plain,
    };
}

static inline WfHdrSeg wf_hdr_seg_bounds(const WfHdrReplayPool* pool, const WfHdrVariant* v, uint32_t seg)
{
    const WfHdrIncPoint* const ips = pool->ips + v->ip_start;
    return (WfHdrSeg){
        .a = seg == 0u ? v->start : wf_hdr_ends_from(v->start, ips[seg - 1u].end),
        .b = wf_hdr_ends_from(v->start, seg >= v->ip_count ? v->count : ips[seg].end),
    };
}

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
        for (uint32_t id = 0u; id < dm->ids_top; id += 1u)
        {
            WfHdrIdent* const row = &dm->ids[id];
            row->head = 0u;
            row->mac_seg = 0u;
            row->mentioned = 0u;
            row->tag_kinds = 0u;
            row->attr = 0u;
        }
        memset(dm->has, 0, sizeof(dm->has));
        memset(dm->hdrs, 0, (size_t)dm->hdrs_cap * sizeof(dm->hdrs[0]));
        memset(dm->edge_ht, 0, (size_t)dm->edge_slots * sizeof(dm->edge_ht[0]));
        memset(dm->watch, 0, sizeof(dm->watch));
        memset(dm->marked, 0, sizeof(dm->marked));
        memset(dm->cond_names, 0, sizeof(dm->cond_names));
        memset(dm->texts_of, 0, sizeof(dm->texts_of));
        const uint32_t lazy_n = dm->seg_count < dm->lazy_cap ? dm->seg_count : dm->lazy_cap;
        for (uint32_t b = 0u; b <= (lazy_n - 1u) >> 9; b += 1u)
        {
            memset(wf_dm_row(dm, dm->uses, b, 0u), 0, (size_t)lazy_n * sizeof(dm->uses[0]));
            memset(wf_dm_row(dm, dm->users, b, 0u), 0, (size_t)lazy_n * sizeof(dm->users[0]));
        }
        for (uint32_t i = 0u; i < pool->var_count; i += 1u)
        {
            pool->vars[i].dm_seg0 = 0u;
        }
        for (uint32_t i = 0u; i < pool->ip_used; i += 1u)
        {
            pool->ips[i].dm_seg = 0u;
        }
    }
    dm->ids_top = 0u;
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
    dm->mentioner_count = 1u;
    dm->check_count = 1u;
    dm->pending_n = 0u;
    dm->kept_count = 0u;
    dm->rest = false;
}

static inline uint32_t wf_dm_edge_slot(uint64_t env, uint32_t vidx, uint32_t slots)
{
    return (uint32_t)((env ^ ((uint64_t)vidx * UINT64_C(0xbf58476d1ce4e5b9))) >> 40) & (slots - 1u);
}

// Gives the edges' hash table so many slots, a power of two, and enters the edges that there are.
BUSTER_WF_COLD
static bool wf_dm_place_edges_cold(WfDemand* dm, uint32_t slots)
{
    uint16_t* const ht = (uint16_t*)wf_hr_alloc_cold(dm->pool, (uint64_t)slots * sizeof(uint16_t), 64u);
    for (uint32_t e = 0u; e < dm->edge_count && ht != NULL; e += 1u)
    {
        uint32_t slot = wf_dm_edge_slot(dm->edges[e].env, dm->edges[e].vidx, slots);
        while (ht[slot] != 0u)
        {
            slot = (slot + 1u) & (slots - 1u);
        }
        ht[slot] = (uint16_t)(e + 1u);
    }
    dm->edge_ht = ht != NULL ? ht : dm->edge_ht;
    dm->edge_slots = ht != NULL ? slots : dm->edge_slots;
    return ht != NULL;
}

// Makes room for cap segments' records, with their sets and contexts. False: there is none, and all stays as it is.
BUSTER_WF_COLD
static bool wf_dm_more_segs_cold(WfDemand* dm, uint32_t cap)
{
    cap = cap < WF_DM_MOST_segs ? cap : WF_DM_MOST_segs;
    const uint32_t lazy_cap = cap < BUSTER_WF_DM_LAZY_SEGS ? cap & ~511u : BUSTER_WF_DM_LAZY_SEGS;
    const uint32_t had = dm->seg_count < dm->lazy_cap ? dm->seg_count : dm->lazy_cap;
    const uint64_t rows = (uint64_t)(lazy_cap >> 9) * lazy_cap * sizeof(dm->uses[0]);
    WfDmSeg* const segs = (WfDmSeg*)wf_hr_alloc_cold(dm->pool, (uint64_t)cap * sizeof(WfDmSeg), 64u);
    uint64_t(*const uses)[8] = lazy_cap != dm->lazy_cap ? (uint64_t(*)[8])wf_hr_alloc_cold(dm->pool, rows, 64u) : dm->uses;
    uint64_t(*const users)[8] = lazy_cap != dm->lazy_cap ? (uint64_t(*)[8])wf_hr_alloc_cold(dm->pool, rows, 64u) : dm->users;
    uint64_t* const contexts = lazy_cap != dm->lazy_cap ? (uint64_t*)wf_hr_alloc_cold(dm->pool, (uint64_t)lazy_cap * sizeof(uint64_t), 64u) : dm->contexts;
    const bool ok = segs != NULL && uses != NULL && users != NULL && contexts != NULL;
    if (ok)
    {
        if (had != 0u && lazy_cap != dm->lazy_cap)
        {
            for (uint32_t b = 0u; b <= (had - 1u) >> 9; b += 1u)
            {
                memcpy(uses[(size_t)b * lazy_cap], wf_dm_row(dm, dm->uses, b, 0u), (size_t)had * sizeof(uses[0]));
                memcpy(users[(size_t)b * lazy_cap], wf_dm_row(dm, dm->users, b, 0u), (size_t)had * sizeof(users[0]));
            }
            memcpy(contexts, dm->contexts, (size_t)had * sizeof(contexts[0]));
        }
        if (dm->seg_count != 0u)
        {
            memcpy(segs, dm->segs, (size_t)dm->seg_count * sizeof(segs[0]));
        }
        dm->segs = segs;
        dm->segs_cap = cap;
        dm->uses = uses;
        dm->users = users;
        dm->contexts = contexts;
        dm->lazy_cap = lazy_cap;
    }
    dm->segs_full = false;
    return ok;
}

// The state is there from the first header on that a unit takes again, so it may come in the middle of a unit.
BUSTER_WF_COLD
static WfDemand* wf_dm_ensure_cold(WfEngine* eng)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    WfDemand* dm = eng->dm;
    if (dm == NULL && pool != NULL)
    {
        dm = (WfDemand*)wf_hr_alloc_cold(pool, sizeof(WfDemand), 64u);
        bool ok = dm != NULL;
        if (ok)
        {
            dm->pool = pool;
            dm->ids = pool->idents;
#define BUSTER_WF_X(type, name, few, many, most)                                                          \
    if (ok)                                                                                               \
    {                                                                                                     \
        dm->name##_cap = eng->batch_large ? (many) : (few);                                               \
        dm->name = (type*)wf_hr_alloc_cold(pool, ((uint64_t)dm->name##_cap + 16u) * sizeof(type), 64u);   \
        ok = dm->name != NULL;                                                                            \
    }
            BUSTER_WF_DM_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
            dm->word_at = (WfHdrWordAt*)wf_hr_alloc_behind_cold(pool, (uint64_t)BUSTER_WF_MAX_IDENTS / 64u * sizeof(WfHdrWordAt), 64u);
            dm->tmp = (WfDmWord*)wf_hr_alloc_behind_cold(pool, (uint64_t)BUSTER_WF_MAX_IDENTS / 64u * sizeof(WfDmWord), 64u);
            ok = ok && dm->word_at != NULL && dm->tmp != NULL && wf_dm_more_segs_cold(dm, eng->batch_large ? 1024u : 512u) && wf_dm_place_edges_cold(dm, eng->batch_large ? 4096u : 512u);
        }
        if (ok)
        {
            eng->dm = dm;
            dm->unit = 1u;
            wf_dm_reset_cold(dm, pool);
            wf_dm_open_filter(eng);
        }
        else
        {
            dm = NULL;
        }
    }
    return dm;
}

static inline void wf_dm_clear_contexts(WfDemand* dm)
{
    memset(dm->before, 0, (size_t)dm->before_top * sizeof(dm->before[0]));
    dm->context_n = 0u;
    dm->before_top = 0u;
    dm->context_all = 0u;
    dm->own_end = 0u;
    dm->own_open = false;
    dm->own_used = false;
    dm->own_met = false;
    dm->last_edge = 0u;
    dm->act_total = 0u; // a unit in which nothing waits doesn't get to wf_dm_fill_cold
    dm->text_count = 0u;
    dm->text_n = 0u;
    dm->text_used = false;
}

static inline void wf_dm_begin_unit(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    if (dm != NULL)
    {
        dm->unit += 1u;
        if (BUSTER_UNLIKELY(dm->segs_full || dm->seg_count + 32u > dm->segs_cap) && dm->segs_cap < WF_DM_MOST_segs)
        {
            (void)wf_dm_more_segs_cold(dm, dm->segs_cap * 4u);
        }
        if (!dm->rest)
        {
            wf_dm_clear_contexts(dm);
        }
        dm->act_count = 0u;
        dm->unit_items = 0u;
        dm->unit_always = 0u;
        dm->depth_pos = 0u;
        dm->depth = 0;
        dm->filled = false;
        dm->whole = false;
        memset(dm->mac_wait, 0, (size_t)dm->wait_top * sizeof(uint64_t));
        dm->wait_top = 0u;
        eng->macro_waits = 0u;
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
        eng->macro_waits -= 1u;
        mid = wf_dm_define_cold(eng, id, eng->dm->ids[id].mac_eff);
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
        *out = eng->hdr_pool->macs[eng->dm->ids[id].mac_eff].def_hash;
        result = true;
    }
    return result;
}

// Whether segment sg of a header, with the effects [a, b), gives a macro that is there another text. A name's first effect says it:
// what follows was checked when the header was read, and an #undef makes room for any text. Before the segment has its record sg is
// NULL.
BUSTER_WF_WARM_FE
static bool wf_dm_redefines_cold(WfEngine* eng, const WfDmSeg* sg, uint32_t a, uint32_t b)
{
    WfDemand* const dm = eng->dm != NULL ? eng->dm : wf_dm_ensure_cold(eng);
    const WfHdrMacEff* const macs = eng->hdr_pool->macs;
    const uint64_t* const imb = eng->is_macro_bits;
    bool found = dm == NULL;
    if (sg != NULL && sg->macs_lazy && !sg->macs_steps)
    {
        for (uint32_t i = sg->word; i < sg->word + sg->word_n && !found; i += 1u)
        {
            const uint32_t w = dm->words[i].w;
            for (uint64_t m = dm->words[i].m & imb[w]; BUSTER_UNLIKELY(m != 0u) && !found; m &= m - 1u)
            {
                const uint32_t id = (w << 6) + (uint32_t)__builtin_ctzll(m);
                uint32_t eff = dm->ids[id].mac_eff;
                for (uint32_t s = (dm->ids[id].mac_seg & 0x80000000u) != 0u ? sg->shared : 0u; s != 0u; s = dm->shares[s].next)
                {
                    eff = dm->shares[s].id == id ? dm->shares[s].eff : eff;
                }
                uint64_t dh = 0u;
                found = !wf_mac_hash_of(eng, id, &dh) || dh != macs[eff].def_hash;
            }
        }
    }
    else if (dm != NULL)
    {
        dm->mark += 1u;
        for (uint32_t e = a; e < b && !found; e += 1u)
        {
            const uint32_t id = macs[e].id;
            if (((imb[id >> 6] >> (id & 63u)) & 1u) != 0u && dm->ids[id].in_item != dm->mark)
            {
                uint64_t dh = 0u;
                dm->ids[id].in_item = dm->mark;
                found = macs[e].eff_kind != 0u && (!wf_mac_hash_of(eng, id, &dh) || dh != macs[e].def_hash);
            }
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
static void wf_dm_share_cold(WfDemand* dm, WfDmSeg* sg, uint32_t id, uint32_t eff)
{
    dm->shares[dm->share_count] = (WfDmShare){ .id = id, .eff = eff, .next = sg->shared };
    sg->shared = dm->share_count;
    dm->share_count += 1u;
}

// What a segment does to the names of the followed conditional header.
BUSTER_WF_COLD
static void wf_dm_condfx_cold(const WfHdrReplayPool* pool, WfDemand* dm, WfDmSeg* sg)
{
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
    if (any && BUSTER_WF_DM_FITS(dm, condfx, dm->condfx_count + 1u))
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
        wf_dm_condfx_cold(eng->hdr_pool, dm, &dm->segs[i]);
    }
    for (uint32_t i = 0u; i < dm->edge_count; i += 1u)
    {
        wf_dm_condfx_cold(eng->hdr_pool, dm, &dm->edges[i].macs);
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

// id gets a second text in segment seg: each segment before it says from now on that it means the first one. False when shares has no
// room for that.
BUSTER_WF_COLD
static bool wf_dm_split_cold(WfDemand* dm, uint32_t seg, uint32_t id)
{
    bool ok = true;
    for (uint32_t s = 0u; s < seg && ok; s += 1u)
    {
        const WfBakedBit* const w = dm->words + dm->segs[s].word;
        const uint32_t n = dm->segs[s].word_n;
        bool defines = false;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            defines = defines || (w[i].w == id >> 6 && ((w[i].m >> (id & 63u)) & 1u) != 0u);
        }
        if (defines)
        {
            ok = BUSTER_WF_DM_FITS(dm, shares, dm->share_count + 2u); // one more for the segment itself
            if (ok)
            {
                wf_dm_share_cold(dm, &dm->segs[s], id, dm->ids[id].mac_eff);
            }
        }
    }
    dm->ids[id].mac_seg |= ok ? 0x80000000u : 0u;
    dm->texts_of[id >> 6] |= UINT64_C(1) << (id & 63u);
    dm->share_gen += 1u;
    return ok;
}

// Enters what a segment does to macros, macs [a, b) of the replay pool: for each name, its last definition or #undef.
BUSTER_WF_COLD
static void wf_dm_index_macs_cold(const WfHdrReplayPool* pool, WfDemand* dm, uint32_t seg, uint32_t a, uint32_t b)
{
    WfDmSeg* const sg = &dm->segs[seg];
    const uint32_t w0 = dm->word_count;
    bool ok = BUSTER_WF_DM_FITS(dm, words, w0 + (b - a)) && BUSTER_WF_DM_FITS(dm, scratch, b - a);
    if (ok)
    {
        // Backwards, so that the first effect seen of a name is its last.
        uint32_t* const last = dm->scratch;
        uint32_t last_n = 0u;
        dm->mark += 1u;
        for (uint32_t e = b; e > a;)
        {
            e -= 1u;
            WfHdrIdent* const row = &dm->ids[pool->macs[e].id];
            const bool seen = row->in_item == dm->mark;
            row->in_item = dm->mark;
            last[last_n] = e;
            last_n += seen ? 0u : 1u;
        }
        sg->macs_steps = last_n != b - a;
        // The definitions, then the #undefs.
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            uint32_t n = 0u;
            dm->word_no += 1u;
            for (uint32_t i = 0u; i < last_n; i += 1u)
            {
                const uint32_t e = last[i];
                const uint32_t id = pool->macs[e].id;
                const bool defines = pool->macs[e].eff_kind != 0u;
                if (defines == (pass == 0u))
                {
                    n = wf_hdr_add_word(dm->word_at, dm->word_no, dm->words + dm->word_count, n, id);
                }
                if (defines && pass == 0u)
                {
                    WfHdrIdent* const row = &dm->ids[id];
                    const uint32_t first = row->mac_seg;
                    sg->mac_n += 1u;
                    if (first == 0u)
                    {
                        row->mac_seg = seg + 1u;
                        row->mac_eff = e;
                    }
                    else if ((first & 0x80000000u) != 0u || !wf_dm_same_def(&pool->macs[e], &pool->macs[row->mac_eff]))
                    {
                        ok = ok && ((first & 0x80000000u) != 0u || wf_dm_split_cold(dm, seg, id)) && BUSTER_WF_DM_FITS(dm, shares, dm->share_count + 1u);
                        if (ok)
                        {
                            wf_dm_share_cold(dm, sg, id, e);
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
        wf_dm_condfx_cold(pool, dm, sg);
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
            const uint64_t dep = eng->pp_plans_noted ? eng->pp_plan_dep_bits[w] & waits : 0u;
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
    eng->macro_waits += sg->mac_n;
    if (BUSTER_UNLIKELY(eng->macro_count + eng->macro_waits + 2u >= eng->macro_cap))
    {
        (void)wf_grow_cold(eng, WF_TABLE_MACRO, eng->macro_count + eng->macro_waits + 3u);
        if (eng->macro_count + eng->macro_waits + 2u >= eng->macro_cap)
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
            dm->ids[id].mac_eff = eff;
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
    if (BUSTER_UNLIKELY(eng->pp_plans_noted))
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
            if ((dm->ids[id].mac_seg & 0x80000000u) == 0u && eng->macro_def_hash[eng->macro_of_ident[id]] != eng->hdr_pool->macs[dm->ids[id].mac_eff].def_hash)
            {
                (void)wf_dm_define_cold(eng, id, dm->ids[id].mac_eff);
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

// Of the macros that segment sg defines, those that were there before and don't wait get its text if theirs is another one. What several
// segments define otherwise is not among them (WfDmSeg.shared).
BUSTER_WF_WARM_FE
static void wf_dm_replace_macs_cold(WfEngine* eng, const WfDmSeg* sg)
{
    WfDemand* const dm = eng->dm;
    for (uint32_t i = sg->word; i < sg->word + sg->word_n; i += 1u)
    {
        const uint32_t w = dm->words[i].w;
        for (uint64_t old = dm->words[i].m & ~dm->mac_wait[w]; old != 0u; old &= old - 1u)
        {
            const uint32_t id = (w << 6) + (uint32_t)__builtin_ctzll(old);
            if ((dm->ids[id].mac_seg & 0x80000000u) == 0u && eng->macro_def_hash[eng->macro_of_ident[id]] != eng->hdr_pool->macs[dm->ids[id].mac_eff].def_hash)
            {
                (void)wf_dm_define_cold(eng, id, dm->ids[id].mac_eff);
                wf_pp_bump_macro_ver(eng, id);
            }
        }
    }
}

// The definitions of a segment take effect. Nearly all have a name or two, all new, that no plan depends on and no other header
// defines otherwise.
static inline void wf_dm_apply_macs(WfEngine* eng, const WfDmSeg* sg)
{
    WfDemand* const dm = eng->dm;
    if (BUSTER_UNLIKELY((sg->undef_n | sg->shared | (uint32_t)eng->pp_plans_noted) != 0u || eng->macro_count + eng->macro_waits + sg->mac_n + 2u >= eng->macro_cap))
    {
        wf_dm_apply_macs_cold(eng, sg);
    }
    else if (sg->word_n != 0u)
    {
        const WfBakedBit* const words = dm->words + sg->word;
        uint64_t old = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (uint32_t i = 0u; i < sg->word_n; i += 1u)
        {
            const uint32_t w = words[i].w;
            const uint64_t was = eng->is_macro_bits[w];
            const uint64_t add = words[i].m & ~was;
            old |= words[i].m & was & ~dm->mac_wait[w];
            eng->is_macro_bits[w] = was | add;
            eng->is_defined_bits[w] |= add;
            dm->mac_wait[w] |= add;
        }
        eng->macro_waits += sg->mac_n;
        dm->wait_top = sg->top > dm->wait_top ? sg->top : dm->wait_top;
        if (sg->condfx != 0u)
        {
            const WfDmCondFx* const fx = &dm->condfx[sg->condfx];
            const __m512i now = _mm512_loadu_si512((const void*)dm->cond_need);
            _mm512_storeu_si512((void*)dm->cond_need, _mm512_or_si512(now, _mm512_loadu_si512((const void*)fx->need)));
            dm->cond_quiet = dm->cond_quiet && !fx->stir;
            dm->cond_known = dm->cond_known && !fx->lost;
        }
        eng->has_macros = true;
        eng->has_defines = true;
        if (BUSTER_UNLIKELY(old != 0u))
        {
            wf_dm_replace_macs_cold(eng, sg);
        }
    }
}

// Whether segment sg holds in the macro state before it: its text would leave the same tokens and definitions again (wf_hdr_seg_ok).
static inline bool wf_dm_seg_holds(WfEngine* eng, const WfDmSeg* sg)
{
    const WfDemand* const dm = eng->dm;
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    const uint64_t* const macros = eng->is_macro_bits;
    const WfHdrNeed* const needs = pool->needs + sg->need;
    const WfBakedBit* const plain = pool->plain + sg->plain;
    const WfBatchDep* const exact = pool->exact + sg->exact;
    const WfBakedBit* const words = dm->words + sg->word;
    uint64_t bad = 0u;
    uint64_t again = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < sg->need_n; i += 1u)
    {
        const uint64_t w = eng->is_defined_bits[needs[i].w];
        bad |= (~w & needs[i].defined) | (w & needs[i].undefined);
    }
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < sg->plain_n; i += 1u)
    {
        bad |= macros[plain[i].w] & plain[i].m;
    }
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < sg->exact_n; i += 1u)
    {
        // The definition's hash, waiting or not.
        const uint32_t id = exact[i].id;
        const bool waits = ((dm->mac_wait[id >> 6] >> (id & 63u)) & 1u) != 0u;
        const uint64_t* const hash = waits ? &pool->macs[dm->ids[id].mac_eff].def_hash : &eng->macro_def_hash[eng->macro_of_ident[id]];
        bad |= (((macros[id >> 6] >> (id & 63u)) & 1u) ^ 1u) | (*hash ^ exact[i].dh);
    }
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < sg->word_n; i += 1u)
    {
        // A macro that waits has the text that every segment gives it, if there is only one.
        const uint32_t w = words[i].w;
        again |= macros[w] & words[i].m & (~dm->mac_wait[w] | dm->texts_of[w]);
    }
    bool ok = bad == 0u;
    // Under the strict -std= options another text for a macro that is there may be an error (wf_hdr_seg_ok).
    if (BUSTER_UNLIKELY(again != 0u || sg->macs_steps || !sg->macs_lazy) && ok && eng->pp_strict_ansi)
    {
        const WfHdrVariant* const v = &pool->vars[sg->var];
        const WfHdrSeg at = wf_hdr_seg_bounds(pool, v, sg->no);
        ok = !wf_dm_redefines_cold(eng, sg, at.a.mac, at.b.mac);
    }
    return ok;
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
    const WfDmMarks* at;    // the marks of its tokens
    uint32_t declared_n;    // the names that the item declares, those that found room in declared
    uint32_t declared[32];
    uint32_t item;
    bool ok;             // it is known which names the item declares
    bool waits;          // ... and it may wait for a mention
    bool whole;          // ... or no item of the segment may
    bool own;            // the tokens are the unit's own text: what they declare is told to the segments that mention it
    bool marks;          // an attribute or an assembler name of the item belongs to its symbol
};

// The first token from p on whose bit is set in one field of the marks, or n. bits is that field of the first ones.
static inline uint32_t wf_dm_next_mark(const uint64_t* bits, uint32_t p, uint32_t n)
{
    const uint32_t step = (uint32_t)(sizeof(WfDmMarks) / sizeof(uint64_t));
    uint32_t w = p >> 6;
    uint64_t m = p < n ? bits[(size_t)w * step] & (~UINT64_C(0) << (p & 63u)) : 0u;
    while (m == 0u && (w << 6) + 64u < n)
    {
        w += 1u;
        m = bits[(size_t)w * step];
    }
    const uint32_t r = m != 0u ? (w << 6) + (uint32_t)__builtin_ctzll(m) : n;
    return r < n ? r : n;
}

// p is at an opening bracket; returns the place after the one that closes it, or e. Opening kinds are even.
static inline uint32_t wf_dm_group_end(const uint8_t* k, const WfDmMarks* marks, uint32_t p, uint32_t e)
{
    uint32_t j = p;
    if (BUSTER_LIKELY(((marks[p >> 6].level >> (p & 63u)) & 1u) != 0u))
    {
        j = wf_dm_next_mark(&marks->closes, p + 1u, e);
    }
    else
    {
        uint32_t depth = 1u;
        while (depth != 0u && j < e)
        {
            j = wf_dm_next_mark(&marks->brackets, j + 1u, e);
            depth += j < e ? ((k[j] & 1u) == 0u ? 1u : UINT32_MAX) : 0u;
        }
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

// The segments before that use segment seg, and those that use them, into out: from the sets of users of those that are new. Returns
// whether there are any.
BUSTER_WF_COLD
static bool wf_dm_before_users_cold(const WfDemand* dm, uint32_t seg, uint64_t out[BUSTER_WF_DM_BLOCKS][8])
{
    const uint32_t blocks = dm->before_top;
    uint64_t left[BUSTER_WF_DM_BLOCKS][8];
    memset(out, 0, (size_t)blocks * sizeof(out[0]));
    memset(left, 0, (size_t)blocks * sizeof(left[0]));
    bool any = false;
    bool more = true;
    while (more)
    {
        for (uint32_t b = 0u; b < blocks; b += 1u)
        {
            const __m512i was = _mm512_loadu_si512((const void*)out[b]);
            const __m512i now = _mm512_and_si512(_mm512_loadu_si512((const void*)wf_dm_row(dm, dm->users, b, seg)), _mm512_loadu_si512((const void*)dm->before[b]));
            _mm512_storeu_si512((void*)left[b], _mm512_or_si512(_mm512_loadu_si512((const void*)left[b]), _mm512_andnot_si512(was, now)));
            _mm512_storeu_si512((void*)out[b], _mm512_or_si512(was, now));
        }
        more = false;
        for (uint32_t w = 0u; w < blocks * 8u && !more; w += 1u)
        {
            uint64_t* const m = &left[w >> 3][w & 7u];
            if (*m != 0u)
            {
                seg = (w << 6) + (uint32_t)__builtin_ctzll(*m);
                *m &= *m - 1u;
                more = true;
                any = true;
            }
        }
    }
    return any;
}

static inline void wf_dm_contexts_cold(WfDemand* dm, uint32_t pos);

// The unit's own text declares id: the segments that mention it depend on that, and so do the active ones that use those.
BUSTER_WF_COLD
static void wf_dm_own_cold(WfDemand* dm, uint32_t id, bool weak)
{
    const uint32_t name = dm->unit * 2u + (weak ? 0u : 1u);
    dm->ids[id].own = name > dm->ids[id].own ? name : dm->ids[id].own; // for the segments that are indexed later
    for (uint32_t r = dm->ids[id].mentioned; r != 0u; r = dm->mentioners[r].next)
    {
        const uint32_t seg = dm->mentioners[r].seg & ~BUSTER_WF_DM_LOOSE;
        WfDmSeg* const sg = &dm->segs[seg];
        if ((!weak || (dm->mentioners[r].seg & BUSTER_WF_DM_LOOSE) != 0u) && sg->own != dm->unit)
        {
            sg->own = dm->unit;
            dm->own_met = true;
            if (sg->unit == dm->unit)
            {
                uint64_t users[BUSTER_WF_DM_BLOCKS][8];
                wf_dm_contexts_cold(dm, UINT32_MAX); // before has all active segments then
                dm->own_used = true;
                const bool any = wf_dm_before_users_cold(dm, seg, users);
                for (uint32_t w = 0u; w < dm->before_top * 8u && any; w += 1u)
                {
                    for (uint64_t m = users[w >> 3][w & 7u]; m != 0u; m &= m - 1u)
                    {
                        dm->segs[(w << 6) + (uint32_t)__builtin_ctzll(m)].own = dm->unit;
                    }
                }
            }
        }
    }
}

BUSTER_WF_COLD
static void wf_dm_declare_cold(WfDmScan* s, uint32_t id, bool weak)
{
    WfDemand* const dm = s->dm;
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS || (!s->own && !BUSTER_WF_DM_FITS(dm, refs, dm->ref_count + 2u)))
    {
        s->ok = false;
    }
    else if (s->own)
    {
        wf_dm_own_cold(dm, id, weak);
    }
    else
    {
        s->declared[s->declared_n & 31u] = id;
        s->declared_n += 1u;
        const uint32_t item = s->item | (weak ? BUSTER_WF_DM_WEAK : 0u);
        uint32_t head = dm->ids[id].head;
        if (head == 0u && !weak)
        {
            dm->ids[id].head = s->item | BUSTER_WF_DM_ONE;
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
            dm->ids[id].head = head;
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

// The item has id in an attribute. One that makes a declaration more than a declaration keeps the item from waiting.
static inline void wf_dm_attribute_name(WfDmScan* s, uint32_t id)
{
    uint8_t* const cls = &s->dm->ids[id].attr;
    if (BUSTER_UNLIKELY(*cls == 0u))
    {
        *cls = wf_dm_attr_class_cold(s->eng, id);
    }
    s->waits = s->waits && *cls != 2u;
    s->whole = s->whole || *cls == 4u;
    s->marks = s->marks || *cls == 3u;
}

// An attribute group from p, after its keyword; returns the place after it.
BUSTER_WF_COLD
static uint32_t wf_dm_attribute_cold(WfDmScan* s, uint32_t p, uint32_t e)
{
    uint32_t r = p;
    if (p < e && s->k[p] == WF_TOK_LPAREN)
    {
        r = wf_dm_group_end(s->k, s->at, p, e);
        for (uint32_t j = p; j < r; j += 1u)
        {
            if (s->k[j] == WF_TOK_IDENT)
            {
                wf_dm_attribute_name(s, s->d[j]);
            }
        }
    }
    else
    {
        s->ok = false;
    }
    return r;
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
                const uint8_t kind = (uint8_t)(1u << (t == WF_TOK_KW_STRUCT ? 0u : (t == WF_TOK_KW_UNION ? 1u : 2u)));
                uint8_t* const kinds = &s->dm->ids[tag].tag_kinds;
                wf_dm_declare_cold(s, tag, !defines && (!s->own || (*kinds & ~kind) == 0u));
                *kinds |= s->own ? 0u : kind;
            }
            if (defines && t == WF_TOK_KW_ENUM)
            {
                const uint32_t end = wf_dm_group_end(k, s->at, q, e);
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

// The names that the item in [i, e) declares, and whether it may wait for a mention of them. body: it ends in a function's body.
BUSTER_WF_COLD
static void wf_dm_item_cold(WfDmScan* s, uint32_t i, uint32_t e, bool body)
{
    s->ok = true;
    s->waits = true;
    s->marks = false;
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
            p = wf_dm_group_end(k, s->at, p + 1u, e);
        }
        else if (wf_tok_is_atomic_kw(t, d[p]))
        {
            // A qualifier, or with parentheses the type: `_Atomic(T)`.
            const bool type = p + 1u < e && k[p + 1u] == WF_TOK_LPAREN;
            typed = typed || type;
            p = type ? wf_dm_group_end(k, s->at, p + 1u, e) : p + 1u;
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
                p = wf_dm_group_end(k, s->at, p, e);
            }
        }
        else if (t == WF_TOK_IDENT && !typed)
        {
            typed = true;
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
        s->ok = p + 1u == e && (tag_defined || tag != 0u);
        s->waits = s->waits && !is_static && !is_extern && !is_typedef && !is_inline;
        if (s->ok && !tag_defined && !s->own)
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
            while (s->ok && name == 0u)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_STAR || t == WF_TOK_LPAREN || t == WF_TOK_KW_CONST || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_RESTRICT ||
                    (p < e && wf_tok_is_atomic_kw(t, d[p])))
                {
                    p += 1u;
                }
                else if (t == WF_TOK_KW_ATTRIBUTE)
                {
                    const uint32_t from = p;
                    p = wf_dm_attribute_cold(s, p + 1u, e);
                    wf_dm_tags_cold(s, from, p);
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
                s->waits = s->waits && (is_typedef || is_fn || (is_extern && !is_static));
            }
            const uint32_t declared = name;
            bool next = false;
            while (s->ok && !done && !next)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_LBRACE)
                {
                    // Only a static inline function emits nothing when nothing calls it, whatever else declares it.
                    s->waits = s->waits && is_inline && is_static;
                    p = wf_dm_group_end(k, s->at, p, e);
                    s->ok = body && is_fn && p == e;
                    done = true;
                }
                else if (t == WF_TOK_ASSIGN)
                {
                    s->waits = false;
                    while (p < e && k[p] != WF_TOK_COMMA && k[p] != WF_TOK_SEMI)
                    {
                        const bool group = k[p] == WF_TOK_LPAREN || k[p] == WF_TOK_LBRACKET || k[p] == WF_TOK_LBRACE;
                        p = group ? wf_dm_group_end(k, s->at, p, e) : p + 1u;
                    }
                }
                else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
                {
                    // A tag that is named in a bound is declared there, as in `int a[sizeof(struct s*)]`. One in a parameter list is not known behind it.
                    const uint32_t from = p;
                    p = wf_dm_group_end(k, s->at, p, e);
                    wf_dm_tags_cold(s, from, t == WF_TOK_LBRACKET ? p : from);
                }
                else if (t == WF_TOK_KW_ATTRIBUTE)
                {
                    const uint32_t from = p;
                    p = wf_dm_attribute_cold(s, p + 1u, e);
                    wf_dm_tags_cold(s, from, p);
                }
                else if (t == WF_TOK_KW_ASM && p + 1u < e && k[p + 1u] == WF_TOK_LPAREN)
                {
                    s->marks = true;
                    p = wf_dm_group_end(k, s->at, p + 1u, e);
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
            if (s->marks && declared != 0u && !s->own)
            {
                s->dm->marked[declared >> 6] |= UINT64_C(1) << (declared & 63u);
            }
        }
    }
    // What a declarator or an initializer declares in an expression (`sizeof(struct s { int a; })`) isn't looked for.
    const uint64_t* const braces = &s->at->braces;
    for (uint32_t j = body ? e : wf_dm_next_mark(braces, spec_end + 2u, e); j < e && s->ok; j = wf_dm_next_mark(braces, j + 1u, e))
    {
        const uint8_t t = k[k[j - 1u] == WF_TOK_IDENT ? j - 2u : j - 1u];
        s->ok = t != WF_TOK_KW_STRUCT && t != WF_TOK_KW_UNION && t != WF_TOK_KW_ENUM && t != WF_TOK_KW_ATTRIBUTE && t != WF_TOK_RPAREN;
    }
}

// What a token outside of all brackets can be in an item of a plain shape. 0 for any other.
enum WfDmPlainClass
{
    WF_DM_PLAIN_TYPE = 1,      // a keyword that names a type
    WF_DM_PLAIN_NAME = 2,
    WF_DM_PLAIN_STAR = 4,
    WF_DM_PLAIN_QUALIFIER = 8, // or `extern`, `static`, `inline` or `typedef`
    WF_DM_PLAIN_ATTRIBUTE = 16,
    WF_DM_PLAIN_BRACKET = 32,  // or the `;`
};
static const uint8_t wf_dm_plain_class[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = WF_DM_PLAIN_NAME,
    [WF_TOK_STAR] = WF_DM_PLAIN_STAR,
    [WF_TOK_LPAREN] = WF_DM_PLAIN_BRACKET,
    [WF_TOK_RPAREN] = WF_DM_PLAIN_BRACKET,
    [WF_TOK_SEMI] = WF_DM_PLAIN_BRACKET,
    [WF_TOK_KW_FLOAT128... WF_TOK_KW_SIGNED] = WF_DM_PLAIN_TYPE,
    [WF_TOK_KW_BOOL... WF_TOK_KW_DOUBLE] = WF_DM_PLAIN_TYPE,
    [WF_TOK_KW_INT128... WF_TOK_KW_COMPLEX] = WF_DM_PLAIN_TYPE,
    [WF_TOK_KW_TYPEDEF... WF_TOK_KW_RESTRICT] = WF_DM_PLAIN_QUALIFIER,
    [WF_TOK_KW_EXTENSION] = WF_DM_PLAIN_QUALIFIER,
    [WF_TOK_KW_NORETURN] = WF_DM_PLAIN_QUALIFIER,
    [WF_TOK_KW_ATTRIBUTE] = WF_DM_PLAIN_ATTRIBUTE,
};
_Static_assert(WF_TOK_KW_FLOAT == WF_TOK_KW_BOOL + 1 && WF_TOK_KW_DOUBLE == WF_TOK_KW_FLOAT + 1 && WF_TOK_KW_COMPLEX == WF_TOK_KW_INT128 + 1, "the types' keywords");
_Static_assert(WF_TOK_KW_TYPEDEF == 75 && WF_TOK_KW_RESTRICT == 81, "typedef, static, extern, const, volatile, inline and restrict");

// 64 bits of one field of the marks from token i on.
static inline uint64_t wf_dm_marks_from(const uint64_t* bits, uint32_t i)
{
    const uint32_t step = (uint32_t)(sizeof(WfDmMarks) / sizeof(uint64_t));
    const uint64_t* const at = bits + (size_t)(i >> 6) * step;
    const uint32_t b = i & 63u;
    return at[0] >> b | at[step] << 1u << (63u - b);
}

// Four in five items are a prototype, an `extern` object or a typedef of 64 tokens or less, with one type that is a keyword's or a name's:
// `extern int (name) (char *s) __attribute__ ((nothrow));`. Masks over all its tokens show where such an item ends, which name it declares and
// what its attributes are. Returns its end, or 0 for any other item, which wf_dm_item_end_cold and wf_dm_item_cold read. Then *name is the name's
// token, *waits says whether it may wait but for its attributes, and *attributes has the tokens of those.
static inline uint32_t wf_dm_plain_item(const uint8_t* k, const WfDmMarks* marks, uint32_t i, uint32_t n, uint32_t* name, bool* waits, uint64_t* attributes)
{
    const __mmask64 in = (__mmask64)_bzhi_u64(~UINT64_C(0), n - i < 64u ? n - i : 64u);
    const __m512i v = _mm512_maskz_loadu_epi8(in, (const void*)(k + i));
    const __m512i cls = _mm512_maskz_permutex2var_epi8(~_mm512_movepi8_mask(v), _mm512_load_si512((const void*)wf_dm_plain_class), v,
                                                       _mm512_load_si512((const void*)(wf_dm_plain_class + 64u)));
    const uint64_t level = wf_dm_marks_from(&marks->level, i) & (uint64_t)in;
    const uint64_t semi = _blsi_u64((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) & level);
    const uint64_t item = _blsmsk_u64(semi);
    const uint64_t outer = level & item;
    const uint64_t closes = wf_dm_marks_from(&marks->closes, i) & item;
    const uint64_t opens = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & outer;
    const uint64_t attribute = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8(WF_DM_PLAIN_ATTRIBUTE)) & outer;
    const uint64_t first = attribute << 1;
    const uint64_t odd = ((uint64_t)_mm512_testn_epi8_mask(cls, cls) & outer) | (wf_dm_marks_from(&marks->braces, i) & item) | (first & ~opens);
    // The groups, from the opening bracket to the closing one, and of those the attributes'.
    const uint64_t groups = (closes << 1) - opens;
    const uint64_t behind = _pdep_u64(_pext_u64(first, opens), closes);
    const uint64_t lists = (behind << 1) - (first & opens);
    // A tag that an attribute names is declared there: wf_dm_item_cold enters it.
    const uint64_t tags = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)), _mm512_set1_epi8(3)) & lists;
    const uint64_t others = opens & ~first;
    const uint64_t second = _blsr_u64(others);
    const uint64_t left = outer & ~groups & ~attribute & ~semi;
    // The name is in front of the parameters, alone in parentheses in front of them, or the last of all.
    const uint64_t names = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8(WF_DM_PLAIN_NAME));
    const uint64_t lone = _blsi_u64(others) << 1;
    const uint64_t last = left != 0u ? UINT64_C(1) << (63u - (uint32_t)_lzcnt_u64(left)) : 0u;
    const uint64_t declared = second != 0u ? lone : last;
    const uint64_t rest = left & ~declared;
    const uint64_t types = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8(WF_DM_PLAIN_TYPE)) & rest;
    const uint64_t typed = names & rest;
    const uint64_t stars = _blsi_u64((uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8(WF_DM_PLAIN_STAR)) & rest);
    const uint64_t storage = (uint64_t)_mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_KW_TYPEDEF)), _mm512_set1_epi8(2)) & rest;
    const uint64_t externs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_EXTERN)) & storage;
    const uint64_t typedefs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_TYPEDEF)) & storage;
    // The parameters follow the name, or the parentheses around it, and nothing but attributes follows them.
    const bool shape = others == 0u ? true
                       : second == 0u ? (declared << 1) == others
                                      : _blsr_u64(second) == 0u && second == lone << 2 && ((closes >> 1) & lone) != 0u && last < lone;
    const bool ok = semi != 0u && (odd | tags) == 0u && shape && (declared & names) != 0u && (typed & (typed - 1u)) == 0u && (types != 0u) != (typed != 0u) &&
                    ((types | typed | storage) & ~(stars - 1u)) == 0u;
    *name = i + (uint32_t)_tzcnt_u64(declared);
    *waits = others != 0u || typedefs != 0u || (externs != 0u && storage == externs);
    *attributes = lists;
    return ok ? i + (uint32_t)_tzcnt_u64(semi) + 1u : 0u;
}

// The end of the item that starts at i: after its `;`, or after its body's `}`. 0 when it does not end before n.
BUSTER_WF_COLD
static uint32_t wf_dm_item_end_cold(const uint8_t* k, const WfDmMarks* marks, uint32_t i, uint32_t n, bool* out_body)
{
    uint32_t end = 0u;
    bool init = false;
    bool stop = false;
    uint32_t tag = UINT32_MAX; // the last `struct`, `union` or `enum`
    *out_body = false;
    uint32_t j = i;
    while (!stop)
    {
        j = wf_dm_next_mark(&marks->stops, j, n);
        const uint8_t t = j < n ? k[j] : (uint8_t)WF_TOK_EOF;
        if (t == WF_TOK_SEMI)
        {
            end = j + 1u;
            stop = true;
        }
        else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
        {
            // An attribute group between `struct` and its tag leaves a brace the member list.
            const uint32_t g = wf_dm_group_end(k, marks, j, n);
            tag = tag != UINT32_MAX && k[j - 1u] == WF_TOK_KW_ATTRIBUTE ? tag + (g - j) + 1u : UINT32_MAX;
            j = g;
        }
        else if (t == WF_TOK_LBRACE)
        {
            const uint32_t g = wf_dm_group_end(k, marks, j, n);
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

static inline uint32_t wf_dm_idents(const uint8_t* restrict kind, const uint32_t* restrict data, uint32_t cnt, uint32_t* restrict out);

// Whether an entry in a name's list does more than to mention a tag: `struct s;` doesn't.
static inline bool wf_dm_defines(const WfDemand* dm, const WfHdrReplayPool* pool, uint32_t ref)
{
    const WfDmItem* const it = &dm->items[ref & ~BUSTER_WF_DM_WEAK];
    const uint8_t t = pool->tok_kind[it->tok];
    return (ref & BUSTER_WF_DM_WEAK) == 0u && !(it->tok_n == 3u && (t == WF_TOK_KW_STRUCT || t == WF_TOK_KW_UNION || t == WF_TOK_KW_ENUM));
}

// Segment seg uses segment other: other declares a name that seg mentions.
static inline void wf_dm_use(WfDemand* dm, uint32_t seg, uint32_t other)
{
    const uint64_t apart = seg != other ? 1u : 0u;
    wf_dm_row(dm, dm->uses, other >> 9, seg)[(other >> 6) & 7u] |= apart << (other & 63u);
    wf_dm_row(dm, dm->users, seg >> 9, other)[(seg >> 6) & 7u] |= apart << (seg & 63u);
}

// Segment seg mentions id for the first time, where it may declare it. False when there is no room for more.
static inline bool wf_dm_mention(WfDemand* dm, uint32_t seg, uint32_t id, bool declares)
{
    const uint32_t own = dm->ids[id].own;
    const uint32_t n = dm->mentioner_count;
    const bool room = BUSTER_WF_DM_FITS(dm, mentioners, n + 2u);
    if (own > dm->unit * 2u || (own == dm->unit * 2u && !declares))
    {
        dm->segs[seg].own = dm->unit;
        dm->own_met = true;
    }
    dm->mentioners[n] = (WfDmMentioner){ .seg = seg | (declares ? 0u : BUSTER_WF_DM_LOOSE), .next = dm->ids[id].mentioned };
    dm->ids[id].mentioned = n;
    dm->mentioner_count = n + (room ? 1u : 0u);
    return room;
}

// Of the c identifiers at ids those that run dm->mark meets for the first time, in their order. Returns how many.
static inline uint32_t wf_dm_first_of(WfDemand* dm, uint32_t* ids, uint32_t c)
{
    WfHdrIdent* const rows = dm->ids;
    const uint32_t mark = dm->mark;
    uint32_t n = 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t j = 0u; j < c; j += 1u)
    {
        const uint32_t id = ids[j];
        const uint32_t was = rows[id].in_item;
        rows[id].in_item = mark;
        ids[n] = id;
        n += was != mark ? 1u : 0u;
    }
    return n;
}

// The item that a name's list has first, the last one that declares it. UINT32_MAX for none.
static inline uint32_t wf_dm_last_of(const WfDemand* dm, uint32_t head)
{
    const bool one = (head & BUSTER_WF_DM_ONE) != 0u;
    const bool listed = !one && head != 0u && dm->refs[head].next != UINT32_MAX;
    return one ? head & ~BUSTER_WF_DM_ONE : (listed ? dm->refs[head].item & ~BUSTER_WF_DM_WEAK : UINT32_MAX);
}

// The item, which segment seg has last, declares id: those that mentioned it before use seg.
static inline void wf_dm_tell(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t seg, uint32_t item, uint32_t id)
{
    WfHdrIdent* const row = &dm->ids[id];
    const uint32_t kinds = row->tag_kinds;
    const bool mixed = (kinds & (kinds - 1u)) != 0u;
    const bool defines = mixed || wf_dm_defines(dm, pool, (row->head & BUSTER_WF_DM_ONE) != 0u ? item : dm->refs[row->head].item);
    const uint32_t tell = dm->told_no + (defines ? 1u : 0u);
    if (row->told < tell)
    {
        row->told = tell;
        for (uint32_t r = row->mentioned; r != 0u; r = dm->mentioners[r].next)
        {
            if (defines || (dm->mentioners[r].seg & BUSTER_WF_DM_LOOSE) != 0u)
            {
                wf_dm_use(dm, dm->mentioners[r].seg & ~BUSTER_WF_DM_LOOSE, seg);
            }
        }
    }
}

// Relates segment seg by its item, which was entered last, to the segments that declare a name that it mentions, and to those that
// mention one that it declares. A tag that seg declares itself, if only by `struct s* p;`, is the same whether others mention it: then
// only their definitions count, unless some call it a union. False when there is no room for more.
BUSTER_WF_COLD
static bool wf_dm_relate_cold(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t seg, uint32_t item, const WfDmScan* s)
{
    const WfDmItem* const it = &dm->items[item];
    const uint32_t item0 = dm->segs[seg].item;
    const bool many = s->declared_n > sizeof(s->declared) / sizeof(s->declared[0]);
    uint32_t ids[BUSTER_WF_DM_SCAN + 16u];
    bool ok = true;
    for (uint32_t i = 0u; i < s->declared_n && !many; i += 1u)
    {
        wf_dm_tell(dm, pool, seg, item, s->declared[i]);
    }
    for (uint32_t i = 0u; i < it->tok_n && ok; i += BUSTER_WF_DM_SCAN)
    {
        const uint32_t left = it->tok_n - i;
        const uint32_t all = wf_dm_idents(pool->tok_kind + it->tok + i, pool->tok_data + it->tok + i, left < BUSTER_WF_DM_SCAN ? left : BUSTER_WF_DM_SCAN, ids);
        for (uint32_t j = 0u; j < all && BUSTER_UNLIKELY(many); j += 1u)
        {
            if (wf_dm_last_of(dm, dm->ids[ids[j]].head) == item)
            {
                wf_dm_tell(dm, pool, seg, item, ids[j]);
            }
        }
        const uint32_t c = wf_dm_first_of(dm, ids, all);
        for (uint32_t j = 0u; j < c && ok; j += 1u)
        {
            const uint32_t id = ids[j];
            const uint32_t head = dm->ids[id].head;
            const uint32_t last = wf_dm_last_of(dm, head);
            const bool declares = last == item;
            if ((head & BUSTER_WF_DM_ONE) != 0u)
            {
                if (last < item0)
                {
                    wf_dm_use(dm, seg, dm->items[last].seg);
                }
            }
            else if (last != UINT32_MAX)
            {
                const uint32_t kinds = dm->ids[id].tag_kinds;
                const bool mixed = (kinds & (kinds - 1u)) != 0u;
                for (uint32_t r = head; r != 0u; r = dm->refs[r].next)
                {
                    const uint32_t other = dm->refs[r].item & ~BUSTER_WF_DM_WEAK;
                    if (other < item0 && (!declares || mixed || wf_dm_defines(dm, pool, dm->refs[r].item)))
                    {
                        wf_dm_use(dm, seg, dm->items[other].seg);
                    }
                }
            }
            ok = wf_dm_mention(dm, seg, id, declares);
        }
    }
    return ok;
}

// Marks n tokens, and says in *pragmas whether there is a pragma among them. False when they can't be split: a bracket is closed that
// was not opened there, or the brackets are nested a hundred deep.
BUSTER_WF_COLD
static bool wf_dm_marks_cold(WfDemand* dm, const uint8_t* k, uint32_t n, bool* pragmas)
{
    if (n > dm->marks_cap || dm->marks == NULL)
    {
        const uint32_t toks = n < 8192u ? 8192u : 2u * n;
        dm->marks = (WfDmMarks*)wf_hr_alloc_cold(dm->pool, ((uint64_t)toks / 64u + 2u) * sizeof(WfDmMarks), 64u);
        dm->marks_cap = dm->marks != NULL ? toks : 0u;
    }
    bool ok = n <= dm->marks_cap;
    bool pragma = false;
    int32_t depth = 0;
    const __m512i lane_end = _mm512_set1_epi8(15);
    for (uint32_t j = 0u; j < n && ok; j += 64u)
    {
        const uint32_t r = n - j;
        const __mmask64 in = r >= 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << r) - 1u);
        const __m512i v = _mm512_maskz_loadu_epi8(in, (const void*)(k + j));
        // The six brackets are the kinds 16 to 21, the opening ones even, then comes `;`.
        const __m512i from = _mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_LPAREN));
        const uint64_t brackets = (uint64_t)_mm512_mask_cmplt_epu8_mask(in, from, _mm512_set1_epi8(6));
        const uint64_t closes = brackets & (uint64_t)_mm512_test_epi8_mask(from, _mm512_set1_epi8(1));
        const uint64_t opens = brackets & ~closes;
        // The depth behind each token: the sum of the steps up to it, in the 16-byte lanes first, then over them.
        __m512i d = _mm512_mask_set1_epi8(_mm512_maskz_set1_epi8((__mmask64)opens, 1), (__mmask64)closes, -1);
        d = _mm512_add_epi8(d, _mm512_bslli_epi128(d, 1));
        d = _mm512_add_epi8(d, _mm512_bslli_epi128(d, 2));
        d = _mm512_add_epi8(d, _mm512_bslli_epi128(d, 4));
        d = _mm512_add_epi8(d, _mm512_bslli_epi128(d, 8));
        __m512i lanes = _mm512_shuffle_epi8(d, lane_end);
        lanes = _mm512_add_epi8(lanes, _mm512_maskz_mov_epi64(0xfcu, _mm512_shuffle_i64x2(lanes, lanes, 0x90)));
        lanes = _mm512_add_epi8(lanes, _mm512_maskz_mov_epi64(0xf0u, _mm512_shuffle_i64x2(lanes, lanes, 0x40)));
        d = _mm512_add_epi8(_mm512_add_epi8(d, _mm512_maskz_mov_epi64(0xfcu, _mm512_shuffle_i64x2(lanes, lanes, 0x90))), _mm512_set1_epi8((char)depth));
        const uint64_t zero = (uint64_t)_mm512_testn_epi8_mask(d, d);
        const uint64_t level = zero | (opens & (uint64_t)_mm512_cmpeq_epi8_mask(d, _mm512_set1_epi8(1)));
        const uint64_t others = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_ASSIGN))) |
                                (uint64_t)_mm512_mask_cmplt_epu8_mask(in, _mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)), _mm512_set1_epi8(3));
        dm->marks[j >> 6] = (WfDmMarks){
            .brackets = brackets,
            .level = level,
            .closes = closes & level,
            .stops = (brackets | others) & level,
            .braces = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACE)),
        };
        pragma = pragma || _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) != 0u;
        ok = (_mm512_movepi8_mask(d) & in) == 0u;
        depth += (int32_t)__builtin_popcountll(opens) - (int32_t)__builtin_popcountll(closes);
        ok = ok && depth < 64;
    }
    *pragmas = pragma;
    return ok;
}

// Splits a segment's tokens into items and enters the names that they declare, and those of its macro definitions. Its number + 1, or 0
// when it can't have one.
BUSTER_WF_COLD
static uint32_t wf_dm_index_seg_cold(WfEngine* eng, WfDemand* dm, uint32_t var, uint32_t no, const WfHdrSeg* at, bool has_lit)
{
    uint32_t result = 0u;
    const bool counts = at->b.need - at->a.need <= UINT16_MAX && at->b.plain - at->a.plain <= UINT16_MAX && at->b.exact - at->a.exact <= UINT16_MAX;
    dm->segs_full = dm->segs_full || dm->seg_count >= dm->segs_cap;
    if (counts && dm->seg_count < dm->segs_cap)
    {
        const WfHdrReplayPool* const pool = eng->hdr_pool;
        const uint32_t a = at->a.tok;
        const uint32_t b = at->b.tok;
        const uint8_t* const k = pool->tok_kind + a;
        const uint32_t* const d = pool->tok_data + a;
        const uint32_t n = b - a;
        const uint32_t seg = dm->seg_count;
        const uint32_t item0 = dm->item_count;
        bool pragmas = false;
        const bool splits = wf_dm_marks_cold(dm, k, n, &pragmas);
        uint32_t i = 0u;
        WfDmScan s = { .dm = dm, .k = k, .d = d, .eng = eng, .at = dm->marks };
        const uint32_t always0 = dm->always_count;
        bool lazy = eng->dm_items && splits && seg < dm->lazy_cap;
        bool open = false;
        dm->segs[seg] = (WfDmSeg){ .item = item0 };
        dm->told_no += 2u;
        dm->ids_top = eng->ident_count + 1u;
        dm->mark += 1u;
        while (lazy && i < n)
        {
            bool body = false;
            uint32_t name = 0u;
            uint64_t attributes = 0u;
            const uint32_t plain = wf_dm_plain_item(k, dm->marks, i, n, &name, &s.waits, &attributes);
            const bool pragma = k[i] == WF_TOK_PRAGMA_PACK;
            const uint32_t e = plain != 0u ? plain : pragma ? i + 1u : wf_dm_item_end_cold(k, dm->marks, i, n, &body);
            lazy = e != 0u && BUSTER_WF_DM_FITS(dm, items, dm->item_count + 1u) && BUSTER_WF_DM_FITS(dm, mentions_of, dm->item_count + 1u) &&
                   BUSTER_WF_DM_FITS(dm, always, dm->always_count + 1u) && e - i <= UINT16_MAX;
            if (lazy && (pragma || e > i + 1u))
            {
                const uint32_t it = dm->item_count;
                const bool asserts = k[i] == WF_TOK_KW_STATIC_ASSERT;
                s.item = it;
                s.declared_n = 0u;
                if (BUSTER_LIKELY(plain != 0u))
                {
                    s.ok = true;
                    s.marks = false;
                    for (uint64_t left = attributes & (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_maskz_loadu_epi8((__mmask64)attributes, (const void*)(k + i)), _mm512_set1_epi8((char)WF_TOK_IDENT));
                         left != 0u; left = _blsr_u64(left))
                    {
                        wf_dm_attribute_name(&s, d[i + (uint32_t)_tzcnt_u64(left)]);
                    }
                    wf_dm_declare_cold(&s, d[name], false);
                    dm->marked[d[name] >> 6] |= s.marks ? UINT64_C(1) << (d[name] & 63u) : 0u;
                }
                else
                {
                    s.ok = asserts;
                    s.waits = false;
                    if (!pragma && !asserts)
                    {
                        wf_dm_item_cold(&s, i, e, body);
                    }
                }
                const bool packs = pragma || (pragmas && memchr(k + i, WF_TOK_PRAGMA_PACK, e - i) != NULL);
                // What isn't known to wait well comes with every unit: a definition, an assertion, a pragma or a declaration around one.
                if (packs || !s.ok || !s.waits)
                {
                    dm->always[dm->always_count] = it;
                    dm->always_count += 1u;
                    open = open || packs || !s.ok;
                }
                dm->items[it] = (WfDmItem){ .tok = a + i, .tok_n = (uint16_t)(e - i), .seg = (uint16_t)seg };
                dm->item_count += 1u;
                lazy = !s.whole && wf_dm_relate_cold(dm, pool, seg, it, &s);
            }
            i = e != 0u ? e : n;
        }
        // The names of a segment that is not lazy stay in the index: their items' segment is never active.
        dm->segs[seg] = (WfDmSeg){
            .need = at->a.need,
            .plain = at->a.plain,
            .exact = at->a.exact,
            .need_n = (uint16_t)(at->b.need - at->a.need),
            .plain_n = (uint16_t)(at->b.plain - at->a.plain),
            .exact_n = (uint16_t)(at->b.exact - at->a.exact),
            .var = var,
            .no = no,
            .item = item0,
            .item_n = dm->item_count - item0,
            .always = always0,
            .always_n = dm->always_count - always0,
            .lazy = lazy,
            .has_lit = has_lit,
            .tok_n = n,
            .own = dm->segs[seg].own,
            .open = open,
        };
        dm->seg_count += 1u;
        result = seg + 1u;
        wf_dm_index_macs_cold(pool, dm, seg, at->a.mac, at->b.mac);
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
    // What ends with `}` may be a function, or a struct whose `;` comes later: wf_dm_before_cold sees which.
    return depth == 0 && (fill == 0u || k[fill - 1u] == WF_TOK_SEMI || k[fill - 1u] == WF_TOK_RBRACE);
}

// The index's record of a variant's segment, made at its first replay. NULL when this replay can't use one.
BUSTER_WF_WARM_FE
static WfDmSeg* wf_dm_seg_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t seg_no, uint16_t* slot)
{
    WfDmSeg* result = NULL;
    WfDemand* const dm = wf_dm_ensure_cold(eng);
    if (dm != NULL)
    {
        uint32_t s = *slot;
        if (BUSTER_UNLIKELY(s == 0u))
        {
            const WfHdrSeg at = wf_hdr_seg_bounds(eng->hdr_pool, v, seg_no);
            s = wf_dm_index_seg_cold(eng, dm, (uint32_t)(v - eng->hdr_pool->vars), seg_no, &at, v->i64_count != 0u || v->has_float != 0u);
            *slot = (uint16_t)s;
        }
        result = s != 0u ? &dm->segs[s - 1u] : NULL;
    }
    return result;
}

static inline uint64_t wf_dm_hash(uint64_t a, uint64_t b)
{
    const uint64_t h = (a ^ (b * UINT64_C(0xbf58476d1ce4e5b9))) * UINT64_C(0x9e3779b97f4a7c15);
    return h ^ (h >> 32);
}

// The tokens of the tile from own_end to end are whole declarations of the unit's own, or are taken for such: which names do they declare?
BUSTER_WF_COLD
static void wf_dm_own_text_cold(WfEngine* eng, WfDemand* dm, uint32_t end)
{
    const uint8_t* const k = eng->tile->kind + dm->own_end;
    const uint32_t* const d = eng->tile->data + dm->own_end;
    const uint32_t n = end - dm->own_end;
    WfDmScan s = { .dm = dm, .k = k, .d = d, .eng = eng, .own = true };
    bool pragmas = false;
    dm->own_open = dm->own_open || n >= BUSTER_WF_HR_REC_MAX_TOKS || !wf_dm_marks_cold(dm, k, n, &pragmas) || pragmas;
    dm->ids_top = eng->ident_count + 1u;
    s.at = dm->marks;
    for (uint32_t i = 0u; i < n && !dm->own_open;)
    {
        bool body = false;
        const uint32_t e = wf_dm_item_end_cold(k, dm->marks, i, n, &body);
        s.ok = true;
        if (e > i + 1u && k[i] != WF_TOK_KW_STATIC_ASSERT)
        {
            wf_dm_item_cold(&s, i, e, body);
        }
        dm->own_open = e == 0u || !s.ok;
        i = e;
    }
    dm->own_end = end;
}

// Enters segment seg behind those in before and returns its context: a hash of the segment and of the contexts of the segments before
// it that it uses. So it is the same in two units only where each name that the segment mentions, and each that those declarations
// mention, has the same declarations. 0 where it depends on the unit's own text. A segment that declares a name which one before it
// mentions, such as the struct behind that one's typedef, changes the context of that one and of all that use it, for those that come
// after.
BUSTER_WF_WARM_FE
static uint64_t wf_dm_enter_cold(WfDemand* dm, uint32_t seg)
{
    WfDmSeg* const sg = &dm->segs[seg];
    uint64_t sum = dm->context_all;
    bool own = dm->own_open || (dm->own_met && sg->own == dm->unit);
    __m512i late = _mm512_setzero_si512();
    for (uint32_t b = 0u; b < dm->before_top; b += 1u)
    {
        const __m512i before = _mm512_loadu_si512((const void*)dm->before[b]);
        const uint64_t* const uses = wf_dm_row(dm, dm->uses, b, seg);
        late = _mm512_or_si512(late, _mm512_and_si512(before, _mm512_loadu_si512((const void*)wf_dm_row(dm, dm->users, b, seg))));
        for (uint32_t words = (uint32_t)_mm512_test_epi64_mask(before, _mm512_loadu_si512((const void*)uses)); words != 0u; words &= words - 1u)
        {
            const uint32_t w = (uint32_t)__builtin_ctz(words);
            for (uint64_t m = dm->before[b][w] & uses[w]; m != 0u; m &= m - 1u)
            {
                const uint32_t other = (b << 9) + (w << 6) + (uint32_t)__builtin_ctzll(m);
                sum += wf_dm_hash(dm->contexts[other], 1u);
                own = own || (BUSTER_UNLIKELY(dm->own_met) && dm->segs[other].own == dm->unit);
            }
        }
    }
    const uint64_t context = wf_dm_hash(sum, (uint64_t)seg + 2u);
    dm->contexts[seg] = context;
    dm->context_all = sg->open ? wf_dm_hash(dm->context_all, context) : dm->context_all;
    if (BUSTER_UNLIKELY(own))
    {
        sg->own = dm->unit;
        dm->own_met = true;
        dm->own_used = true;
    }
    if (_mm512_test_epi64_mask(late, late) != 0u)
    {
        uint64_t users[BUSTER_WF_DM_BLOCKS][8];
        (void)wf_dm_before_users_cold(dm, seg, users);
        for (uint32_t w = 0u; w < dm->before_top * 8u; w += 1u)
        {
            for (uint64_t m = users[w >> 3][w & 7u]; m != 0u; m &= m - 1u)
            {
                const uint32_t user = (w << 6) + (uint32_t)__builtin_ctzll(m);
                dm->contexts[user] = wf_dm_hash(dm->contexts[user], context);
            }
        }
    }
    dm->before_top = (seg >> 9) >= dm->before_top ? (seg >> 9) + 1u : dm->before_top;
    dm->before[seg >> 9][(seg >> 6) & 7u] |= UINT64_C(1) << (seg & 63u);
    return own ? 0u : context;
}

// The unit took a kept walk last. When the unit's active segments are those that the walk was kept with, it has their contexts.
BUSTER_WF_WARM_FE
static void wf_dm_kept_contexts_cold(WfDemand* dm)
{
    const WfDmEdge* const e = &dm->edges[dm->last_edge - 1u];
    const WfDmCheck* const kept = dm->kept + e->kept;
    const uint32_t n = e->kept_n;
    bool same = n > dm->context_n && n <= dm->act_count && !dm->text_used && !dm->own_open && !dm->own_used;
    for (uint32_t i = 0u; i < n && same; i += 1u)
    {
        same = dm->acts[i].seg == kept[i].seg;
    }
    for (uint32_t i = 0u; i < n && same; i += 1u)
    {
        const uint32_t seg = kept[i].seg;
        dm->contexts[seg] = kept[i].context;
        dm->before_top = (seg >> 9) >= dm->before_top ? (seg >> 9) + 1u : dm->before_top;
        dm->before[seg >> 9][(seg >> 6) & 7u] |= UINT64_C(1) << (seg & 63u);
    }
    dm->context_all = same ? e->context_all : dm->context_all;
    dm->context_n = same ? n : dm->context_n;
    dm->last_edge = 0u;
}

// Finds the contexts of the active segments from context_n on that stand at pos or before it.
BUSTER_WF_WARM_FE
static void wf_dm_contexts_find_cold(WfDemand* dm, uint32_t pos)
{
    if (dm->last_edge != 0u)
    {
        wf_dm_kept_contexts_cold(dm);
    }
    while (dm->context_n < dm->act_count && dm->acts[dm->context_n].pos <= pos)
    {
        (void)wf_dm_enter_cold(dm, dm->acts[dm->context_n].seg);
        dm->context_n += 1u;
    }
}

static inline void wf_dm_contexts_cold(WfDemand* dm, uint32_t pos)
{
    if (BUSTER_UNLIKELY(dm->last_edge != 0u || dm->context_n < dm->act_count))
    {
        wf_dm_contexts_find_cold(dm, pos);
    }
}

// Whether all items of a segment were compiled in this context before.
static inline bool wf_dm_was_checked(WfDemand* dm, uint32_t seg, uint64_t context)
{
    WfDmSeg* const sg = &dm->segs[seg];
    bool result = context != 0u && sg->good == context;
    if (!result && context != 0u)
    {
        uint32_t c = sg->checked;
        for (uint32_t i = 0u; i < BUSTER_WF_DM_SEG_CHECKS && c != 0u && dm->checks[c].context != context; i += 1u)
        {
            c = dm->checks[c].next;
        }
        result = c != 0u && dm->checks[c].context == context;
        sg->good = result ? context : sg->good;
    }
    return result;
}

// The unit compiled with all items of the segments in pending: in those contexts their items may wait from now on.
BUSTER_WF_WARM_FE
static void wf_dm_checked_cold(WfDemand* dm)
{
    for (uint32_t i = 0u; i < dm->pending_n && BUSTER_WF_DM_FITS(dm, checks, dm->check_count + 1u); i += 1u)
    {
        WfDmSeg* const sg = &dm->segs[dm->pending[i].seg];
        dm->checks[dm->check_count] = dm->pending[i];
        dm->checks[dm->check_count].next = sg->checked;
        sg->checked = dm->check_count;
        dm->check_count += 1u;
    }
    dm->pending_n = 0u;
}

static inline bool wf_dm_is_before(const WfDemand* dm, uint32_t seg)
{
    return ((dm->before[seg >> 9][(seg >> 6) & 7u] >> (seg & 63u)) & 1u) != 0u;
}

// Segment seg, which has this context, stands in the tile as text with n tokens, from own_end on. All its items are compiled there, so it
// is checked in the context if the unit compiles.
//
// That is the context at its entry, whatever a later segment or the unit's text changes: a unit that looks for it asks at the same point.
// And no check that is put off needs the later state for an item that nothing names. Struct bodies, lists of parameters and inline functions
// wait for a use, which is a mention; what the end of the unit checks is a definition or has an attribute, and those always come.
static inline void wf_dm_as_text(WfDemand* dm, uint32_t seg, uint64_t context, uint32_t n)
{
    if (context != 0u && !wf_dm_was_checked(dm, seg, context) && BUSTER_WF_DM_FITS(dm, pending, dm->pending_n + 1u))
    {
        dm->pending[dm->pending_n] = (WfDmCheck){ .context = context, .seg = seg };
        dm->pending_n += 1u;
    }
    dm->own_end += n;
    dm->text_used = true;
}

static WfDmSeg* wf_dm_var_seg_cold(WfEngine* eng, uint32_t var, uint32_t no);

// Enters the next segment that the unit read as text, if its tokens start at own_end and it could wait elsewhere.
BUSTER_WF_WARM_FE
static bool wf_dm_enter_text_cold(WfEngine* eng, WfDemand* dm)
{
    const WfDmText* const t = &dm->texts[dm->text_n];
    bool ok = dm->text_n < dm->text_count && t->pos == dm->own_end && t->var != 0u;
    WfDmSeg* const sg = ok ? wf_dm_var_seg_cold(eng, t->var - 1u, t->no) : NULL;
    const uint32_t seg = sg != NULL ? (uint32_t)(sg - dm->segs) : 0u;
    // A header that comes twice declares everything again.
    ok = sg != NULL && sg->lazy && sg->tok_n == t->end - t->pos && sg->unit != dm->unit && !wf_dm_is_before(dm, seg);
    if (ok)
    {
        wf_dm_contexts_cold(dm, t->pos);
        wf_dm_as_text(dm, seg, wf_dm_enter_cold(dm, seg), sg->tok_n);
        dm->text_n += 1u;
    }
    return ok;
}

// Asks the tokens of the tile before fill that were not asked yet what they declare. They end between two declarations.
BUSTER_WF_WARM_FE
static void wf_dm_before_cold(WfEngine* eng, WfDemand* dm, uint32_t fill)
{
    while (dm->own_end < fill)
    {
        if (!wf_dm_enter_text_cold(eng, dm))
        {
            // Up to the next segment that is complete they are taken for the unit's own.
            while (dm->text_n < dm->text_count && (dm->texts[dm->text_n].pos <= dm->own_end || dm->texts[dm->text_n].var == 0u))
            {
                dm->text_n += 1u;
            }
            const uint32_t next = dm->text_n < dm->text_count ? dm->texts[dm->text_n].pos : fill;
            wf_dm_own_text_cold(eng, dm, next < fill ? next : fill);
        }
    }
}

// The unit's first segment is active or is to be split, or its first text is there: the contexts of the unit before it go. When it comes
// back to a header that the one before it read as text, var with 1 added, that one's texts behind all that waited are entered first: it
// compiled with them.
BUSTER_WF_WARM_FE
static void wf_dm_settle_cold(WfEngine* eng, WfDemand* dm, uint32_t var)
{
    bool back = false;
    dm->rest = false;
    for (uint32_t i = dm->text_n; i < dm->text_count && var != 0u && !back; i += 1u)
    {
        back = dm->texts[i].var == var;
    }
    if (back)
    {
        const uint32_t unit = dm->unit;
        dm->unit = dm->rest_unit;
        dm->act_count = dm->act_total;
        while (wf_dm_enter_text_cold(eng, dm))
        {
        }
        dm->act_count = 0u;
        dm->unit = unit;
        wf_dm_checked_cold(dm);
    }
    wf_dm_clear_contexts(dm);
}

static inline void wf_dm_settle(WfEngine* eng, WfDemand* dm, uint32_t var)
{
    if (BUSTER_UNLIKELY(dm->rest))
    {
        wf_dm_settle_cold(eng, dm, var);
    }
}

// The recording that is active has got the tile's tokens [start, end).
BUSTER_WF_WARM_FE
static void wf_dm_note_text_cold(WfEngine* eng, const WfHdrRecorder* rec, uint32_t start, uint32_t end)
{
    WfDemand* const dm = eng->dm_items && !eng->dm_full ? wf_dm_ensure_cold(eng) : NULL;
    if (dm != NULL && !dm->filled)
    {
        wf_dm_settle(eng, dm, 0u);
        WfDmText* const last = &dm->texts[dm->text_count - (dm->text_count != 0u ? 1u : 0u)];
        if (dm->text_count != 0u && last->recording == rec->number && last->no == rec->ip_count && last->end == start)
        {
            last->end = end;
        }
        else if (BUSTER_WF_DM_FITS(dm, texts, dm->text_count + 1u))
        {
            dm->texts[dm->text_count] = (WfDmText){ .recording = rec->number, .no = rec->ip_count, .pos = start, .end = end };
            dm->text_count += 1u;
        }
    }
}

// Recording rec is complete, as var.
BUSTER_WF_WARM_FE
static void wf_dm_note_var_cold(WfEngine* eng, const WfHdrRecorder* rec, uint32_t var)
{
    WfDemand* const dm = eng->dm;
    for (uint32_t i = dm != NULL ? dm->text_count : 0u; i > 0u && dm->texts[i - 1u].recording >= rec->number; i -= 1u)
    {
        dm->texts[i - 1u].var = dm->texts[i - 1u].recording == rec->number ? var + 1u : dm->texts[i - 1u].var;
    }
}

// Whether segments may wait at the tile's token fill, where sg is the first one that would. Then what the tile has before it was asked
// for what it declares.
BUSTER_WF_WARM_FE
static bool wf_dm_opens_cold(WfEngine* eng, const WfDmSeg* sg, uint32_t fill)
{
    WfDemand* const dm = eng->dm;
    const bool result = !eng->dm_full && !dm->filled && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail && wf_dm_at_file_scope(eng, dm, fill);
    if (result)
    {
        wf_dm_settle(eng, dm, sg->var + 1u);
        wf_dm_before_cold(eng, dm, fill);
    }
    return result;
}

// A header without a guard may come twice: its second copy joins the tile.
static inline bool wf_dm_can_wait(const WfDemand* dm, const WfDmSeg* sg)
{
    return sg->lazy && sg->unit != dm->unit;
}

// A replayed segment that can wait reaches the tile at fill, where segments may (wf_dm_opens_cold). True when it is active and its tokens
// wait. False when they have to join the tile: where no unit compiled them in this context yet, and where they depend on the unit's own
// text before them.
static inline bool wf_dm_activate_open(WfEngine* eng, WfDmSeg* sg, uint32_t fill, uint32_t i64_base, uint32_t f64_base)
{
    WfDemand* const dm = eng->dm;
    const uint32_t seg = (uint32_t)(sg - dm->segs);
    bool result = BUSTER_WF_DM_FITS(dm, acts, dm->act_count + 1u) && wf_dm_items_fit(dm, dm->unit_items + sg->item_n) && !wf_dm_is_before(dm, seg);
    if (result)
    {
        wf_dm_contexts_cold(dm, fill);
        const uint64_t context = wf_dm_enter_cold(dm, seg);
        result = wf_dm_was_checked(dm, seg, context);
        if (!result && fill + sg->tok_n + 64u <= BUSTER_WF_TILE_MAX)
        {
            wf_dm_as_text(dm, seg, context, sg->tok_n);
            dm->stat_new += 1u;
        }
    }
    if (result)
    {
        sg->unit = dm->unit;
        sg->act = dm->act_count;
        sg->first = dm->unit_items;
        dm->acts[dm->act_count] = (WfDmAct){ .seg = seg, .pos = fill, .i64_base = i64_base, .f64_base = f64_base };
        dm->act_count += 1u;
        dm->context_n = dm->act_count;
        dm->unit_items += sg->item_n;
        dm->unit_always += sg->always_n;
        dm->stat_lazy += 1u;
    }
    return result;
}

// The same for any segment at any place.
BUSTER_WF_WARM_FE
static bool wf_dm_activate_cold(WfEngine* eng, WfDmSeg* sg, uint32_t fill, uint32_t i64_base, uint32_t f64_base)
{
    WfDemand* const dm = eng->dm;
    const bool result = wf_dm_can_wait(dm, sg) && wf_dm_opens_cold(eng, sg, fill) && wf_dm_activate_open(eng, sg, fill, i64_base, f64_base);
    if (!result)
    {
        dm->building = 0u;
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
        const bool is_def = ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u;
        const bool is_mac = is_def && ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u && wf_mac_hash_of(eng, id, &dh);
        const uint64_t state = is_mac ? 2u : (is_def ? 1u : 0u);
        env = wf_dm_mix(env, ((uint64_t)id << 2) + state);
        env = wf_dm_mix(env, is_mac ? dh : 0u);
    }
    dm->own_n = 0u;
    dm->building = 0u;
    if (env != 0u && usable)
    {
        if (BUSTER_UNLIKELY(2u * (dm->edge_count + 1u) > dm->edge_slots) && dm->edge_slots < 2u * WF_DM_MOST_edges)
        {
            (void)wf_dm_place_edges_cold(dm, dm->edge_slots * 4u < 2u * WF_DM_MOST_edges ? dm->edge_slots * 4u : 2u * WF_DM_MOST_edges);
        }
        uint32_t slot = wf_dm_edge_slot(env, vidx, dm->edge_slots);
        uint32_t e = dm->edge_ht[slot];
        while (e != 0u && (dm->edges[e - 1u].env != env || dm->edges[e - 1u].vidx != vidx))
        {
            slot = (slot + 1u) & (dm->edge_slots - 1u);
            e = dm->edge_ht[slot];
        }
        if (e == 0u && 2u * (dm->edge_count + 1u) <= dm->edge_slots && BUSTER_WF_DM_FITS(dm, edges, dm->edge_count + 1u))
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
            if (eng->pp_if_depth + (uint32_t)dm->edges[e - 1u].if_peak <= 64)
            {
                result = e;
            }
            else
            {
                env = 0;
            }
        }
    }
    dm->env = wf_dm_mix(env, (uint64_t)vidx + (UINT64_C(1) << 40));
    return result;
}

// Word w of the temporary sets, cleared at its first use.
static inline uint32_t wf_dm_tmp_word(WfDemand* dm, uint32_t w, uint32_t n)
{
    if (dm->tmp[w].no != dm->tmp_no)
    {
        dm->tmp[w] = (WfDmWord){ .no = dm->tmp_no };
        dm->tmp_words[n] = w;
        n += 1u;
    }
    return n;
}

// Of the names that several segments define, which definition the edge's segments leave.
BUSTER_WF_WARM_FE
static void wf_dm_edge_shares_cold(WfDemand* dm, WfDmEdge* e)
{
    WfDmSeg* const macs = &e->macs;
    const uint32_t* const path = dm->paths + e->path + e->op_n;
    macs->shared = 0u;
    dm->mark += 1u;
    for (uint32_t i = e->path_n; i > 0u;)
    {
        i -= 1u;
        for (uint32_t h = dm->segs[path[i]].shared; h != 0u && BUSTER_WF_DM_FITS(dm, shares, dm->share_count + 1u); h = dm->shares[h].next)
        {
            const uint32_t id = dm->shares[h].id;
            if (dm->ids[id].in_item != dm->mark)
            {
                dm->ids[id].in_item = dm->mark;
                wf_dm_share_cold(dm, macs, id, dm->shares[h].eff);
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
    uint32_t most = 0u; // of the words that its segments touch
    for (uint32_t i = 0u; i < dm->walk_n && dm->walk_n <= BUSTER_WF_DM_MAX_PATH; i += 1u)
    {
        most += (uint32_t)dm->segs[dm->walk[i]].word_n + dm->segs[dm->walk[i]].undef_n;
    }
    if (dm->walk_n <= BUSTER_WF_DM_MAX_PATH && BUSTER_WF_DM_FITS(dm, paths, dm->path_count + 2u * dm->walk_n) &&
        BUSTER_WF_DM_FITS(dm, words, dm->word_count + 2u * most) && BUSTER_WF_DM_FITS(dm, condfx, dm->condfx_count + 1u))
    {
        WfDmSeg macs = { .word = dm->word_count, .macs_lazy = true };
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
                uint64_t* const on = j < sg->word_n ? &dm->tmp[w[j].w].on : &dm->tmp[w[j].w].off;
                uint64_t* const off = j < sg->word_n ? &dm->tmp[w[j].w].off : &dm->tmp[w[j].w].on;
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
                const uint64_t m = pass == 0u ? dm->tmp[w].on : dm->tmp[w].off;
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
        e->path = dm->path_count;
        for (uint32_t i = 0u; i < dm->walk_n; i += 1u)
        {
            const WfDmSeg* const sg = &dm->segs[dm->walk[i]];
            if (sg->tok_n != 0u)
            {
                dm->paths[dm->path_count] = dm->walk[i];
                dm->path_count += 1u;
                e->op_n += 1u;
                e->item_n += sg->item_n;
            }
        }
        memcpy(dm->paths + dm->path_count, dm->walk, (size_t)dm->walk_n * sizeof(uint32_t));
        dm->path_count += dm->walk_n;
        dm->condfx[dm->condfx_count] = fx;
        macs.condfx = dm->condfx_count;
        dm->condfx_count += 1u;
        e->macs = macs;
        wf_dm_edge_shares_cold(dm, e);
        e->quiet = dm->cond_quiet;
        wf_dm_settle(eng, dm, 0u);
        wf_dm_contexts_cold(dm, UINT32_MAX);
        e->context_all = dm->context_all;
        e->kept = dm->kept_count;
        e->kept_n = dm->text_used || dm->own_open || dm->own_used || !BUSTER_WF_DM_FITS(dm, kept, dm->kept_count + dm->act_count) ? 0u : dm->act_count;
        for (uint32_t i = 0u; i < e->kept_n; i += 1u)
        {
            dm->kept[e->kept + i] = (WfDmCheck){ .context = dm->contexts[dm->acts[i].seg], .seg = dm->acts[i].seg };
        }
        dm->kept_count += e->kept_n;
        e->state = 2u;
        dm->stat_edges += 1u;
    }
}

// Takes edge e at fill. False, with nothing done, when some segment of it can't wait here. Each was checked in its context when the
// walk was kept, and the unit's state gives it the same one, as long as no segment depends on the unit's own text.
BUSTER_WF_WARM_FE
static bool wf_dm_edge_take_cold(WfEngine* eng, WfDmEdge* e, uint32_t fill)
{
    WfDemand* const dm = eng->dm;
    const WfDmSeg* const macs = &e->macs;
    const uint32_t* const ops = dm->paths + e->path;
    bool ok = !dm->filled && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail &&
              BUSTER_WF_DM_FITS(dm, acts, dm->act_count + e->op_n) && wf_dm_items_fit(dm, dm->unit_items + e->item_n) &&
              (e->op_n == 0u || (!eng->dm_full && wf_dm_at_file_scope(eng, dm, fill)));
    const uint32_t unit = dm->unit;
    wf_dm_settle(eng, dm, 0u);
    if (ok && e->op_n != 0u && dm->own_end != fill)
    {
        wf_dm_before_cold(eng, dm, fill);
    }
    ok = ok && (e->op_n == 0u || (!dm->own_open && !dm->own_used));
    for (uint32_t i = 0u; i < e->op_n; i += 1u)
    {
        ok = ok && dm->segs[ops[i]].unit != unit && dm->segs[ops[i]].own != unit;
        ok = ok && !(dm->text_used && wf_dm_is_before(dm, ops[i]));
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
            sg->first = first;
            dm->acts[a] = (WfDmAct){ .seg = ops[i], .pos = fill, .i64_base = UINT32_MAX, .f64_base = UINT32_MAX };
            a += 1u;
            first += sg->item_n;
            dm->unit_always += sg->always_n;
        }
        dm->act_count = a;
        dm->unit_items = first;
        dm->stat_lazy += e->op_n;
        if (BUSTER_UNLIKELY(e->share_gen != dm->share_gen))
        {
            wf_dm_edge_shares_cold(dm, e);
        }
        wf_dm_apply_macs_cold(eng, macs);
        dm->last_edge = (uint32_t)(e - dm->edges) + 1u;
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
    return sg->unit == dm->unit ? sg->first + (item - sg->item) : UINT32_MAX;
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
    WfHdrIdent* const restrict idents = dm->ids;
    uint32_t* const restrict names = dm->names;
    const uint32_t unit = dm->unit;
    for (uint32_t j = 0u; j < c; j += 1u)
    {
        const uint32_t id = ids[j];
        const uint32_t was = idents[id].seen;
        idents[id].seen = unit;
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
    uint32_t* const out = dm->mentions + dm->mention_count;
    uint32_t n = 0u;
    dm->mark += 1u;
    for (uint32_t i = 0u; i < it->tok_n; i += BUSTER_WF_DM_SCAN)
    {
        const uint32_t left = it->tok_n - i;
        const uint32_t all = wf_dm_idents(pool->tok_kind + it->tok + i, pool->tok_data + it->tok + i, left < BUSTER_WF_DM_SCAN ? left : BUSTER_WF_DM_SCAN, ids);
        const uint32_t c = wf_dm_first_of(dm, ids, all);
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (uint32_t j = 0u; j < c; j += 1u)
        {
            const uint32_t id = ids[j];
            const uint32_t w = id >> 6;
            const uint64_t bit = UINT64_C(1) << (id & 63u);
            const uint64_t alone = dm->ids[id].head == (item | BUSTER_WF_DM_ONE) ? ~dm->marked[w] : 0u;
            const uint64_t keep = dm->has[w] & ~alone & bit;
            out[n] = id;
            n += keep != 0u ? 1u : 0u;
            dm->watch[w] |= bit ^ keep;
        }
    }
    *me = (WfDmMention){ .first = dm->mention_count, .n = n, .gen = dm->mention_gen };
    dm->mention_count += me->n;
}

// Appends to names what a taken item mentions.
static inline uint32_t wf_dm_scan_item(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t item, uint32_t n)
{
    if (BUSTER_LIKELY(dm->mentions_of[item].gen == dm->mention_gen))
    {
        n = wf_dm_note(dm, dm->mentions + dm->mentions_of[item].first, dm->mentions_of[item].n, n);
    }
    else if (BUSTER_WF_DM_FITS(dm, mentions, dm->mention_count + dm->items[item].tok_n))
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

// The unit mentions id, which several items declare: the active ones are taken, and what those mention that were not taken before is
// appended to names, from n on. Adds the tokens that they add to *added.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_follow_cold(WfDemand* dm, const WfHdrReplayPool* pool, uint32_t id, uint32_t n, uint32_t* added)
{
    uint32_t first = UINT32_MAX;
    uint32_t first_item = 0u;
    uint32_t r = dm->ids[id].head;
    bool more = true;
    while (more)
    {
        // The last turn is for the first active item, whose mention of a tag may be all that it has.
        const bool last = r == 0u;
        const uint32_t ref = last ? first_item : dm->refs[r].item;
        const uint32_t item = ref & ~BUSTER_WF_DM_WEAK;
        const uint32_t order = last ? first : wf_dm_order(dm, item);
        const uint32_t adds = order != UINT32_MAX && (ref & BUSTER_WF_DM_WEAK) == 0u ? wf_dm_take(dm, item, order) : 0u;
        if (adds != 0u)
        {
            *added += adds;
            n = wf_dm_scan_item(dm, pool, item, n);
        }
        first_item = order < first ? item : first_item;
        first = order < first ? order : first;
        r = last ? 0u : dm->refs[r].next;
        more = !last;
    }
    return n;
}

// Copies a variant's literals into the unit's pools: where they start there.
BUSTER_WF_WARM_FE
static void wf_hdr_copy_lits_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t* i64_base, uint32_t* f64_base)
{
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    *i64_base = eng->i64_count;
    *f64_base = eng->f64_count;
    if (eng->i64_count + v->i64_count >= BUSTER_WF_MAX_I64_POOL ||
        (BUSTER_UNLIKELY(eng->f64_count + v->f64_count > eng->f64_cap) &&
         !wf_grow_f64_pool_cold(eng, eng->f64_count + v->f64_count)))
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
        if (BUSTER_UNLIKELY(head8 == UINT64_C(0x69746c6975625f5f) && n > 10u && p[8] == 'n' && p[9] == '_' && dm->ids[id].head == 0u && BUSTER_WF_DM_FITS(dm, refs, dm->ref_count + 1u)))
        {
            char name[256];
            const uint32_t len = n - 10u < sizeof(name) ? n - 10u : (uint32_t)sizeof(name);
            memcpy(name, p + 10u, len);
            const uint32_t to = wf_intern_one(eng, (const uint8_t*)name, len, NULL);
            dm->refs[dm->ref_count] = (WfDmRef){ .item = to, .next = UINT32_MAX };
            dm->ids[id].head = dm->ref_count;
            dm->ref_count += 1u;
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
        }
    }
    dm->named = end;
    dm->ids_top = eng->ident_count + 1u;
}

// The tile has an attribute that names a function by a string: every string after a `(` counts as a mention.
BUSTER_WF_COLD
static uint32_t wf_dm_strings_cold(WfEngine* eng, uint32_t end, uint32_t n)
{
    WfDemand* const dm = eng->dm;
    const WfTile* const tile = eng->tile;
    uint64_t open = 0u; // the token before is a `(`
    for (uint32_t i = 0u; i < end; i += 64u)
    {
        const uint32_t left = end - i;
        const __mmask64 in = left >= 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << left) - 1u);
        const __m512i k = _mm512_maskz_loadu_epi8(in, (const void*)(tile->kind + i));
        const uint64_t opens = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LPAREN));
        for (uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_STR)) & ((opens << 1) | open); m != 0u; m &= m - 1u)
        {
            const uint32_t at = tile->data[i + (uint32_t)__builtin_ctzll(m)];
            const uint8_t* const p = eng->src + at;
            uint32_t len = 1u;
            while (at < eng->src_arena_cap && p[0] == '"' && len < 256u && wf_ident_char_lut[p[len]] != 0u)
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
        open = opens >> 63;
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
            result |= (((dm->marked[id >> 6] >> (id & 63u)) & 1u) != 0u) & (dm->ids[id].seen != dm->unit);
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
    uint8_t* tk = tile->kind;
    uint32_t* td = tile->data;
    uint32_t added = 0u;
    dm->filled = true;
    dm->whole = goes_on;
    for (uint32_t a = 0u; a < dm->act_count && goes_on; a += 1u)
    {
        const WfDmSeg* const sg = &dm->segs[dm->acts[a].seg];
        for (uint32_t i = 0u; i < sg->item_n; i += 1u)
        {
            added += wf_dm_take(dm, sg->item + i, sg->first + i);
        }
    }
    uint32_t names = 0u;
    if (BUSTER_LIKELY(!goes_on))
    {
        wf_dm_new_names_cold(eng);
        if (BUSTER_UNLIKELY(eng->ident_count + 64u > dm->names_cap))
        {
            const uint32_t cap = eng->ident_count + eng->ident_count / 2u + 4096u;
            uint32_t* const place = (uint32_t*)wf_hr_alloc_cold(eng->hdr_pool, (uint64_t)cap * sizeof(uint32_t), 64u);
            dm->names_cap = place != NULL ? cap : 0u;
            dm->names = place;
        }
        if (dm->names == NULL)
        {
            wf_fail_cold(eng, "header index capacity exceeded");
        }
        else
        {
            names = wf_dm_scan(dm, tk, td, end, 0u);
        }
        for (uint32_t a = 0u; a < dm->act_count && BUSTER_UNLIKELY(dm->unit_always != 0u) && dm->names != NULL; a += 1u)
        {
            const WfDmSeg* const sg = &dm->segs[dm->acts[a].seg];
            for (uint32_t i = 0u; i < sg->always_n; i += 1u)
            {
                const uint32_t item = dm->always[sg->always + i];
                added += wf_dm_take(dm, item, sg->first + (item - sg->item));
                names = wf_dm_scan_item(dm, pool, item, names);
            }
        }
    }
    for (uint32_t w = 0u; w < names; w += 1u)
    {
        const uint32_t id = dm->names[w];
        const uint32_t head = dm->ids[id].head;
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
            names = wf_dm_follow_cold(dm, pool, id, names, &added);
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
            // The tile starts shorter than it may get, and moves when it gets longer.
            wf_tile_need(eng, end + added + 1024u);
            tk = tile->kind;
            td = tile->data;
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
    dm->act_total = dm->act_count;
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
        fprintf(stderr, "headers on demand: segments=%u items=%u waited=%u full=%u new=%u taken=%u walks=%u handed_over=%u includes_kept=%u includes_taken=%u\n",
                dm->seg_count, dm->item_count, dm->stat_lazy, dm->stat_eager, dm->stat_new, dm->stat_taken, dm->stat_walks, dm->stat_handed, dm->stat_edges, dm->stat_edge_hits);
    }
}
