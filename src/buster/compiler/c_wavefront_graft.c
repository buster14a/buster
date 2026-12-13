// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft: the recorder behind incremental recompilation over the Wavefront engine (docs/commands/graft.md).
//
// A recorded compile leaves, for every top-level item, what a later compile needs to decide that the item's
// output can be kept, and to recompile one function body alone when it cannot:
//   - the raw byte range of each function body (the offsets of its braces, which the lexer stores in the token data);
//   - the item's tokens after preprocessing, as text (a function's signature only), the names it declares and uses;
//   - what it added to the object (symbols, bytes of each section, relocations);
//   - every directive that ran, on a clock that orders it against the bodies, and every use of __LINE__ and its kin.
// Nothing here changes what the engine emits.
#ifndef BUSTER_C_WAVEFRONT_GRAFT_C
#define BUSTER_C_WAVEFRONT_GRAFT_C

#define WFG_ITEM_DECL 0u
#define WFG_ITEM_FUNC 1u
#define WFG_ITEM_INLINE 2u
#define WFG_ITEM_OPAQUE 3u

#define WFG_F_LINE 0x0001u      // __LINE__ was expanded in the item's byte range
#define WFG_F_COUNTER 0x0002u   // __COUNTER__
#define WFG_F_TIME 0x0004u      // __DATE__ or __TIME__
#define WFG_F_LEAKY 0x0010u     // lowering the body changed a file-scope binding, tag or type note
#define WFG_F_IRREGULAR 0x0020u // the body's braces are not raw tokens of one file read once
#define WFG_F_KNR 0x0040u       // K&R parameter declarations between `)` and `{`
#define WFG_F_RAW 0x0080u       // holds a token that cannot be printed back
#define WFG_F_DIRECTIVE 0x0100u // a directive other than a conditional, a define or an undef ran inside the body
#define WFG_F_DIR_DEFINE 0x0200u // the body's text holds #define or #undef lines
#define WFG_F_EXTERN 0x0400u    // the body holds `extern`
#define WFG_F_NOENV 0x0800u     // the item cannot stand in an environment (opaque, K&R, raw tokens)
#define WFG_F_UNKNOWN_DYN 0x1000u
#define WFG_F_SHADOW 0x2000u    // the body binds a name that file scope also binds: the engine's type notes are not scoped
#define WFG_F_UNDECLARED 0x4000u // the body may use a name nothing declares: what the engine makes of it depends on other bodies

#define WFG_DYN_UNKNOWN_ROUNDS 2u

typedef struct WfgBuf WfgBuf;
struct WfgBuf
{
    uint8_t* p;
    uint64_t used;
    uint64_t cap;
};

typedef struct WfgRecItem WfgRecItem;
struct WfgRecItem
{
    uint32_t kind;
    uint32_t flags;
    uint32_t name_id;
    uint32_t fn_sym;
    uint32_t lbrace_off;
    uint32_t rbrace_off;
    uint32_t end_off;
    uint32_t pack;
    uint32_t env_off;
    uint32_t env_len;
    uint32_t use_off;
    uint32_t use_n;
    uint32_t def_off;
    uint32_t def_n;
    uint32_t sym0;
    uint32_t sym1;
    uint32_t rod0;
    uint32_t rod1;
    uint32_t dat0;
    uint32_t dat1;
    uint32_t bss0;
    uint32_t bss1;
    uint32_t tda0;
    uint32_t tda1;
    uint32_t tbs0;
    uint32_t tbs1;
    uint32_t drel0;
    uint32_t drel1;
    uint32_t emit_seq;
    uint32_t round;
    uint32_t body_use_off;
    uint32_t body_use_n;
};

typedef struct WfgRecSeg WfgRecSeg;
struct WfgRecSeg
{
    uint32_t arena_start;
    uint32_t arena_end;
    uint64_t clock_base;
    uint32_t depth;
    uint32_t pad;
};

typedef struct WfgRecDir WfgRecDir;
struct WfgRecDir
{
    uint64_t clock;
    uint32_t off;
    uint32_t seg;
};

typedef struct WfgRecDyn WfgRecDyn;
struct WfgRecDyn
{
    uint32_t off;
    uint32_t kind;
};

typedef struct WfgSnap WfgSnap;
struct WfgSnap
{
    uint64_t bind;
    uint32_t id;
    uint32_t tok;
    uint32_t tag;
    uint32_t extra;
};

// A body that left something behind at file scope: a tag, a binding, or the engine's unscoped type note of a name
// that file scope also binds. Whoever names it afterwards compiles differently for it.
typedef struct WfgRecLeak WfgRecLeak;
struct WfgRecLeak
{
    uint32_t item;
    uint32_t name_id;
};

typedef struct WfGraft WfGraft;
struct WfGraft
{
    WfgRecItem* items;
    uint32_t item_count;
    uint32_t item_cap;
    WfgRecItem cur;
    bool open;
    bool cur_body_known;
    uint32_t cur_p0;
    uint32_t cur_body_start;
    uint32_t cur_body_end;
    WfgSnap* snap;
    uint32_t snap_n;
    uint32_t snap_cap;
    uint32_t* seen;
    uint32_t seen_epoch;
    uint32_t* local_bound; // per identifier: the epoch of the body that last bound it locally
    uint32_t local_epoch;
    uint32_t escape_count; // branches whose target lies outside their own function
    uint32_t depth_faults; // items that did not start at brace and parenthesis depth zero, or ended with locals bound
    WfgBuf env;
    WfgBuf ids;
    WfgRecSeg* segs;
    uint32_t seg_count;
    uint32_t seg_cap;
    WfgRecDir* dirs;
    uint32_t dir_count;
    uint32_t dir_cap;
    WfgRecDyn* dyns;
    uint32_t dyn_count;
    uint32_t dyn_cap;
    uint32_t dyn_unknown;
    uint32_t dyn_unknown_rounds;
    uint32_t* sym_ident;
    WfgRecLeak* leaks;
    uint32_t leak_count;
    uint32_t leak_cap;
    uint32_t round;
    uint32_t emit_seq;
    uint32_t deferred_item;
    uint32_t tail_sym0;
    uint8_t kw_first_id[256];
    bool want_body_uses;
    bool failed;
    const char* fail_reason;
};

