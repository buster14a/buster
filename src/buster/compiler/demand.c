// Header declarations on demand (#4961, research prototype).
//
// One process that compiles many units reads a header's text once: its variants hold the tokens that the header leaves
// (wf_hdr_replay_seg_cold). Those tokens are the largest class of work that a unit does not need. Of musl's 294,066
// header declarations in 1,336 units, the units name 11,078.
//
// So a later unit does not take a segment's tokens. It notes that the segment is active and at which token of the tile
// it stands. Before a tile is lowered, wf_dm_fill finds the header declarations that its tokens name, and what those
// name in turn, and puts them into the tile where they stood. The lowered token stream is then the one of a full
// replay less the declarations whose names occur nowhere in it, so nothing that is lowered can tell the difference.
//
// - A segment is split once into items: a typedef, a prototype, an `extern` object, a struct, union or enum, or an
//   inline function. An index holds the items that declare each identifier. A segment with anything else in it (a
//   definition that emits something, an assertion, a pragma) is replayed in full, as is one that starts or ends inside
//   a declaration.
// - An item is taken when any name that it declares is mentioned, in whatever name space, so the closure takes too
//   much at times and never too little. A tag is also declared by a mere mention at file scope: the first active item
//   that mentions it is taken with those that define it.
// - A header is read in full, with all its diagnostics, by the first unit that includes it.
//
// Macros wait too. A segment's definitions set the bits that say which identifiers are macros, so every test of them
// is exact, and a definition is filled in when something first asks for it (wf_mid_of).

#define BUSTER_WF_DM_MAX_SEGS 16384u
#define BUSTER_WF_DM_MAX_ITEMS 131072u
#define BUSTER_WF_DM_MAX_REFS 524288u
#define BUSTER_WF_DM_MAX_USES 2097152u
#define BUSTER_WF_DM_MAX_ACTS 4096u
#define BUSTER_WF_DM_UNIT_ITEMS 65536u
#define BUSTER_WF_DM_MAX_WORDS 262144u
#define BUSTER_WF_DM_MAX_SHARES 131072u
#define BUSTER_WF_DM_WEAK 0x80000000u

BUSTER_WF_WARM_FE
static void wf_pp_undef_id(WfEngine* eng, uint32_t id);

typedef struct WfDmItem WfDmItem;
struct WfDmItem
{
    uint32_t tok;     // its first token in the replay pool
    uint32_t tok_n;   // its tokens
    uint32_t use;     // the first of the identifiers in it, in uses
    uint16_t use_n;
    uint16_t seg;
};

// One item that declares an identifier. Weak: it only mentions a tag at file scope.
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
    uint32_t shared; // its macros that another segment defines too, a list in shares
};

// A name that several segments define: which definition is the segment's.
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
    uint32_t added;  // tokens that the last wf_dm_fill put there
};

struct WfDemand
{
    uint32_t epoch;      // the epoch of the persistent identifiers that the index is for, 0 for none
    uint32_t unit;       // the unit's number: what a mark must equal
    uint32_t seg_count;
    uint32_t item_count;
    uint32_t ref_count;  // refs[0] ends a list
    uint32_t use_count;
    uint32_t act_count;
    uint32_t unit_items; // items of the active segments
    uint32_t depth_pos;  // the tile's tokens before it have the nesting depth in depth
    int32_t depth;
    uint32_t work_n;
    uint32_t mark;       // for the identifiers of one item
    bool filled;         // the unit's names were followed once: no new segment may join
    uint32_t word_count;
    uint32_t share_count; // shares[0] ends a list
    uint32_t waits;      // at most so many macros wait
    uint32_t wait_top;   // the words of mac_wait before it can be set
    uint32_t stat_lazy;
    uint32_t stat_eager;
    uint32_t stat_taken;
    uint32_t stat_items;
    uint64_t has[BUSTER_WF_MAX_IDENTS / 64u]; // identifiers that an item declares
    uint32_t head[BUSTER_WF_MAX_IDENTS];
    uint32_t seen[BUSTER_WF_MAX_IDENTS];      // the unit that followed the name
    uint32_t in_item[BUSTER_WF_MAX_IDENTS];
    uint64_t mac_wait[BUSTER_WF_MAX_IDENTS / 64u]; // the unit's macros whose definitions are still to be filled in
    uint32_t mac_eff[BUSTER_WF_MAX_IDENTS];   // ... each one's definition in the replay pool's macs
    uint32_t mac_seg[BUSTER_WF_MAX_IDENTS];   // the segment that defined it first, + 1; the top bit: others do too
    WfBakedBit words[BUSTER_WF_DM_MAX_WORDS];
    WfDmShare shares[BUSTER_WF_DM_MAX_SHARES];
    WfDmSeg segs[BUSTER_WF_DM_MAX_SEGS];
    WfDmItem items[BUSTER_WF_DM_MAX_ITEMS];
    WfDmRef refs[BUSTER_WF_DM_MAX_REFS];
    uint32_t uses[BUSTER_WF_DM_MAX_USES];
    WfDmAct acts[BUSTER_WF_DM_MAX_ACTS];
    uint64_t cond_live[BUSTER_WF_MAX_INC_DEPTH][4]; // by include depth: a conditional header's items still to come
    uint64_t need[BUSTER_WF_DM_UNIT_ITEMS / 64u]; // by the unit's order; zero between units
    uint32_t work[BUSTER_WF_DM_UNIT_ITEMS];
};

BUSTER_WF_COLD
static WfDemand* wf_dm_ensure_cold(WfEngine* eng)
{
    WfDemand* dm = eng->dm;
    if (dm == NULL)
    {
        void* const p = mmap(NULL, sizeof(WfDemand), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED)
        {
            dm = (WfDemand*)p;
            eng->dm = dm;
        }
    }
    return dm;
}

// Drops the index: the identifiers' numbers or the replay pool's tokens changed.
BUSTER_WF_COLD
static void wf_dm_reset_cold(WfDemand* dm, uint32_t epoch)
{
    if (dm->seg_count != 0u)
    {
        memset(dm->has, 0, sizeof(dm->has));
        memset(dm->head, 0, sizeof(dm->head));
        memset(dm->mac_seg, 0, sizeof(dm->mac_seg));
    }
    dm->word_count = 0u;
    dm->share_count = 1u;
    dm->seg_count = 0u;
    dm->item_count = 0u;
    dm->ref_count = 1u;
    dm->use_count = 0u;
    dm->epoch = epoch;
}

static inline void wf_dm_begin_unit(WfEngine* eng)
{
    WfDemand* const dm = eng->dm;
    if (dm != NULL)
    {
        dm->unit += 1u;
        dm->act_count = 0u;
        dm->unit_items = 0u;
        dm->depth_pos = 0u;
        dm->depth = 0;
        dm->filled = false;
        memset(dm->mac_wait, 0, (size_t)dm->wait_top * sizeof(uint64_t));
        dm->wait_top = 0u;
        dm->waits = 0u;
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
    if (BUSTER_UNLIKELY(mid == 0u && eng->dm_on))
    {
        mid = wf_dm_macro_cold(eng, id);
    }
    return mid;
}

// Another definition or none replaces id's: a waiting one is dropped.
static inline void wf_dm_forget(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->dm_on && eng->dm != NULL))
    {
        eng->dm->mac_wait[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
    }
}

// Whether id names a macro and, in *out, the hash of its definition, waiting or not.
static inline bool wf_mac_hash_of(const WfEngine* eng, uint32_t id, uint64_t* out)
{
    const uint32_t mid = eng->macro_of_ident[id];
    bool result = mid != 0u;
    *out = eng->macro_def_hash[mid];
    if (BUSTER_UNLIKELY(mid == 0u && eng->dm_on && wf_dm_waits(eng, id)))
    {
        *out = eng->hdr_pool->macs[eng->dm->mac_eff[id]].def_hash;
        result = true;
    }
    return result;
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
    while (w > 0u && words[w - 1u].w != id >> 6)
    {
        w -= 1u;
    }
    if (w == 0u)
    {
        words[word_n] = (WfBakedBit){ .m = 0u, .w = id >> 6 };
        word_n += 1u;
        w = word_n;
    }
    words[w - 1u].m |= UINT64_C(1) << (id & 63u);
    return word_n;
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
        const uint32_t id = pool->macs[e].batch_id;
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
                const uint32_t id = pool->macs[e].batch_id;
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
                        else
                        {
                            if ((first & 0x80000000u) == 0u)
                            {
                                // Its only definition so far was the first one's: from now on that segment says so, too.
                                dm->mac_seg[id] = first | 0x80000000u;
                                wf_dm_share_cold(dm, first - 1u, id, dm->mac_eff[id]);
                            }
                            wf_dm_share_cold(dm, seg, id, e);
                        }
                    }
                }
            }
            dm->word_count += n;
            sg->word_n = pass == 0u ? (uint16_t)n : sg->word_n;
            sg->undef_n = pass == 0u ? 0u : (uint16_t)n;
        }
        sg->word = w0;
    }
    sg->macs_lazy = ok;
}