static const char* const wfg_punct_text[64] = {
    [WF_TOK_LPAREN] = "(",       [WF_TOK_RPAREN] = ")",      [WF_TOK_LBRACE] = "{",      [WF_TOK_RBRACE] = "}",
    [WF_TOK_LBRACKET] = "[",     [WF_TOK_RBRACKET] = "]",    [WF_TOK_SEMI] = ";",        [WF_TOK_COMMA] = ",",
    [WF_TOK_COLON] = ":",        [WF_TOK_QUESTION] = "?",    [WF_TOK_DOT] = ".",         [WF_TOK_ARROW] = "->",
    [WF_TOK_BITNOT] = "~",       [WF_TOK_ASSIGN] = "=",      [WF_TOK_ADD_ASSIGN] = "+=", [WF_TOK_SUB_ASSIGN] = "-=",
    [WF_TOK_MUL_ASSIGN] = "*=",  [WF_TOK_DIV_ASSIGN] = "/=", [WF_TOK_MOD_ASSIGN] = "%=", [WF_TOK_AND_ASSIGN] = "&=",
    [WF_TOK_OR_ASSIGN] = "|=",   [WF_TOK_XOR_ASSIGN] = "^=", [WF_TOK_SHL_ASSIGN] = "<<=", [WF_TOK_SHR_ASSIGN] = ">>=",
    [WF_TOK_LOR] = "||",         [WF_TOK_LAND] = "&&",       [WF_TOK_BITOR] = "|",       [WF_TOK_BITXOR] = "^",
    [WF_TOK_AMP] = "&",          [WF_TOK_EQ] = "==",         [WF_TOK_NE] = "!=",         [WF_TOK_LT] = "<",
    [WF_TOK_LE] = "<=",          [WF_TOK_GT] = ">",          [WF_TOK_GE] = ">=",         [WF_TOK_SHL] = "<<",
    [WF_TOK_SHR] = ">>",         [WF_TOK_PLUS] = "+",        [WF_TOK_MINUS] = "-",       [WF_TOK_STAR] = "*",
    [WF_TOK_SLASH] = "/",        [WF_TOK_PERCENT] = "%",     [WF_TOK_LNOT] = "!",        [WF_TOK_DEC] = "--",
    [WF_TOK_INC] = "++",
};

BUSTER_WF_COLD
static void wfg_fail(WfGraft* g, const char* reason)
{
    if (!g->failed)
    {
        g->failed = true;
        g->fail_reason = reason;
    }
}

BUSTER_WF_COLD
static void* wfg_reserve(uint64_t bytes)
{
    void* const p = mmap(NULL, (size_t)bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

static inline uint8_t* wfg_buf_room(WfGraft* g, WfgBuf* b, uint64_t need)
{
    uint8_t* r = NULL;
    if (__builtin_expect(b->used + need <= b->cap, 1))
    {
        r = b->p + b->used;
    }
    else
    {
        wfg_fail(g, "graft recorder buffer exhausted");
    }
    return r;
}

static inline void wfg_buf_put(WfGraft* g, WfgBuf* b, const void* src, uint64_t n)
{
    uint8_t* const d = wfg_buf_room(g, b, n);
    if (d != NULL)
    {
        memcpy(d, src, (size_t)n);
        b->used += n;
    }
}

BUSTER_WF_COLD
static WfGraft* wfg_recorder_create(WfEngine* eng)
{
    WfGraft* const g = (WfGraft*)wfg_reserve(sizeof(WfGraft));
    if (g != NULL)
    {
        g->item_cap = 1u << 20;
        g->items = (WfgRecItem*)wfg_reserve((uint64_t)g->item_cap * sizeof(WfgRecItem));
        g->snap_cap = BUSTER_WF_TILE_MAX;
        g->snap = (WfgSnap*)wfg_reserve((uint64_t)g->snap_cap * sizeof(WfgSnap));
        g->seen = (uint32_t*)wfg_reserve((uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t));
        g->local_bound = (uint32_t*)wfg_reserve((uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t));
        g->local_epoch = 1u;
        g->env.cap = UINT64_C(1) << 30;
        g->env.p = (uint8_t*)wfg_reserve(g->env.cap);
        g->ids.cap = UINT64_C(1) << 29;
        g->ids.p = (uint8_t*)wfg_reserve(g->ids.cap);
        g->seg_cap = 1u << 18;
        g->segs = (WfgRecSeg*)wfg_reserve((uint64_t)g->seg_cap * sizeof(WfgRecSeg));
        g->dir_cap = 1u << 21;
        g->dirs = (WfgRecDir*)wfg_reserve((uint64_t)g->dir_cap * sizeof(WfgRecDir));
        g->dyn_cap = 1u << 21;
        g->dyns = (WfgRecDyn*)wfg_reserve((uint64_t)g->dyn_cap * sizeof(WfgRecDyn));
        g->sym_ident = (uint32_t*)wfg_reserve((uint64_t)BUSTER_WF_MAX_SYMS * sizeof(uint32_t));
        g->leak_cap = 1u << 20;
        g->leaks = (WfgRecLeak*)wfg_reserve((uint64_t)g->leak_cap * sizeof(WfgRecLeak));
        g->deferred_item = UINT32_MAX;
        if (g->local_bound == NULL || g->leaks == NULL || g->items == NULL || g->snap == NULL || g->seen == NULL || g->env.p == NULL || g->ids.p == NULL ||
            g->segs == NULL || g->dirs == NULL || g->dyns == NULL || g->sym_ident == NULL)
        {
            wfg_fail(g, "graft recorder reserve failed");
        }
        for (uint32_t id = 1u; id <= BUSTER_WF_KW_COUNT; id += 1u)
        {
            const uint8_t k = wf_kw_tok_kind[id];
            if (g->kw_first_id[k] == 0u) g->kw_first_id[k] = (uint8_t)id;
        }
        eng->graft = g;
    }
    return g;
}

// Call once the main file is loaded and before the compile: opens the clock's first segment.
BUSTER_WF_COLD
static void wfg_recorder_begin(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    if (g != NULL && g->seg_count == 0u)
    {
        g->segs[0] = (WfgRecSeg){
            .arena_start = eng->inc_stack[0].src_start,
            .arena_end = UINT32_MAX,
            .clock_base = 0u,
            .depth = 0u,
        };
        g->seg_count = 1u;
    }
}

BUSTER_WF_COLD
static void wfg_segment_cold(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    if (g->seg_count == 0u) wfg_recorder_begin(eng);
    if (g->seg_count < g->seg_cap)
    {
        const uint32_t d = eng->inc_depth;
        WfgRecSeg* const prev = &g->segs[g->seg_count - 1u];
        uint32_t prev_end = prev->arena_start;
        if (d > prev->depth)
        {
            prev_end = eng->inc_stack[d - 1u].saved_pos;
        }
        else if (d + 1u < BUSTER_WF_MAX_INC_DEPTH)
        {
            prev_end = eng->inc_stack[d + 1u].src_end;
        }
        if (prev_end < prev->arena_start) prev_end = prev->arena_start;
        prev->arena_end = prev_end;
        g->segs[g->seg_count++] = (WfgRecSeg){
            .arena_start = eng->inc_stack[d].saved_pos,
            .arena_end = UINT32_MAX,
            .clock_base = prev->clock_base + (uint64_t)(prev_end - prev->arena_start),
            .depth = d,
        };
    }
    else
    {
        wfg_fail(g, "graft segment table exhausted");
    }
}

BUSTER_WF_COLD
static void wfg_directive_cold(WfEngine* eng, uint64_t pos)
{
    WfGraft* const g = eng->graft;
    if (g->seg_count == 0u) wfg_recorder_begin(eng);
    const WfgRecSeg* const s = &g->segs[g->seg_count - 1u];
    const uint32_t off = (uint32_t)pos;
    const bool repeat = g->dir_count != 0u && g->dirs[g->dir_count - 1u].off == off && g->dirs[g->dir_count - 1u].seg == g->seg_count - 1u;
    if (!repeat)
    {
        if (g->dir_count < g->dir_cap)
        {
            g->dirs[g->dir_count++] = (WfgRecDir){
                .clock = s->clock_base + (uint64_t)(off >= s->arena_start ? off - s->arena_start : 0u),
                .off = off,
                .seg = g->seg_count - 1u,
            };
        }
        else
        {
            wfg_fail(g, "graft directive log exhausted");
        }
    }
}

BUSTER_WF_COLD
static void wfg_dynamic_cold(WfEngine* eng, uint32_t dyn_kind, uint32_t src_off)
{
    WfGraft* const g = eng->graft;
    if (src_off == 0u)
    {
        g->dyn_unknown += 1u;
        g->dyn_unknown_rounds = WFG_DYN_UNKNOWN_ROUNDS;
    }
    else if (g->dyn_count < g->dyn_cap)
    {
        g->dyns[g->dyn_count++] = (WfgRecDyn){ .off = src_off, .kind = dyn_kind };
    }
    else
    {
        wfg_fail(g, "graft dynamic log exhausted");
    }
}

BUSTER_WF_COLD
static void wfg_sym_ident_cold(WfEngine* eng, uint32_t id, uint32_t sym_idx)
{
    WfGraft* const g = eng->graft;
    if (sym_idx < BUSTER_WF_MAX_SYMS && g->sym_ident[sym_idx] == 0u) g->sym_ident[sym_idx] = id;
}

static inline void wfg_leak_push(WfGraft* g, uint32_t item, uint32_t name_id)
{
    if (g->leak_count < g->leak_cap) g->leaks[g->leak_count++] = (WfgRecLeak){ .item = item, .name_id = name_id };
    else wfg_fail(g, "graft leak log exhausted");
}

// Does the body in tile tokens [b0, b1] use, as a value, a name that nothing binds: not file scope, and not the
// body itself? The engine compiles such a use without complaint, and what it emits depends on what other bodies
// left behind for that name, which a body compiled alone does not see. Member names, tags, labels and calls are
// not such uses; a local record's field names are counted here although they are harmless.
BUSTER_WF_COLD
static bool wfg_body_uses_undeclared(WfEngine* eng, uint32_t b0, uint32_t b1)
{
    const WfGraft* const g = eng->graft;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    bool found = false;
    uint32_t i = b0 + 1u;
    while (i < b1 && !found)
    {
        const uint8_t k = kinds[i];
        if ((k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_BUILTIN_OFFSETOF || k == WF_TOK_KW_ASM) && kinds[i + 1u] == WF_TOK_LPAREN)
        {
            uint32_t depth = 0u;
            i += 1u;
            do
            {
                if (kinds[i] == WF_TOK_LPAREN) depth += 1u;
                else if (kinds[i] == WF_TOK_RPAREN) depth -= 1u;
                i += 1u;
            } while (i < b1 && depth != 0u);
            continue;
        }
        const uint32_t id = datas[i];
        if (k == WF_TOK_IDENT && id != 0u && id < BUSTER_WF_MAX_IDENTS && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_NONE &&
            g->local_bound[id] != g->local_epoch)
        {
            const uint8_t prev = kinds[i - 1u];
            const uint8_t next = kinds[i + 1u];
            const uint8_t prev2 = i >= b0 + 2u ? kinds[i - 2u] : (uint8_t)WF_TOK_LBRACE;
            const bool member_or_tag = prev == WF_TOK_DOT || prev == WF_TOK_ARROW || prev == WF_TOK_KW_STRUCT || prev == WF_TOK_KW_UNION ||
                                       prev == WF_TOK_KW_ENUM || prev == WF_TOK_KW_GOTO;
            const bool call = next == WF_TOK_LPAREN;
            const bool label = next == WF_TOK_COLON && (prev == WF_TOK_SEMI || prev == WF_TOK_LBRACE || prev == WF_TOK_RBRACE || prev == WF_TOK_COLON);
            const bool label_address = prev == WF_TOK_LAND && prev2 != WF_TOK_IDENT && prev2 != WF_TOK_INT && prev2 != WF_TOK_INT64 &&
                                       prev2 != WF_TOK_RPAREN && prev2 != WF_TOK_RBRACKET && prev2 != WF_TOK_STR && prev2 != WF_TOK_CHAR &&
                                       prev2 != WF_TOK_FLOAT;
            const uint8_t* const sp = eng->str_pool + eng->ident_str_off[id];
            const uint32_t sl = eng->ident_str_len[id];
            const bool builtin = (sl == 8u && memcmp(sp, "__func__", 8u) == 0) || (sl == 12u && memcmp(sp, "__FUNCTION__", 12u) == 0) ||
                                 (sl == 19u && memcmp(sp, "__PRETTY_FUNCTION__", 19u) == 0);
            if (!member_or_tag && !call && !label && !label_address && !builtin)
            {
                found = true;
                if (getenv("WFG_DEBUG") != NULL) fprintf(stderr, "wfg: undeclared use of %.*s (prev kind %u next kind %u)\n", (int)sl, (const char*)sp, prev, next);
            }
        }
        i += 1u;
    }
    return found;
}

BUSTER_WF_COLD
static void wfg_bind_local_cold(WfEngine* eng, uint32_t ident_id, uint64_t prev_bind)
{
    WfGraft* const g = eng->graft;
    if (ident_id < BUSTER_WF_MAX_IDENTS) g->local_bound[ident_id] = g->local_epoch;
    if (wf_bind_sym_kind(prev_bind) < 3u) return;
    if (g->deferred_item != UINT32_MAX)
    {
        g->items[g->deferred_item].flags |= WFG_F_SHADOW;
        wfg_leak_push(g, g->deferred_item, ident_id);
    }
    else if (g->open && g->cur_body_known)
    {
        g->cur.flags |= WFG_F_SHADOW;
        wfg_leak_push(g, g->item_count, ident_id);
    }
}

// Every branch of a well-formed function lands inside the function, past its first instruction, so its bytes can
// be moved. A body the parser could not make sense of can leave a branch on a label that was never placed: it
// lands wherever that slot last pointed, which is at or before the start of the batch being flushed (label
// numbers restart with each batch), and then nothing about the function's bytes can be kept or moved.
BUSTER_WF_COLD
static void wfg_patches_cold(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    const uint32_t* const labels = eng->label_off;
    const uint32_t nf = eng->fn_fixup_count;
    uint32_t fi = 0u;
    for (uint32_t i = 0u; i < eng->patch_count; i += 1u)
    {
        const uint32_t off = eng->patches[i].text_off;
        const uint32_t target = labels[eng->patches[i].label_id];
        while (fi < nf && labels[eng->fn_fixups[fi].end_lbl] <= off) fi += 1u;
        if (fi >= nf || target <= labels[eng->fn_fixups[fi].start_lbl] || target > labels[eng->fn_fixups[fi].end_lbl] ||
            off < labels[eng->fn_fixups[fi].start_lbl])
        {
            g->escape_count += 1u;
        }
    }
}

BUSTER_WF_COLD
static void wfg_round_cold(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    g->round += 1u;
    if (g->dyn_unknown_rounds != 0u) g->dyn_unknown_rounds -= 1u;
}

static int64_t wfg_time_now(void)
{
    int64_t now = (int64_t)time(NULL);
    const char* const e = getenv("SOURCE_DATE_EPOCH");
    if (e != NULL && e[0] != '\0')
    {
        char* endp = NULL;
        const long long v = strtoll(e, &endp, 10);
        if (endp != e) now = (int64_t)v;
    }
    return now;
}

// --- Printing an item's tokens back as text -------------------------------------------------------------------

static inline void wfg_env_text(WfGraft* g, const char* s, uint32_t n)
{
    wfg_buf_put(g, &g->env, s, n);
}

BUSTER_WF_COLD
static uint32_t wfg_print_tokens(WfEngine* eng, uint32_t p0, uint32_t p1)
{
    WfGraft* const g = eng->graft;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const lens = tile->tok_len;
    const uint32_t* const datas = tile->data;
    uint32_t flags = 0u;
    char num[64];
    for (uint32_t i = p0; i < p1; i += 1u)
    {
        const uint8_t k = kinds[i];
        const uint32_t d = datas[i];
        if (k == WF_TOK_IDENT)
        {
            if (d != 0u && d <= eng->ident_count)
            {
                wfg_env_text(g, (const char*)(eng->str_pool + eng->ident_str_off[d]), eng->ident_str_len[d]);
            }
            else
            {
                flags |= WFG_F_RAW;
            }
        }
        else if (k >= WF_TOK_LPAREN && k <= WF_TOK_INC && wfg_punct_text[k] != NULL)
        {
            wfg_env_text(g, wfg_punct_text[k], (uint32_t)strlen(wfg_punct_text[k]));
        }
        else if (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST)
        {
            uint32_t id = d;
            if (id == 0u || id > BUSTER_WF_KW_COUNT || wf_kw_tok_kind[id] != k) id = g->kw_first_id[k];
            if (id != 0u)
            {
                wfg_env_text(g, (const char*)(eng->str_pool + eng->ident_str_off[id]), eng->ident_str_len[id]);
            }
            else
            {
                flags |= WFG_F_RAW;
            }
        }
        else if (k == WF_TOK_INT)
        {
            const int n = snprintf(num, sizeof(num), "%u", d);
            wfg_env_text(g, num, (uint32_t)n);
        }
        else if (k == WF_TOK_INT64)
        {
            if (d < eng->i64_count)
            {
                const uint32_t ty = eng->i64_type[d];
                const bool is_u = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                const bool is_64 = (ty & BUSTER_WF_TY_SIZE_MASK) == 3u;
                const char* const suffix = is_64 ? (eng->i64_is_ll[d] != 0u ? (is_u ? "ULL" : "LL") : (is_u ? "UL" : "L")) : (is_u ? "U" : "");
                const int n = snprintf(num, sizeof(num), "%llu%s", (unsigned long long)eng->i64_pool[d], suffix);
                wfg_env_text(g, num, (uint32_t)n);
            }
            else
            {
                flags |= WFG_F_RAW;
            }
        }
        else if (k == WF_TOK_FLOAT)
        {
            if (d < eng->f64_count)
            {
                int n = 0;
                if (eng->f64_is_f32[d] != 0u)
                {
                    const uint32_t fb = (uint32_t)eng->f64_pool[d];
                    float fv = 0.0f;
                    memcpy(&fv, &fb, 4u);
                    n = snprintf(num, sizeof(num), "%.9e", (double)fv);
                    if (n > 0 && n < 60) { num[n++] = 'f'; num[n] = '\0'; }
                }
                else
                {
                    double dv = 0.0;
                    memcpy(&dv, &eng->f64_pool[d], 8u);
                    n = snprintf(num, sizeof(num), "%.17e", dv);
                }
                if (n > 0 && num[0] != '-' && num[0] != 'i' && num[0] != 'n')
                {
                    wfg_env_text(g, num, (uint32_t)n);
                }
                else
                {
                    flags |= WFG_F_RAW;
                }
            }
            else
            {
                flags |= WFG_F_RAW;
            }
        }
        else if (k == WF_TOK_STR)
        {
            const uint32_t tlen = lens[i];
            const uint64_t cap = eng->src_arena_cap;
            const uint32_t raw_len = tlen < 255u ? tlen : (uint32_t)(wf_scan_string(eng->src, d, cap) - d);
            if (raw_len >= 2u && eng->src[d] == '"')
            {
                wfg_env_text(g, (const char*)(eng->src + d), raw_len);
            }
            else
            {
                flags |= WFG_F_RAW;
            }
        }
        else if (k == WF_TOK_CHAR)
        {
            const int n = snprintf(num, sizeof(num), "'\\x%02x'", d & 0xffu);
            if (d > 0xffu) flags |= WFG_F_RAW;
            wfg_env_text(g, num, (uint32_t)n);
        }
        else if (k == WF_TOK_OTHER)
        {
            continue;
        }
        else
        {
            flags |= WFG_F_RAW;
        }
        wfg_env_text(g, " ", 1u);
    }
    return flags;
}

// --- Names an item uses and declares ---------------------------------------------------------------------------

static inline void wfg_ids_push(WfGraft* g, uint32_t id)
{
    wfg_buf_put(g, &g->ids, &id, sizeof(id));
}

BUSTER_WF_COLD
static void wfg_collect_uses(WfEngine* eng, uint32_t p0, uint32_t p1, uint32_t* out_off, uint32_t* out_n)
{
    WfGraft* const g = eng->graft;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t epoch = ++g->seen_epoch;
    const uint64_t start = g->ids.used;
    for (uint32_t i = p0; i < p1; i += 1u)
    {
        const uint32_t id = datas[i];
        if (kinds[i] == WF_TOK_IDENT && id != 0u && id < BUSTER_WF_MAX_IDENTS && g->seen[id] != epoch)
        {
            g->seen[id] = epoch;
            wfg_ids_push(g, id);
        }
    }
    *out_off = (uint32_t)(start / sizeof(uint32_t));
    *out_n = (uint32_t)((g->ids.used - start) / sizeof(uint32_t));
}

static inline bool wfg_tok_ends_declarator(uint8_t k)
{
    return k == WF_TOK_SEMI || k == WF_TOK_COMMA || k == WF_TOK_ASSIGN || k == WF_TOK_LBRACKET || k == WF_TOK_LPAREN ||
           k == WF_TOK_RPAREN || k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ASM || k == WF_TOK_COLON || k == WF_TOK_LBRACE ||
           k == WF_TOK_EOF;
}

static inline bool wfg_tok_skips_group(uint8_t k)
{
    return k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ASM || k == WF_TOK_KW_TYPEOF || k == WF_TOK_KW_ALIGNAS ||
           k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF || k == WF_TOK_KW_BUILTIN_OFFSETOF || k == WF_TOK_KW_STATIC_ASSERT;
}

// The names an item declares, by its tokens: declarator names outside parameter lists, brackets, initializers and
// record bodies; tags followed by `{` or `;`; enumerators. Generous on purpose: an extra name only widens a closure.
BUSTER_WF_COLD
static void wfg_collect_defs_by_tokens(WfEngine* eng, uint32_t p0, uint32_t p1, uint32_t epoch)
{
    WfGraft* const g = eng->graft;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint8_t brace_kind[64];
    uint32_t brace_depth = 0u;
    uint8_t pending_brace = 0u; // 1 record, 2 enum: the kind the next `{` opens
    uint32_t i = p0;
    bool in_init = false;
    while (i < p1)
    {
        const uint8_t k = kinds[i];
        const uint8_t next = i + 1u < p1 ? kinds[i + 1u] : (uint8_t)WF_TOK_EOF;
        const uint8_t top = brace_depth != 0u ? brace_kind[brace_depth < 64u ? brace_depth - 1u : 63u] : 0u;
        if (k == WF_TOK_LBRACE)
        {
            if (brace_depth < 64u) brace_kind[brace_depth] = pending_brace != 0u ? pending_brace : 3u;
            brace_depth += 1u;
            pending_brace = 0u;
        }
        else if (k == WF_TOK_RBRACE)
        {
            if (brace_depth != 0u) brace_depth -= 1u;
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION || k == WF_TOK_KW_ENUM)
        {
            const uint8_t opens = k == WF_TOK_KW_ENUM ? 2u : 1u;
            uint32_t j = i + 1u;
            while (j < p1 && kinds[j] == WF_TOK_KW_ATTRIBUTE)
            {
                j += 1u;
                if (j < p1 && kinds[j] == WF_TOK_LPAREN)
                {
                    uint32_t depth = 0u;
                    do
                    {
                        if (kinds[j] == WF_TOK_LPAREN) depth += 1u;
                        else if (kinds[j] == WF_TOK_RPAREN) depth -= 1u;
                        j += 1u;
                    } while (j < p1 && depth != 0u);
                }
            }
            if (j < p1 && kinds[j] == WF_TOK_IDENT)
            {
                const uint8_t after = j + 1u < p1 ? kinds[j + 1u] : (uint8_t)WF_TOK_EOF;
                if (after == WF_TOK_LBRACE || after == WF_TOK_SEMI || after == WF_TOK_COLON)
                {
                    const uint32_t id = datas[j];
                    if (id != 0u && id < BUSTER_WF_MAX_IDENTS && g->seen[id] != epoch)
                    {
                        g->seen[id] = epoch;
                        wfg_ids_push(g, id);
                    }
                }
                if (after == WF_TOK_LBRACE) pending_brace = opens;
                i = j;
            }
            else if (j < p1 && kinds[j] == WF_TOK_LBRACE)
            {
                pending_brace = opens;
                i = j - 1u;
            }
        }
        else if (top == 2u)
        {
            // Enumerators: the identifier that opens each entry.
            const uint8_t prev = i > p0 ? kinds[i - 1u] : (uint8_t)WF_TOK_EOF;
            if (k == WF_TOK_IDENT && (prev == WF_TOK_LBRACE || prev == WF_TOK_COMMA))
            {
                const uint32_t id = datas[i];
                if (id != 0u && id < BUSTER_WF_MAX_IDENTS && g->seen[id] != epoch)
                {
                    g->seen[id] = epoch;
                    wfg_ids_push(g, id);
                }
            }
        }
        else if (brace_depth == 0u)
        {
            if (in_init)
            {
                if (k == WF_TOK_COMMA || k == WF_TOK_SEMI) in_init = false;
                else if (k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET)
                {
                    uint32_t depth = 0u;
                    uint32_t j = i;
                    do
                    {
                        const uint8_t kj = kinds[j];
                        if (kj == WF_TOK_LPAREN || kj == WF_TOK_LBRACKET || kj == WF_TOK_LBRACE) depth += 1u;
                        else if (kj == WF_TOK_RPAREN || kj == WF_TOK_RBRACKET || kj == WF_TOK_RBRACE) depth -= 1u;
                        j += 1u;
                    } while (j < p1 && depth != 0u);
                    i = j - 1u;
                }
            }
            else if (k == WF_TOK_ASSIGN)
            {
                in_init = true;
            }
            else if (k == WF_TOK_LBRACKET || (k == WF_TOK_LPAREN && i > p0 &&
                                              (kinds[i - 1u] == WF_TOK_RPAREN || wfg_tok_skips_group(kinds[i - 1u]) ||
                                               (kinds[i - 1u] == WF_TOK_IDENT && g->seen[datas[i - 1u] < BUSTER_WF_MAX_IDENTS ? datas[i - 1u] : 0u] == epoch))))
            {
                // A parameter list, an attribute's arguments or an array bound: nothing inside declares at file scope.
                uint32_t depth = 0u;
                uint32_t j = i;
                do
                {
                    const uint8_t kj = kinds[j];
                    if (kj == WF_TOK_LPAREN || kj == WF_TOK_LBRACKET) depth += 1u;
                    else if (kj == WF_TOK_RPAREN || kj == WF_TOK_RBRACKET) depth -= 1u;
                    j += 1u;
                } while (j < p1 && depth != 0u);
                i = j - 1u;
            }
            else if (k == WF_TOK_IDENT && wfg_tok_ends_declarator(next))
            {
                const uint32_t id = datas[i];
                if (id != 0u && id < BUSTER_WF_MAX_IDENTS && g->seen[id] != epoch)
                {
                    g->seen[id] = epoch;
                    wfg_ids_push(g, id);
                }
            }
        }
        i += 1u;
    }
}

// --- Items -------------------------------------------------------------------------------------------------------

static inline bool wfg_bind_change_is_benign(WfBind before, WfBind after)
{
    const uint32_t kb = wf_bind_sym_kind(before);
    const uint32_t ka = wf_bind_sym_kind(after);
    return ka == WF_SYM_FUNC && (kb == WF_SYM_FUNC || kb == WF_SYM_NONE);
}

BUSTER_WF_COLD
static void wfg_item_close(WfEngine* eng, uint32_t p_end)
{
    WfGraft* const g = eng->graft;
    WfgRecItem* const it = &g->cur;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t p0 = g->cur_p0;
    const bool is_fn = it->kind == WFG_ITEM_FUNC || it->kind == WFG_ITEM_INLINE;
    const uint32_t sig_end = (is_fn && g->cur_body_known) ? g->cur_body_start : p_end;

    if (p_end > p0)
    {
        const uint8_t last = kinds[p_end - 1u];
        if (last == WF_TOK_SEMI || last == WF_TOK_RBRACE) it->end_off = datas[p_end - 1u];
    }

    // Text of the item after preprocessing: a function gives its signature as a declaration.
    it->env_off = (uint32_t)g->env.used;
    if (it->kind == WFG_ITEM_OPAQUE)
    {
        it->flags |= WFG_F_NOENV;
    }
    else
    {
        // A definition with empty parentheses takes no arguments; the same tokens as a declaration would say nothing
        // about them. The signature is written with `void` so that it means the same in both places.
        uint32_t void_at = UINT32_MAX;
        if (is_fn)
        {
            for (uint32_t i = sig_end; i > p0 + 1u && void_at == UINT32_MAX; i -= 1u)
            {
                if (kinds[i - 1u] == WF_TOK_RPAREN && kinds[i - 2u] == WF_TOK_LPAREN && i >= p0 + 3u && kinds[i - 3u] == WF_TOK_IDENT &&
                    datas[i - 3u] == it->name_id)
                {
                    void_at = i - 1u;
                }
            }
        }
        uint32_t pf = 0u;
        if (void_at != UINT32_MAX)
        {
            pf = wfg_print_tokens(eng, p0, void_at);
            wfg_env_text(g, "void ", 5u);
            pf |= wfg_print_tokens(eng, void_at, sig_end);
        }
        else
        {
            pf = wfg_print_tokens(eng, p0, sig_end);
        }
        if (is_fn)
        {
            for (uint32_t i = p0; i < sig_end; i += 1u)
            {
                if (kinds[i] == WF_TOK_SEMI) pf |= WFG_F_KNR;
            }
            wfg_env_text(g, ";", 1u);
        }
        wfg_env_text(g, "\n", 1u);
        it->flags |= pf;
        if ((pf & (WFG_F_RAW | WFG_F_KNR)) != 0u) it->flags |= WFG_F_NOENV;
    }
    it->env_len = (uint32_t)g->env.used - it->env_off;

    wfg_collect_uses(eng, p0, sig_end, &it->use_off, &it->use_n);

    // Names declared: by the tokens, and by what the engine's tables show changed outside the body.
    const uint32_t epoch = ++g->seen_epoch;
    const uint64_t def_start = g->ids.used;
    wfg_collect_defs_by_tokens(eng, p0, sig_end, epoch);
    for (uint32_t s = 0u; s < g->snap_n; s += 1u)
    {
        const WfgSnap* const sn = &g->snap[s];
        if (sn->tok >= p_end) break;
        const WfBind after = eng->binds[sn->id];
        const uint32_t tag_after = eng->tag_struct_id[sn->id];
        const uint32_t extra_after = eng->ident_ty_extra[sn->id];
        const bool in_body = is_fn && g->cur_body_known && sn->tok > g->cur_body_start && sn->tok <= g->cur_body_end;
        if (!in_body)
        {
            if ((after != sn->bind || tag_after != sn->tag) && g->seen[sn->id] != epoch)
            {
                g->seen[sn->id] = epoch;
                wfg_ids_push(g, sn->id);
            }
        }
        else if (it->kind == WFG_ITEM_FUNC && sn->id != it->name_id)
        {
            (void)extra_after;
            if ((after != sn->bind && !wfg_bind_change_is_benign(sn->bind, after)) || tag_after != sn->tag)
            {
                wfg_leak_push(g, g->item_count, sn->id);
                if ((it->flags & WFG_F_LEAKY) == 0u && getenv("WFG_DEBUG") != NULL)
                {
                    fprintf(stderr, "wfg: leak in %.*s by %.*s: bind %llx -> %llx tag %u -> %u extra %u -> %u\n",
                            (int)eng->ident_str_len[it->name_id], (const char*)(eng->str_pool + eng->ident_str_off[it->name_id]),
                            (int)eng->ident_str_len[sn->id], (const char*)(eng->str_pool + eng->ident_str_off[sn->id]),
                            (unsigned long long)sn->bind, (unsigned long long)after, sn->tag, tag_after, sn->extra, extra_after);
                }
                it->flags |= WFG_F_LEAKY;
            }
        }
    }
    if (is_fn && g->cur_body_known && it->kind == WFG_ITEM_FUNC)
    {
        for (uint32_t i = g->cur_body_start; i <= g->cur_body_end && i < p_end; i += 1u)
        {
            if (kinds[i] == WF_TOK_KW_EXTERN) it->flags |= WFG_F_EXTERN;
        }
    }
    it->def_off = (uint32_t)(def_start / sizeof(uint32_t));
    it->def_n = (uint32_t)((g->ids.used - def_start) / sizeof(uint32_t));

    if (is_fn && g->cur_body_known && it->kind == WFG_ITEM_FUNC)
    {
        if (wfg_body_uses_undeclared(eng, g->cur_body_start, g->cur_body_end < p_end ? g->cur_body_end : p_end - 1u)) it->flags |= WFG_F_UNDECLARED;
    }
    g->local_epoch += 1u;
    if (g->want_body_uses && is_fn && g->cur_body_known)
    {
        wfg_collect_uses(eng, g->cur_body_start, g->cur_body_end < p_end ? g->cur_body_end + 1u : p_end, &it->body_use_off, &it->body_use_n);
    }
    if (is_fn && it->kind == WFG_ITEM_FUNC) it->fn_sym = eng->ident_sym_idx[it->name_id];
    it->sym1 = eng->sym_count;
    it->rod1 = eng->rodata_used;
    it->dat1 = eng->data_used;
    it->bss1 = eng->bss_used;
    it->tda1 = eng->tdata_used;
    it->tbs1 = eng->tbss_used;
    it->drel1 = eng->data_reloc_count;
    if (g->dyn_unknown_rounds != 0u) it->flags |= WFG_F_UNKNOWN_DYN;

    if (g->item_count < g->item_cap)
    {
        g->items[g->item_count++] = *it;
    }
    else
    {
        wfg_fail(g, "graft item table exhausted");
    }
    g->open = false;
    g->tail_sym0 = eng->sym_count;
}

BUSTER_WF_COLD
static void wfg_item_begin(WfEngine* eng, uint32_t p)
{
    WfGraft* const g = eng->graft;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t count = tile->count;
    memset(&g->cur, 0, sizeof(g->cur));
    g->cur.kind = WFG_ITEM_DECL;
    g->cur.pack = eng->pragma_pack;
    g->cur.sym0 = eng->sym_count;
    g->cur.rod0 = eng->rodata_used;
    g->cur.dat0 = eng->data_used;
    g->cur.bss0 = eng->bss_used;
    g->cur.tda0 = eng->tdata_used;
    g->cur.tbs0 = eng->tbss_used;
    g->cur.drel0 = eng->data_reloc_count;
    g->cur.emit_seq = UINT32_MAX;
    g->cur.round = g->round;
    g->cur_p0 = p;
    g->cur_body_known = false;
    g->open = true;
    // An item starts at file scope. After a body the parser could not follow, the tile's depths can be off for
    // everything that comes after it, and then later functions are lowered differently than they would be alone.
    if (tile->brace_depth[p] != 0u || tile->paren_depth[p] != 0u || eng->undo_count != 0u || eng->expr_depth != 0u)
    {
        g->depth_faults += 1u;
        if (getenv("WFG_DEBUG") != NULL)
        {
            fprintf(stderr, "wfg: item %u starts at brace depth %u paren depth %u undo %u expr %u\n", g->item_count, tile->brace_depth[p],
                    tile->paren_depth[p], eng->undo_count, eng->expr_depth);
        }
    }

    // What the engine's tables hold for every identifier of the item, before it is lowered.
    uint32_t end = wf_next_bit(tile->top_end_mask, p, count);
    if (end < count) end += 1u;
    uint32_t n = 0u;
    for (uint32_t i = p; i < end && n < g->snap_cap; i += 1u)
    {
        const uint32_t id = datas[i];
        if (kinds[i] == WF_TOK_IDENT && id != 0u && id < BUSTER_WF_MAX_IDENTS)
        {
            g->snap[n++] = (WfgSnap){
                .bind = eng->binds[id],
                .id = id,
                .tok = i,
                .tag = eng->tag_struct_id[id],
                .extra = eng->ident_ty_extra[id],
            };
        }
    }
    g->snap_n = n;
}

BUSTER_WF_COLD
static void wfg_item_open_cold(WfEngine* eng, uint32_t p)
{
    WfGraft* const g = eng->graft;
    const uint8_t* const kinds = eng->tile->kind;
    bool keep_open = false;
    if (g->open)
    {
        // `__extension__` is consumed as an iteration of its own: it stays the head of the item it prefixes.
        keep_open = true;
        for (uint32_t i = g->cur_p0; i < p; i += 1u)
        {
            if (kinds[i] != WF_TOK_KW_EXTENSION) keep_open = false;
        }
        if (!keep_open) wfg_item_close(eng, p);
    }
    const uint8_t k0 = kinds[p];
    if (!keep_open && k0 != WF_TOK_SEMI && k0 != WF_TOK_PRAGMA_PACK && k0 != WF_TOK_KW_STATIC_ASSERT && k0 != WF_TOK_EOF)
    {
        wfg_item_begin(eng, p);
    }
}

BUSTER_WF_COLD
static void wfg_items_close_cold(WfEngine* eng, uint32_t p)
{
    WfGraft* const g = eng->graft;
    if (g->open)
    {
        bool only_extension = true;
        for (uint32_t i = g->cur_p0; i < p; i += 1u)
        {
            if (eng->tile->kind[i] != WF_TOK_KW_EXTENSION) only_extension = false;
        }
        if (only_extension || p <= g->cur_p0) g->open = false;
        else wfg_item_close(eng, p);
    }
}

BUSTER_WF_COLD
static void wfg_fn_body_cold(WfEngine* eng, uint32_t name_id, uint32_t body_start, uint32_t body_end, uint32_t deferred, uint32_t nparams)
{
    WfGraft* const g = eng->graft;
    // Parameters are bound without the undo log: they count as the body's own names.
    for (uint32_t a = 0u; a < nparams && a < BUSTER_WF_MAX_PARAMS; a += 1u)
    {
        const uint32_t pid = eng->param_ids_ext[a];
        if (pid < BUSTER_WF_MAX_IDENTS) g->local_bound[pid] = g->local_epoch;
    }
    if (g->open)
    {
        const uint32_t* const datas = eng->tile->data;
        g->cur.kind = deferred != 0u ? WFG_ITEM_INLINE : WFG_ITEM_FUNC;
        g->cur.name_id = name_id;
        g->cur.lbrace_off = datas[body_start];
        g->cur.rbrace_off = datas[body_end];
        g->cur_body_start = body_start;
        g->cur_body_end = body_end;
        g->cur_body_known = true;
    }
}

BUSTER_WF_COLD
static void wfg_opaque_item_cold(WfEngine* eng, uint32_t name_id)
{
    // An initializer streamed across tiles never enters the item loop: it stands as a name nothing can lean on.
    WfGraft* const g = eng->graft;
    if (g->item_count < g->item_cap)
    {
        WfgRecItem it;
        memset(&it, 0, sizeof(it));
        it.kind = WFG_ITEM_OPAQUE;
        it.flags = WFG_F_NOENV;
        it.name_id = name_id;
        it.pack = eng->pragma_pack;
        it.sym0 = eng->sym_count;
        it.sym1 = eng->sym_count;
        it.rod0 = eng->rodata_used;
        it.rod1 = eng->rodata_used;
        it.dat0 = eng->data_used;
        it.dat1 = eng->data_used;
        it.bss0 = eng->bss_used;
        it.bss1 = eng->bss_used;
        it.tda0 = eng->tdata_used;
        it.tda1 = eng->tdata_used;
        it.tbs0 = eng->tbss_used;
        it.tbs1 = eng->tbss_used;
        it.drel0 = eng->data_reloc_count;
        it.drel1 = eng->data_reloc_count;
        it.emit_seq = UINT32_MAX;
        it.round = g->round;
        it.def_off = (uint32_t)(g->ids.used / sizeof(uint32_t));
        wfg_ids_push(g, name_id);
        it.def_n = 1u;
        it.use_off = it.def_off + 1u;
        g->items[g->item_count++] = it;
    }
    else
    {
        wfg_fail(g, "graft item table exhausted");
    }
}

BUSTER_WF_COLD
static void wfg_opaque_end_cold(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    if (g->item_count != 0u && g->items[g->item_count - 1u].kind == WFG_ITEM_OPAQUE)
    {
        WfgRecItem* const it = &g->items[g->item_count - 1u];
        it->sym1 = eng->sym_count;
        it->rod1 = eng->rodata_used;
        it->dat1 = eng->data_used;
        it->bss1 = eng->bss_used;
        it->tda1 = eng->tdata_used;
        it->tbs1 = eng->tbss_used;
        it->drel1 = eng->data_reloc_count;
    }
    else
    {
        wfg_fail(g, "streamed initializer ended without its item");
    }
}

BUSTER_WF_COLD
static void wfg_deferred_begin_cold(WfEngine* eng, uint32_t name_id, uint32_t nparams)
{
    WfGraft* const g = eng->graft;
    g->deferred_item = UINT32_MAX;
    for (uint32_t i = g->item_count; i > 0u; i -= 1u)
    {
        if (g->items[i - 1u].kind == WFG_ITEM_INLINE && g->items[i - 1u].name_id == name_id && g->items[i - 1u].emit_seq == UINT32_MAX)
        {
            g->deferred_item = i - 1u;
            break;
        }
    }
    if (g->deferred_item != UINT32_MAX)
    {
        WfgRecItem* const it = &g->items[g->deferred_item];
        const WfTile* const tile = eng->tile;
        uint32_t n = 0u;
        g->local_epoch += 1u;
        for (uint32_t a = 0u; a < nparams && a < BUSTER_WF_MAX_PARAMS; a += 1u)
        {
            const uint32_t pid = eng->param_ids_ext[a];
            if (pid < BUSTER_WF_MAX_IDENTS) g->local_bound[pid] = g->local_epoch;
        }
        for (uint32_t i = 0u; i < tile->count && n < g->snap_cap; i += 1u)
        {
            const uint32_t id = tile->data[i];
            if (tile->kind[i] == WF_TOK_IDENT && id != 0u && id < BUSTER_WF_MAX_IDENTS)
            {
                g->snap[n++] = (WfgSnap){ .bind = eng->binds[id], .id = id, .tok = i, .tag = eng->tag_struct_id[id], .extra = eng->ident_ty_extra[id] };
            }
            else if (tile->kind[i] == WF_TOK_KW_EXTERN)
            {
                it->flags |= WFG_F_EXTERN;
            }
        }
        g->snap_n = n;
        it->sym0 = eng->sym_count;
        it->rod0 = eng->rodata_used;
        it->dat0 = eng->data_used;
        it->bss0 = eng->bss_used;
        it->tda0 = eng->tdata_used;
        it->tbs0 = eng->tbss_used;
        it->drel0 = eng->data_reloc_count;
    }
    else
    {
        wfg_fail(g, "deferred inline emitted without a recorded definition");
    }
}

BUSTER_WF_COLD
static void wfg_deferred_end_cold(WfEngine* eng)
{
    WfGraft* const g = eng->graft;
    if (g->deferred_item != UINT32_MAX)
    {
        WfgRecItem* const it = &g->items[g->deferred_item];
        it->fn_sym = eng->ident_sym_idx[it->name_id];
        it->sym1 = eng->sym_count;
        it->rod1 = eng->rodata_used;
        it->dat1 = eng->data_used;
        it->bss1 = eng->bss_used;
        it->tda1 = eng->tdata_used;
        it->tbs1 = eng->tbss_used;
        it->drel1 = eng->data_reloc_count;
        it->emit_seq = g->emit_seq++;
        for (uint32_t s = 0u; s < g->snap_n; s += 1u)
        {
            const WfgSnap* const sn = &g->snap[s];
            const WfBind after = eng->binds[sn->id];
            if (sn->id != it->name_id && ((after != sn->bind && !wfg_bind_change_is_benign(sn->bind, after)) || eng->tag_struct_id[sn->id] != sn->tag))
            {
                it->flags |= WFG_F_LEAKY;
                wfg_leak_push(g, g->deferred_item, sn->id);
            }
        }
        if (eng->tile->count >= 2u && wfg_body_uses_undeclared(eng, 0u, eng->tile->count - 1u)) it->flags |= WFG_F_UNDECLARED;
        g->local_epoch += 1u;
        if (g->want_body_uses)
        {
            wfg_collect_uses(eng, 0u, eng->tile->count, &it->body_use_off, &it->body_use_n);
        }
        g->deferred_item = UINT32_MAX;
    }
}

#endif