// The definitions of a segment take effect: its names become macros, and what they expand to waits.
BUSTER_WF_WARM_FE
static void wf_dm_apply_macs_cold(WfEngine* eng, const WfDmSeg* sg)
{
    WfDemand* const dm = eng->dm;
    uint64_t* const restrict imb = eng->is_macro_bits;
    uint64_t* const restrict idb = eng->is_defined_bits;
    uint64_t* const restrict wait = dm->mac_wait;
    const uint64_t* const restrict dbits = eng->pp_plan_dep_bits;
    const WfBakedBit* const restrict words = dm->words + sg->word;
    const uint32_t n = sg->word_n;
    for (uint32_t i = n; i < n + sg->undef_n; i += 1u)
    {
        for (uint64_t m = (imb[words[i].w] | idb[words[i].w]) & words[i].m; m != 0u; m &= m - 1u)
        {
            wf_pp_undef_id(eng, (words[i].w << 6) + (uint32_t)__builtin_ctzll(m));
        }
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
    // A name that is a macro already keeps its definition when this one is the same text.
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
    uint64_t hit = 0u;
    uint32_t top = dm->wait_top;
    const bool has_pdep = eng->pp_plan_dep_used != 0u;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint32_t w = words[i].w;
        const uint64_t add = words[i].m & ~imb[w];
        imb[w] |= add;
        idb[w] |= add;
        wait[w] |= add;
        hit |= has_pdep ? dbits[w] & add : 0u;
        top = w >= top ? w + 1u : top;
    }
    dm->wait_top = top;
    eng->pp_macro_gen += hit != 0u ? 1u : 0u;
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
    uint32_t item;
    bool ok;             // the item may wait for a mention
};

static inline uint32_t wf_dm_group_end(const uint8_t* k, uint32_t p, uint32_t e)
{
    // p is at an opening bracket; returns the place after the one that closes it, or e.
    uint32_t depth = 0u;
    uint32_t r = e;
    for (uint32_t j = p; j < e && r == e; j += 1u)
    {
        const uint8_t t = k[j];
        if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACE || t == WF_TOK_LBRACKET)
        {
            depth += 1u;
        }
        else if (t == WF_TOK_RPAREN || t == WF_TOK_RBRACE || t == WF_TOK_RBRACKET)
        {
            depth -= 1u;
            if (depth == 0u)
            {
                r = j + 1u;
                break;
            }
        }
    }
    return r;
}

BUSTER_WF_COLD
static void wf_dm_declare_cold(WfDmScan* s, uint32_t id, bool weak)
{
    WfDemand* const dm = s->dm;
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS || dm->ref_count >= BUSTER_WF_DM_MAX_REFS)
    {
        s->ok = false;
    }
    else
    {
        const uint32_t item = s->item | (weak ? BUSTER_WF_DM_WEAK : 0u);
        const uint32_t head = dm->head[id];
        // A tag that one item mentions many times needs one entry.
        if (head == 0u || dm->refs[head].item != item)
        {
            dm->refs[dm->ref_count] = (WfDmRef){ .item = item, .next = head };
            dm->head[id] = dm->ref_count;
            dm->ref_count += 1u;
            dm->has[id >> 6] |= UINT64_C(1) << (id & 63u);
        }
    }
}

// An attribute group from p, after its keyword; returns the place after it. An attribute that makes a declaration
// more than a declaration keeps the item from waiting.
BUSTER_WF_COLD
static uint32_t wf_dm_attribute_cold(WfDmScan* s, uint32_t p, uint32_t e)
{
    uint32_t r = p;
    if (p < e && s->k[p] == WF_TOK_LPAREN)
    {
        r = wf_dm_group_end(s->k, p, e);
        for (uint32_t j = p; j < r; j += 1u)
        {
            if (s->k[j] == WF_TOK_IDENT)
            {
                const uint32_t id = s->d[j];
                const uint8_t* const nm = wf_ident_ptr(s->eng, id);
                uint32_t nl = (uint32_t)s->eng->ident_str_len[id];
                const uint8_t* b = nm;
                if (nl > 4u && b[0] == '_' && b[1] == '_' && b[nl - 1u] == '_' && b[nl - 2u] == '_')
                {
                    b += 2;
                    nl -= 4u;
                }
                static const char* const wf_dm_acts[] = {
                    "alias", "ifunc", "constructor", "destructor", "section", "used", "weak", "weakref", "cleanup", "retain", "init_priority", "tls_model",
                };
                for (uint32_t a = 0u; a < sizeof(wf_dm_acts) / sizeof(wf_dm_acts[0]); a += 1u)
                {
                    if (strlen(wf_dm_acts[a]) == nl && memcmp(wf_dm_acts[a], b, nl) == 0)
                    {
                        s->ok = false;
                    }
                }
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
                wf_dm_declare_cold(s, tag, !defines);
            }
            if (defines && t == WF_TOK_KW_ENUM)
            {
                const uint32_t end = wf_dm_group_end(k, q, e);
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
            p = wf_dm_group_end(k, p + 1u, e);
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
                p = wf_dm_group_end(k, p, e);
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
            while (s->ok && name == 0u)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_STAR || t == WF_TOK_LPAREN || t == WF_TOK_KW_CONST || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_RESTRICT)
                {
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
            }
            bool next = false;
            while (s->ok && !done && !next)
            {
                const uint8_t t = p < e ? k[p] : (uint8_t)WF_TOK_EOF;
                if (t == WF_TOK_LBRACE)
                {
                    // Only a static inline function emits nothing when nothing calls it, whatever else declares it.
                    s->ok = body && is_fn && is_inline && is_static;
                    p = wf_dm_group_end(k, p, e);
                    s->ok = s->ok && p == e;
                    done = true;
                }
                else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
                {
                    p = wf_dm_group_end(k, p, e);
                }
                else if (t == WF_TOK_KW_ATTRIBUTE)
                {
                    p = wf_dm_attribute_cold(s, p + 1u, e);
                }
                else if (t == WF_TOK_KW_ASM && p + 1u < e && k[p + 1u] == WF_TOK_LPAREN)
                {
                    p = wf_dm_group_end(k, p + 1u, e);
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
        }
    }
    return s->ok;
}

// The end of the item that starts at i: after its `;`, or after its body's `}`. 0 when it does not end before n.
BUSTER_WF_COLD
static uint32_t wf_dm_item_end_cold(const uint8_t* k, uint32_t i, uint32_t n, bool* out_body)
{
    uint32_t end = 0u;
    bool tag = false;  // after `struct`, `union` or `enum` and its attributes and tag: a brace opens its members
    bool init = false;
    bool stop = false;
    *out_body = false;
    uint32_t j = i;
    while (!stop && j < n)
    {
        const uint8_t t = k[j];
        if (t == WF_TOK_SEMI)
        {
            end = j + 1u;
            stop = true;
        }
        else if (t == WF_TOK_LBRACE)
        {
            const uint32_t g = wf_dm_group_end(k, j, n);
            const bool closed = k[g - 1u] == WF_TOK_RBRACE;
            if (!closed || j == i)
            {
                stop = true;
            }
            else if (!tag && !init)
            {
                *out_body = true;
                end = g;
                stop = true;
            }
            j = g;
            tag = false;
        }
        else if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
        {
            // An attribute group between `struct` and its tag leaves the brace a member list.
            tag = tag && j > i && k[j - 1u] == WF_TOK_KW_ATTRIBUTE;
            j = wf_dm_group_end(k, j, n);
        }
        else if (t == WF_TOK_RPAREN || t == WF_TOK_RBRACKET || t == WF_TOK_RBRACE)
        {
            stop = true;
        }
        else
        {
            if (t == WF_TOK_KW_STRUCT || t == WF_TOK_KW_UNION || t == WF_TOK_KW_ENUM)
            {
                tag = true;
            }
            else if (t == WF_TOK_ASSIGN)
            {
                init = true;
                tag = false;
            }
            else if (t != WF_TOK_KW_ATTRIBUTE && !(t == WF_TOK_IDENT && tag && (k[j - 1u] == WF_TOK_KW_STRUCT || k[j - 1u] == WF_TOK_KW_UNION ||
                                                                                 k[j - 1u] == WF_TOK_KW_ENUM || k[j - 1u] == WF_TOK_RPAREN)))
            {
                tag = false;
            }
            j += 1u;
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
        const uint32_t* const d = pool->tok_data_batch + a;
        const uint32_t n = b - a;
        const uint32_t seg = dm->seg_count;
        const uint32_t item0 = dm->item_count;
        bool lazy = true;
        for (uint32_t j = 0u; j < n; j += 1u)
        {
            lazy = lazy && k[j] < WF_TOK_MACRO_IDENT; // no pragma among the tokens
        }
        uint32_t i = 0u;
        while (lazy && i < n)
        {
            bool body = false;
            const uint32_t e = wf_dm_item_end_cold(k, i, n, &body);
            lazy = e != 0u && dm->item_count < BUSTER_WF_DM_MAX_ITEMS && dm->use_count + (e - i) <= BUSTER_WF_DM_MAX_USES;
            if (lazy && e > i + 1u)
            {
                const uint32_t it = dm->item_count;
                WfDmScan s = { .dm = dm, .k = k, .d = d, .eng = eng, .item = it, .ok = true };
                lazy = wf_dm_item_cold(&s, i, e, body);
                dm->mark += 1u;
                const uint32_t use0 = dm->use_count;
                for (uint32_t j = i; j < e; j += 1u)
                {
                    if (k[j] == WF_TOK_IDENT && dm->in_item[d[j]] != dm->mark)
                    {
                        dm->in_item[d[j]] = dm->mark;
                        dm->uses[dm->use_count] = d[j];
                        dm->use_count += 1u;
                    }
                }
                const uint32_t use_n = dm->use_count - use0;
                lazy = lazy && use_n <= UINT16_MAX;
                dm->items[it] = (WfDmItem){ .tok = a + i, .tok_n = e - i, .use = use0, .use_n = (uint16_t)use_n, .seg = (uint16_t)seg };
                dm->item_count += 1u;
            }
            i = e != 0u ? e : n;
        }
        // The names of a segment that is not lazy stay in the index: their items' segment is never active.
        dm->segs[seg] = (WfDmSeg){ .var = var, .no = no, .item = item0, .item_n = dm->item_count - item0, .lazy = lazy, .has_lit = has_lit, .tok_n = n };
        dm->seg_count += 1u;
        result = seg + 1u;
        wf_dm_index_macs_cold(pool, dm, seg, mac_a, mac_b);
        if (BUSTER_UNLIKELY(eng->pre_trace && n != 0u))
        {
            fprintf(stderr, "demand: variant %u segment %u: %u tokens, %u items, %s", var, no, n, dm->item_count - item0, lazy ? "lazy\n" : "eager at");
            if (!lazy)
            {
                const WfDmItem* const it = dm->item_count > item0 ? &dm->items[dm->item_count - 1u] : NULL;
                const uint32_t from = it != NULL ? it->tok - a : 0u;
                for (uint32_t j = from; j < n && j < from + 12u; j += 1u)
                {
                    if (k[j] == WF_TOK_IDENT || (k[j] >= WF_TOK_KW_FIRST && k[j] <= WF_TOK_KW_LAST))
                    {
                        fprintf(stderr, " %.*s", (int)eng->ident_str_len[d[j]], (const char*)wf_ident_ptr(eng, d[j]));
                    }
                    else
                    {
                        fprintf(stderr, " #%u", k[j]);
                    }
                }
                fprintf(stderr, "\n");
            }
        }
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
        if (BUSTER_UNLIKELY(dm->epoch != eng->batch_ident_epoch))
        {
            wf_dm_reset_cold(dm, eng->batch_ident_epoch);
        }
        const uint32_t var = (uint32_t)(v - eng->hdr_pool->vars);
        uint32_t s = *slot;
        if (BUSTER_UNLIKELY(s == 0u || s > dm->seg_count || dm->segs[s - 1u].var != var || dm->segs[s - 1u].no != seg_no))
        {
            s = wf_dm_index_seg_cold(eng, dm, var, seg_no, a, b, mac_a, mac_b, v->i64_count != 0u || v->has_float != 0u);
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
    const bool result = sg->lazy && !dm->filled && sg->unit != dm->unit && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail &&
                        dm->act_count < BUSTER_WF_DM_MAX_ACTS && dm->unit_items + sg->item_n <= BUSTER_WF_DM_UNIT_ITEMS && wf_dm_at_file_scope(eng, dm, fill);
    if (result)
    {
        sg->unit = dm->unit;
        sg->act = dm->act_count;
        dm->acts[dm->act_count] = (WfDmAct){ .seg = (uint32_t)(sg - dm->segs), .pos = fill, .first = dm->unit_items, .i64_base = i64_base, .f64_base = f64_base };
        dm->act_count += 1u;
        dm->unit_items += sg->item_n;
        dm->stat_lazy += 1u;
    }
    else
    {
        dm->stat_eager += 1u;
    }
    return result;
}

// The place of an item in the unit's order, or UINT32_MAX when its segment is not active.
static inline uint32_t wf_dm_order(const WfDemand* dm, uint32_t item)
{
    const WfDmItem* const it = &dm->items[item];
    const WfDmSeg* const sg = &dm->segs[it->seg];
    return sg->unit == dm->unit ? dm->acts[sg->act].first + (item - sg->item) : UINT32_MAX;
}

static inline void wf_dm_take(WfDemand* dm, uint32_t item, uint32_t order)
{
    const uint64_t bit = UINT64_C(1) << (order & 63u);
    if ((dm->need[order >> 6] & bit) == 0u)
    {
        dm->need[order >> 6] |= bit;
        dm->work[dm->work_n] = item;
        dm->work_n += 1u;
    }
}

// The unit mentions id: the active items that declare it are taken.
BUSTER_WF_WARM_FE
static void wf_dm_follow_cold(WfDemand* dm, uint32_t id)
{
    dm->seen[id] = dm->unit;
    uint32_t first = UINT32_MAX;
    uint32_t first_item = 0u;
    for (uint32_t r = dm->head[id]; r != 0u; r = dm->refs[r].next)
    {
        const uint32_t item = dm->refs[r].item & ~BUSTER_WF_DM_WEAK;
        const uint32_t order = wf_dm_order(dm, item);
        if (order != UINT32_MAX)
        {
            if ((dm->refs[r].item & BUSTER_WF_DM_WEAK) == 0u)
            {
                wf_dm_take(dm, item, order);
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
        wf_dm_take(dm, first_item, first);
    }
}

static inline void wf_dm_mention(WfDemand* dm, uint32_t id)
{
    if (((dm->has[id >> 6] >> (id & 63u)) & 1u) != 0u && dm->seen[id] != dm->unit)
    {
        wf_dm_follow_cold(dm, id);
    }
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
            const uint32_t dst = eng->i64_count++;
            eng->i64_pool[dst] = lit.val;
            eng->i64_type[dst] = lit.ty;
            eng->i64_is_ll[dst] = lit.is_ll;
            eng->i64_src[dst] = 0u;
        }
        for (uint32_t i = 0u; i < v->f64_count; i += 1u)
        {
            const WfHdrF64Lit flt = pool->f64s[v->f64_start + i];
            const uint32_t dst = eng->f64_count++;
            eng->f64_pool[dst] = flt.bits;
            eng->f64_kind[dst] = flt.kind;
            eng->f64_ld_hi[dst] = flt.ld_hi;
            eng->f64_src[dst] = 0u;
        }
    }
}

// Puts the header declarations that the tile's tokens [0, end) name, and what those name, into the tile. Returns how
// many tokens that adds; the tokens after end are the caller's to move.
BUSTER_WF_WARM_FE
static uint32_t wf_dm_fill_cold(WfEngine* eng, uint32_t end)
{
    WfDemand* const dm = eng->dm;
    WfTile* const tile = eng->tile;
    uint8_t* const tk = tile->kind;
    uint32_t* const td = tile->data;
    uint32_t added = 0u;
    dm->filled = true;
    dm->work_n = 0u;
    const __m512i v_id = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i v_mac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    for (uint32_t i = 0u; i < end; i += 64u)
    {
        const uint32_t r = end - i;
        const __mmask64 in = r >= 64u ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << r) - 1u);
        const __m512i v = _mm512_loadu_si512((const void*)(tk + i));
        uint64_t m = (uint64_t)((_mm512_cmpeq_epi8_mask(v, v_id) | _mm512_cmpeq_epi8_mask(v, v_mac)) & in);
        while (m != 0u)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(m);
            m &= m - 1u;
            wf_dm_mention(dm, td[i + b]);
        }
    }
    for (uint32_t w = 0u; w < dm->work_n; w += 1u)
    {
        const WfDmItem* const it = &dm->items[dm->work[w]];
        const uint32_t* const u = dm->uses + it->use;
        for (uint32_t j = 0u; j < it->use_n; j += 1u)
        {
            wf_dm_mention(dm, u[j]);
        }
        added += it->tok_n;
    }
    if (dm->work_n != 0u)
    {
        if (end + added + 1024u > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "demanded header declarations exceed tile capacity");
        }
        else
        {
            const WfHdrReplayPool* const pool = eng->hdr_pool;
            uint32_t src_end = end;
            uint32_t dst = end + added;
            uint32_t left = dm->work_n;
            for (uint32_t ai = dm->act_count; ai > 0u && left != 0u;)
            {
                ai -= 1u;
                WfDmAct* const act = &dm->acts[ai];
                const WfDmSeg* const sg = &dm->segs[act->seg];
                bool moved = false;
                for (uint32_t o = act->first + sg->item_n; o > act->first;)
                {
                    // The highest needed item below o, a word of the set at a time.
                    const uint32_t top = o - 1u;
                    const uint64_t below = dm->need[top >> 6] & (~UINT64_C(0) >> (63u - (top & 63u)));
                    if (below == 0u)
                    {
                        o = top & ~63u;
                    }
                    else
                    {
                        const uint32_t at = (top & ~63u) + 63u - (uint32_t)__builtin_clzll(below);
                        o = at;
                        if (at >= act->first)
                        {
                            if (!moved)
                            {
                                const uint32_t n = src_end - act->pos;
                                dst -= n;
                                if (n != 0u && dst != act->pos)
                                {
                                    memmove(tk + dst, tk + act->pos, n);
                                    memmove(td + dst, td + act->pos, (size_t)n * sizeof(uint32_t));
                                }
                                src_end = act->pos;
                                moved = true;
                            }
                            const WfDmItem* const it = &dm->items[sg->item + (at - act->first)];
                            const uint32_t n = it->tok_n;
                            dst -= n;
                            act->added += n;
                            memcpy(tk + dst, pool->tok_kind + it->tok, n);
                            memcpy(td + dst, pool->tok_data_batch + it->tok, (size_t)n * sizeof(uint32_t));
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
                            dm->need[at >> 6] &= ~(UINT64_C(1) << (at & 63u));
                            left -= 1u;
                        }
                    }
                }
            }
            dm->stat_taken += dm->work_n;
        }
    }
    return added;
}

// The lowering took the tile's first consumed tokens and the unit goes on: where the active segments stand now.
BUSTER_WF_COLD
static void wf_dm_consumed_cold(WfEngine* eng, uint32_t consumed)
{
    WfDemand* const dm = eng->dm;
    uint32_t shift = 0u;
    for (uint32_t i = 0u; i < dm->act_count; i += 1u)
    {
        WfDmAct* const act = &dm->acts[i];
        shift += act->added;
        act->added = 0u;
        const uint32_t pos = act->pos + shift;
        act->pos = pos > consumed ? pos - consumed : 0u;
    }
}
