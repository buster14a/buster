// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang `__attribute__((overloadable))` and `__attribute__((unavailable))` support (#6927):
// overload sets, Clang Itanium name mangling, Clang C overload resolution, and availability diagnostics.
// Lazily allocated on first use so units without these attributes touch zero memory and execute zero extra hot code.

#define BUSTER_WF_MAX_OV_SETS 2048u
#define BUSTER_WF_MAX_OV_CANDS 8192u
#define BUSTER_WF_MAX_OV_PARAMS 32768u
#define BUSTER_WF_MAX_UNAVAIL 1024u
#define BUSTER_WF_OV_MANGLE_MAX 4096u
#define BUSTER_WF_OV_SUB_MAX 256u
#define BUSTER_WF_OV_CACHE_SIZE 2048u
#define BUSTER_WF_OV_CACHE_MASK (BUSTER_WF_OV_CACHE_SIZE - 1u)

typedef struct WfOvCallCacheEntry WfOvCallCacheEntry;
struct WfOvCallCacheEntry
{
    const uint8_t* tile_kinds;
    uint32_t tile_count;
    uint32_t gen;
    uint32_t base_id;
    uint32_t lparen;
    uint32_t ov_limit;
    uint32_t cand_count;
    uint32_t undo_count;
    uint32_t cur_fn_id;
    uint32_t winner;
};

BUSTER_WF_COLD static void wf_ai_rename_fn_cold(WfEngine* eng, uint32_t old_id, uint32_t new_id);

typedef struct WfOvSet WfOvSet;
struct WfOvSet
{
    uint32_t base_id;
    uint32_t first_cand;
    uint32_t last_cand;
    uint32_t unmarked_cand;
    uint32_t scope_depth;
    uint32_t brace_depth;
    uint32_t undo_mark;
    uint32_t decl_at;
    uint32_t outer_set;
};

typedef struct WfOvCand WfOvCand;
struct WfOvCand
{
    uint32_t next;
    uint32_t cand_id;
    uint32_t order;
    WfType ret_type;
    uint32_t param_off;
    uint16_t nparams;
    bool is_variadic;
    bool is_overloadable;
    bool is_unavailable;
    bool is_static;
    bool is_defined;
    bool has_asm_label;
};

typedef struct WfOverloadTable WfOverloadTable;
struct WfOverloadTable
{
    uint32_t set_count;
    uint32_t cand_count;
    uint32_t param_used;
    uint32_t unavail_count;
    uint32_t synth_seq;
    uint32_t anon_seq;
    uint16_t set_of_ident[BUSTER_WF_MAX_IDENTS];
    uint32_t dirty_idents[BUSTER_WF_MAX_OV_SETS];
    uint32_t dirty_count;
    WfOvSet sets[BUSTER_WF_MAX_OV_SETS + 1u];
    WfOvCand cands[BUSTER_WF_MAX_OV_CANDS + 1u];
    WfType params[BUSTER_WF_MAX_OV_PARAMS];
    uint32_t unavail_ids[BUSTER_WF_MAX_UNAVAIL];
    uint32_t anon_sids[256];
    uint32_t anon_sid_count;
    uint32_t call_cache_gen;
    WfOvCallCacheEntry call_cache[BUSTER_WF_OV_CACHE_SIZE];
    const uint8_t* picked_kinds; // the last call that has a function: its tokens,
    uint32_t picked_lparen;      // and its `(` (wf_ov_call_is_picked)
};

typedef struct WfOvMangleBuf WfOvMangleBuf;
struct WfOvMangleBuf
{
    uint8_t buf[BUSTER_WF_OV_MANGLE_MAX];
    uint32_t len;
    WfType subs[BUSTER_WF_OV_SUB_MAX];
    uint32_t sub_count;
    bool overflow;
};

typedef struct WfOvIcs WfOvIcs;
struct WfOvIcs
{
    uint8_t rank;
    uint8_t sub;
    uint8_t qual_bits;
    bool is_ptr_conv;
    bool incompat_ptr;
};

// ICS ranks (lower is better):
//   0: Exact Match (sub 0 = Identity, sub 1 = Qualification Adjustment)
//   1: Promotion (Integral / Floating / Complex widening)
//   2: Conversion (sub 0 = Standard, sub 1 = Pointer-to-Bool, sub 2 = Complex<->Real, sub 3 = C-only void*->T*)
//   3: Ellipsis (`...`)
//   4: C-extension incompatible pointer / qualifier drop (worse than `...`, accepted if sole match)
//   5: Invalid (non-viable)
#define BUSTER_WF_ICS_EXACT 0u
#define BUSTER_WF_ICS_PROMO 1u
#define BUSTER_WF_ICS_CONV 2u
#define BUSTER_WF_ICS_ELLIPSIS 3u
#define BUSTER_WF_ICS_C_BAD 4u
#define BUSTER_WF_ICS_INVALID 5u

BUSTER_WF_COLD
static WfOverloadTable* wf_overload_ensure_cold(WfEngine* eng)
{
    WfOverloadTable* t = eng->overloads;
    if (t == NULL)
    {
        void* const mem = mmap(NULL, sizeof(WfOverloadTable), PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (mem != MAP_FAILED)
        {
            (void)madvise(mem, sizeof(WfOverloadTable), MADV_NOHUGEPAGE);
            t = (WfOverloadTable*)mem;
            t->call_cache_gen = 1u;
            eng->overloads = t;
            eng->ov_synth_top = BUSTER_WF_MAX_IDENTS;
        }
        else
        {
            wf_fail_cold(eng, "out of memory for overload table");
        }
    }
    if (t != NULL)
    {
        eng->has_overloads = true;
    }
    return t;
}

BUSTER_WF_COLD
static void wf_ov_invalidate_cache_cold(WfEngine* eng)
{
    WfOverloadTable* const t = eng->overloads;
    if (t != NULL)
    {
        t->call_cache_gen += 1u;
        if (BUSTER_UNLIKELY(t->call_cache_gen == 0u))
        {
            memset(t->call_cache, 0, sizeof(t->call_cache));
            t->call_cache_gen = 1u;
        }
    }
}

BUSTER_WF_COLD
static void wf_overload_reset_cold(WfEngine* eng)
{
    WfOverloadTable* const t = eng->overloads;
    if (t != NULL)
    {
        for (uint32_t i = 0u; i < t->dirty_count; i += 1u)
        {
            t->set_of_ident[t->dirty_idents[i]] = 0u;
        }
        t->set_count = 0u;
        t->cand_count = 0u;
        t->param_used = 0u;
        t->unavail_count = 0u;
        t->dirty_count = 0u;
        t->anon_seq = 0u;
        t->anon_sid_count = 0u;
        wf_ov_invalidate_cache_cold(eng);
    }
    eng->pipe_ident_bounds = NULL;
    eng->ov_synth_top = t != NULL ? BUSTER_WF_MAX_IDENTS : 0u;
    eng->ov_visible_limit = 0u;
    eng->has_overloads = false;
}

BUSTER_WF_COLD
static void wf_overload_destroy_cold(WfEngine* eng)
{
    if (eng->overloads != NULL)
    {
        (void)munmap(eng->overloads, sizeof(WfOverloadTable));
        eng->overloads = NULL;
    }
    eng->has_overloads = false;
}

static inline uint32_t wf_ov_set_of(const WfEngine* eng, uint32_t id)
{
    uint32_t si = (eng->overloads != NULL && id != 0u && id < BUSTER_WF_MAX_IDENTS) ? (uint32_t)eng->overloads->set_of_ident[id] : 0u;
    if (si != 0u)
    {
        const WfOverloadTable* const t = eng->overloads;
        while (si != 0u && t->sets[si].scope_depth > 0u)
        {
            const WfOvSet* const s = &t->sets[si];
            const bool alive = eng->local_scope_depth >= s->scope_depth && eng->undo_count > s->undo_mark &&
                               eng->undo[s->undo_mark].ident_id == id && eng->undo_at[s->undo_mark] == s->decl_at;
            if (alive)
            {
                break;
            }
            si = s->outer_set;
        }
    }
    return si;
}

static inline uint32_t wf_ov_cand_count(const WfEngine* eng)
{
    return (eng->has_overloads && eng->overloads != NULL) ? eng->overloads->cand_count : 0u;
}

// Encoded visibility limit stored on deferred/Opt functions: 0 = unrestricted (live parse),
// k + 1 = candidates with order <= k are visible (so 1 = 0 overloadable candidates visible, only promoted unmarked decls with order 0).
static inline uint32_t wf_ov_capture_limit(const WfEngine* eng)
{
    return wf_ov_cand_count(eng) + 1u;
}

BUSTER_WF_COLD
static void wf_ov_set_bind_slot_cold(WfEngine* eng, uint32_t base_id, uint16_t set_idx)
{
    WfOverloadTable* const t = eng->overloads;
    if (t != NULL && base_id != 0u && base_id < BUSTER_WF_MAX_IDENTS)
    {
        if (t->set_of_ident[base_id] == 0u && set_idx != 0u && t->dirty_count < BUSTER_WF_MAX_OV_SETS)
        {
            t->dirty_idents[t->dirty_count++] = base_id;
        }
        t->set_of_ident[base_id] = set_idx;
    }
}

BUSTER_WF_COLD
static bool wf_ov_is_unavailable_cold(const WfEngine* eng, uint32_t id)
{
    bool found = false;
    const WfOverloadTable* const t = eng->overloads;
    if (t != NULL && id != 0u)
    {
        for (uint32_t i = 0u; !found && i < t->unavail_count; i += 1u)
        {
            found = t->unavail_ids[i] == id;
        }
    }
    return found;
}

BUSTER_WF_COLD
static void wf_note_unavailable_cold(WfEngine* eng, uint32_t id)
{
    WfOverloadTable* const t = wf_overload_ensure_cold(eng);
    if (t != NULL && id != 0u && !wf_ov_is_unavailable_cold(eng, id))
    {
        if (t->unavail_count < BUSTER_WF_MAX_UNAVAIL)
        {
            t->unavail_ids[t->unavail_count++] = id;
        }
        else
        {
            wf_fail_cold(eng, "too many unavailable declarations in one unit");
        }
    }
    if (id != 0u && id < eng->ident_cap && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC)
    {
        // Force needs_full so direct calls reach wf_expr_call_slow_cold without adding a hot check.
        wf_set_bind(eng, id, eng->binds[id] | (UINT64_C(1) << 32));
    }
}

// Allocate a fresh synthetic ident_id that cannot collide with any C source identifier, and assign its ELF name.
BUSTER_WF_COLD
static uint32_t wf_alloc_synth_ident_cold(WfEngine* eng, uint32_t asm_off)
{
    uint32_t id = 0u;
    WfOverloadTable* const t = eng->overloads;
    if (t != NULL && !eng->failed)
    {
        if (BUSTER_UNLIKELY(eng->pipe_active))
        {
            uint32_t claimed = 0u;
            if (eng->pipe_ident_bounds != NULL)
            {
                uint64_t cur = __atomic_load_n(eng->pipe_ident_bounds, __ATOMIC_ACQUIRE);
                for (;;)
                {
                    const uint32_t fe_lim = (uint32_t)cur;
                    const uint32_t syn_top = (uint32_t)(cur >> 32);
                    if (syn_top <= fe_lim)
                    {
                        break;
                    }
                    const uint32_t next_top = syn_top - 1u;
                    const uint64_t next = ((uint64_t)next_top << 32) | (uint64_t)fe_lim;
                    if (__atomic_compare_exchange_n(eng->pipe_ident_bounds, &cur, next, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    {
                        claimed = next_top;
                        eng->ov_synth_top = next_top;
                        break;
                    }
                }
            }
            else if (eng->ov_synth_top > eng->ident_count + 1u)
            {
                eng->ov_synth_top -= 1u;
                claimed = eng->ov_synth_top;
            }
            if (claimed != 0u)
            {
                id = claimed;
                eng->ident_str_off[id] = asm_off;
                eng->ident_str_len[id] = (uint16_t)strlen((const char*)eng->str_pool + asm_off);
                eng->binds[id] = 0u;
                eng->ident_sym_idx[id] = 0u;
                eng->ident_ty_extra[id] = 0u;
                eng->fn_proto_idx[id] = 0u;
                eng->tag_struct_id[id] = 0u;
            }
            else
            {
                wf_fail_cold(eng, "identifier table capacity exceeded");
            }
        }
        else
        {
            uint8_t key[32];
            key[0] = 0x01u;
            key[1] = 'o';
            key[2] = 'v';
            uint32_t seq = ++t->synth_seq;
            uint32_t klen = 3u;
            while (seq != 0u && klen < 24u)
            {
                key[klen++] = (uint8_t)('0' + (seq % 10u));
                seq /= 10u;
            }
            id = wf_intern_str_cold(eng, key, klen);
            if (id != 0u)
            {
                eng->binds[id] = 0u;
                eng->ident_sym_idx[id] = 0u;
                eng->ident_ty_extra[id] = 0u;
                eng->fn_proto_idx[id] = 0u;
            }
        }
        if (id != 0u && asm_off != 0u)
        {
            wf_set_asm_off(eng, id, asm_off);
        }
    }
    return id;
}

// ---------------------------------------------------------------------------
// Clang Itanium C++ ABI name mangling for `__attribute__((overloadable))`
// ---------------------------------------------------------------------------

static void wf_mangle_putc(WfOvMangleBuf* m, uint8_t c)
{
    if (m->len < BUSTER_WF_OV_MANGLE_MAX - 1u)
    {
        m->buf[m->len++] = c;
    }
    else
    {
        m->overflow = true;
    }
}

static void wf_mangle_puts(WfOvMangleBuf* m, const uint8_t* s, uint32_t len)
{
    if (m->len + len < BUSTER_WF_OV_MANGLE_MAX)
    {
        memcpy(m->buf + m->len, s, len);
        m->len += len;
    }
    else
    {
        m->overflow = true;
    }
}

static void wf_mangle_u64(WfOvMangleBuf* m, uint64_t v)
{
    uint8_t tmp[24];
    uint32_t n = 0u;
    do
    {
        tmp[n++] = (uint8_t)('0' + (v % 10u));
        v /= 10u;
    }
    while (v != 0u);
    while (n > 0u)
    {
        n -= 1u;
        wf_mangle_putc(m, tmp[n]);
    }
}

static void wf_mangle_base36(WfOvMangleBuf* m, uint32_t v)
{
    uint8_t tmp[16];
    uint32_t n = 0u;
    do
    {
        const uint32_t d = v % 36u;
        tmp[n++] = (uint8_t)(d < 10u ? ('0' + d) : ('A' + (d - 10u)));
        v /= 36u;
    }
    while (v != 0u);
    while (n > 0u)
    {
        n -= 1u;
        wf_mangle_putc(m, tmp[n]);
    }
}

static bool wf_mangle_try_sub(WfEngine* eng, WfOvMangleBuf* m, WfType t)
{
    bool hit = false;
    for (uint32_t i = 0u; !hit && i < m->sub_count; i += 1u)
    {
        if (wf_type_same(eng, m->subs[i], t))
        {
            wf_mangle_putc(m, 'S');
            if (i > 0u)
            {
                wf_mangle_base36(m, i - 1u);
            }
            wf_mangle_putc(m, '_');
            hit = true;
        }
    }
    return hit;
}

static void wf_mangle_add_sub(WfOvMangleBuf* m, WfType t)
{
    if (m->sub_count < BUSTER_WF_OV_SUB_MAX)
    {
        m->subs[m->sub_count++] = t;
    }
}

// Find the tag name (or first typedef name for an anonymous struct/union/enum) for Itanium mangling.
BUSTER_WF_COLD
static uint32_t wf_mangle_find_tag_name_cold(const WfEngine* eng, uint32_t sid, uint32_t enum_row)
{
    uint32_t found = 0u;
    const uint32_t limit = eng->ident_count;
    if (enum_row != 0u)
    {
        for (uint32_t id = 1u; found == 0u && id <= limit; id += 1u)
        {
            if (wf_tag_enum_number(eng->tag_struct_id[id]) == enum_row)
            {
                found = id;
            }
        }
        for (uint32_t id = 1u; found == 0u && id <= limit; id += 1u)
        {
            if (wf_bind_sym_kind(eng->binds[id]) == WF_SYM_TYPEDEF &&
                (eng->ident_ty_extra[id] & BUSTER_WF_TYPE_ROW) != 0u &&
                (eng->ident_ty_extra[id] & BUSTER_WF_TYPE_NUMBER_MASK) == enum_row)
            {
                found = id;
            }
        }
    }
    else if (sid != 0u)
    {
        for (uint32_t id = 1u; found == 0u && id <= limit; id += 1u)
        {
            if (wf_tag_struct_sid_value(eng->tag_struct_id[id]) == sid)
            {
                found = id;
            }
        }
        const uint32_t target_word = BUSTER_WF_TY_STRUCT | (sid << BUSTER_WF_TY_ID_SHIFT);
        for (uint32_t id = 1u; found == 0u && id <= limit; id += 1u)
        {
            if (wf_bind_sym_kind(eng->binds[id]) == WF_SYM_TYPEDEF && wf_val_type(eng->binds[id]) == target_word)
            {
                found = id;
            }
        }
    }
    return found;
}

BUSTER_WF_COLD
static uint32_t wf_mangle_anon_id_cold(WfEngine* eng, uint32_t key)
{
    uint32_t idx = 0u;
    WfOverloadTable* const t = eng->overloads;
    if (t != NULL)
    {
        bool found = false;
        for (uint32_t i = 0u; !found && i < t->anon_sid_count; i += 1u)
        {
            if (t->anon_sids[i] == key)
            {
                idx = i;
                found = true;
            }
        }
        if (!found)
        {
            idx = t->anon_seq++;
            if (t->anon_sid_count < 256u)
            {
                t->anon_sids[t->anon_sid_count++] = key;
            }
        }
    }
    return idx;
}

static bool wf_ov_type_is_atomic(const WfEngine* eng, WfType t)
{
    const WfType can = wf_type_canonical((WfEngine*)eng, t);
    return wf_type_kind(eng, can) == WF_ROW_ATOMIC || wf_ty_is_atomic(can.word) ||
           wf_ty_is_atomic_pointer(can.word) || wf_ty_is_atomic_record(eng, can.word);
}

static WfType wf_ov_type_unatomic(WfEngine* eng, WfType t)
{
    WfType res = wf_type_canonical(eng, t);
    if (wf_type_kind(eng, res) == WF_ROW_ATOMIC)
    {
        res = wf_type_row_part(eng, wf_type_row_of(eng, res.code));
    }
    else if (wf_ty_is_atomic(res.word) || wf_ty_is_atomic_pointer(res.word) || wf_ty_is_atomic_record(eng, res.word))
    {
        res.word = wf_ty_unatomic(eng, res.word);
    }
    return res;
}

BUSTER_WF_COLD
static void wf_mangle_type_cold(WfEngine* eng, WfOvMangleBuf* m, WfType t, uint32_t depth);

BUSTER_WF_COLD
static void wf_mangle_builtin_scalar_cold(WfEngine* eng, WfOvMangleBuf* m, WfType t)
{
    const uint32_t w = wf_ty_fresh(eng, t.word);
    const uint32_t mark = (t.code & BUSTER_WF_TYPE_ROW) == 0u ? (t.code & BUSTER_WF_TYPE_MARK) : 0u;
    uint8_t ch = 'i';
    if (w == wf_ty_void())
    {
        ch = 'v';
    }
    else if (wf_ty_is_bool(w))
    {
        ch = 'b';
    }
    else if (wf_ty_is_float128(w))
    {
        ch = 'g';
    }
    else if (wf_ty_is_ldouble(w))
    {
        ch = 'e';
    }
    else if (wf_ty_is_float(w))
    {
        ch = wf_ty_is_f64(w) ? 'd' : 'f';
    }
    else if (wf_ty_is_i128(w))
    {
        ch = (w & BUSTER_WF_TY_UNSIGNED) != 0u ? 'o' : 'n';
    }
    else
    {
        const uint32_t sz = wf_ty_size_log2(w);
        const bool uns = (w & BUSTER_WF_TY_UNSIGNED) != 0u;
        if (sz == 0u)
        {
            ch = uns ? 'h' : (mark != 0u ? 'a' : 'c');
        }
        else if (sz == 1u)
        {
            ch = uns ? 't' : 's';
        }
        else if (sz == 2u)
        {
            ch = uns ? 'j' : 'i';
        }
        else
        {
            ch = mark != 0u ? (uns ? 'y' : 'x') : (uns ? 'm' : 'l');
        }
    }
    wf_mangle_putc(m, ch);
}

BUSTER_WF_COLD
static void wf_mangle_type_cold(WfEngine* eng, WfOvMangleBuf* m, WfType t, uint32_t depth)
{
    if (depth > BUSTER_WF_TYPE_NEST_MAX || m->overflow)
    {
        m->overflow = true;
    }
    else
    {
        // Strip aligned wrapper while keeping own qualifiers.
        const WfTypeCode quals = wf_type_own_quals(eng, t.code);
        const WfType can = wf_type_canonical(eng, t);
        const bool is_atomic = wf_ov_type_is_atomic(eng, can);
        const bool is_compound = quals != 0u || is_atomic || wf_type_kind(eng, can) == WF_ROW_ENUM ||
                                 wf_type_is_pointer(can) || wf_type_is_array(can) || wf_ty_is_fn_type(can.word) ||
                                 ((can.word & BUSTER_WF_TY_STRUCT) != 0u && (can.word & BUSTER_WF_TY_PTR_MASK) == 0u);
        if (is_compound && wf_mangle_try_sub(eng, m, t))
        {
            // Emitted substitution S<n>_.
        }
        else if (quals != 0u)
        {
            if ((quals & BUSTER_WF_TYPE_RESTRICT) != 0u)
            {
                wf_mangle_putc(m, 'r');
            }
            if ((quals & BUSTER_WF_TYPE_VOLATILE) != 0u)
            {
                wf_mangle_putc(m, 'V');
            }
            if ((quals & BUSTER_WF_TYPE_CONST) != 0u)
            {
                wf_mangle_putc(m, 'K');
            }
            wf_mangle_type_cold(eng, m, can, depth + 1u);
            wf_mangle_add_sub(m, t);
        }
        else if (is_atomic)
        {
            wf_mangle_puts(m, (const uint8_t*)"U7_Atomic", 9u);
            wf_mangle_type_cold(eng, m, wf_ov_type_unatomic(eng, can), depth + 1u);
            wf_mangle_add_sub(m, can);
        }
        else if (wf_type_is_pointer(can))
        {
            wf_mangle_putc(m, 'P');
            wf_mangle_type_cold(eng, m, wf_type_target(eng, can), depth + 1u);
            wf_mangle_add_sub(m, can);
        }
        else if (wf_type_is_array(can))
        {
            const uint32_t aid = wf_ty_arr_id(can.word);
            const uint32_t ec = aid != 0u && aid <= eng->arr_count ? eng->arr_info[aid].elem_count : 0u;
            const bool counted = wf_type_array_is_counted(eng, can);
            wf_mangle_putc(m, 'A');
            if (counted)
            {
                wf_mangle_u64(m, (uint64_t)ec);
            }
            wf_mangle_putc(m, '_');
            wf_mangle_type_cold(eng, m, wf_type_element(eng, can), depth + 1u);
            wf_mangle_add_sub(m, can);
        }
        else if (wf_ty_is_fn_type(can.word))
        {
            const uint32_t did = (can.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            const WfArrayInfo* const ai = &eng->arr_info[did];
            const uint32_t sig_idx = ai->elem_stride;
            const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
            wf_mangle_putc(m, 'F');
            wf_mangle_type_cold(eng, m, wf_type_plain(eng, wf_type_result(eng, can)), depth + 1u);
            const uint32_t np = sig != NULL ? sig->nparams : 0u;
            const bool var = sig != NULL && wf_fn_sig_is_variadic(sig);
            if (np == 0u && !var)
            {
                wf_mangle_putc(m, 'v');
            }
            else
            {
                for (uint32_t i = 0u; i < np; i += 1u)
                {
                    const WfType pt = wf_type_plain(eng, wf_param_word_full(eng, wf_fn_sig_param_word(eng, sig, i)));
                    wf_mangle_type_cold(eng, m, pt, depth + 1u);
                }
                if (var)
                {
                    wf_mangle_putc(m, 'z');
                }
            }
            wf_mangle_putc(m, 'E');
            wf_mangle_add_sub(m, can);
        }
        else if (wf_type_kind(eng, can) == WF_ROW_ENUM)
        {
            const uint32_t erow = can.code & BUSTER_WF_TYPE_NUMBER_MASK;
            const uint32_t tid = wf_mangle_find_tag_name_cold(eng, 0u, erow);
            if (tid != 0u)
            {
                const uint32_t nlen = eng->ident_str_len[tid];
                wf_mangle_u64(m, nlen);
                wf_mangle_puts(m, wf_ident_ptr(eng, tid), nlen);
            }
            else
            {
                uint8_t ab[24];
                const uint32_t alen = (uint32_t)snprintf((char*)ab, sizeof(ab), "$_%u", wf_mangle_anon_id_cold(eng, 0x80000000u | erow));
                wf_mangle_u64(m, alen);
                wf_mangle_puts(m, ab, alen);
            }
            wf_mangle_add_sub(m, can);
        }
        else if ((can.word & BUSTER_WF_TY_STRUCT) != 0u && (can.word & BUSTER_WF_TY_PTR_MASK) == 0u)
        {
            const uint32_t sid = (can.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (wf_ty_is_complex(eng, can.word))
            {
                wf_mangle_putc(m, 'C');
                wf_mangle_builtin_scalar_cold(eng, m, wf_type_make(eng->structs[sid].vec_elem_ty, 0u));
                wf_mangle_add_sub(m, can);
            }
            else if (wf_ty_is_vector(eng, can.word))
            {
                const WfStructInfo* const si = &eng->structs[sid];
                const uint32_t esz = 1u << wf_ty_size_log2(si->vec_elem_ty);
                const uint32_t lanes = esz != 0u ? si->size / esz : 1u;
                wf_mangle_puts(m, (const uint8_t*)"Dv", 2u);
                wf_mangle_u64(m, lanes);
                wf_mangle_putc(m, '_');
                wf_mangle_builtin_scalar_cold(eng, m, wf_type_make(si->vec_elem_ty, wf_type_lane_code(eng, can)));
                wf_mangle_add_sub(m, can);
            }
            else
            {
                const uint32_t tid = wf_mangle_find_tag_name_cold(eng, sid, 0u);
                if (tid != 0u)
                {
                    const uint32_t nlen = eng->ident_str_len[tid];
                    wf_mangle_u64(m, nlen);
                    wf_mangle_puts(m, wf_ident_ptr(eng, tid), nlen);
                }
                else
                {
                    uint8_t ab[24];
                    const uint32_t alen = (uint32_t)snprintf((char*)ab, sizeof(ab), "$_%u", wf_mangle_anon_id_cold(eng, sid));
                    wf_mangle_u64(m, alen);
                    wf_mangle_puts(m, ab, alen);
                }
                wf_mangle_add_sub(m, can);
            }
        }
        else
        {
            wf_mangle_builtin_scalar_cold(eng, m, can);
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_mangle_overload_cold(
    WfEngine* eng, uint32_t base_id, bool is_static, const WfType* params, uint32_t nparams, bool is_variadic)
{
    WfOvMangleBuf m;
    m.len = 0u;
    m.sub_count = 0u;
    m.overflow = false;
    wf_mangle_puts(&m, is_static ? (const uint8_t*)"_ZL" : (const uint8_t*)"_Z", is_static ? 3u : 2u);
    const uint32_t blen = eng->ident_str_len[base_id];
    wf_mangle_u64(&m, blen);
    wf_mangle_puts(&m, wf_ident_ptr(eng, base_id), blen);
    if (nparams == 0u && !is_variadic)
    {
        wf_mangle_putc(&m, 'v');
    }
    else
    {
        for (uint32_t i = 0u; i < nparams; i += 1u)
        {
            wf_mangle_type_cold(eng, &m, wf_type_plain(eng, params[i]), 0u);
        }
        if (is_variadic)
        {
            wf_mangle_putc(&m, 'z');
        }
    }
    uint32_t off = 0u;
    if (m.overflow)
    {
        wf_fail_cold(eng, "mangled overloadable function name exceeds capacity");
    }
    else
    {
        off = wf_pool_label_cold(eng, m.buf, m.len);
    }
    return off;
}

// ---------------------------------------------------------------------------
// Clang C overload ranking & resolution
// ---------------------------------------------------------------------------

static bool wf_ov_is_real_float(const WfEngine* eng, WfType t)
{
    const uint32_t w = wf_ty_fresh(eng, t.word);
    return (w & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) == 0u &&
           (wf_ty_is_float(w) || wf_ty_is_ldouble(w));
}

static bool wf_ov_is_integer_or_enum(const WfEngine* eng, WfType t)
{
    const uint32_t w = wf_ty_fresh(eng, t.word);
    return wf_type_kind(eng, t) == WF_ROW_ENUM ||
           ((w & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) == 0u &&
            !wf_ty_is_float(w) && !wf_ty_is_ldouble(w));
}

static uint32_t wf_ov_float_rank(const WfEngine* eng, uint32_t w)
{
    (void)eng;
    return wf_ty_is_float128(w) ? 4u : wf_ty_is_ldouble(w) ? 3u : wf_ty_is_f64(w) ? 2u : 1u;
}

static uint8_t wf_ov_qual_mask(WfTypeCode q)
{
    return (uint8_t)(((q & BUSTER_WF_TYPE_CONST) != 0u ? 1u : 0u) |
                     ((q & BUSTER_WF_TYPE_VOLATILE) != 0u ? 2u : 0u) |
                     ((q & BUSTER_WF_TYPE_RESTRICT) != 0u ? 4u : 0u));
}

// Multi-level qualification conversion check ([conv.qual]):
// Returns true if pointer A can convert to pointer P by adding qualifiers safely, writing added/target qual mask.
BUSTER_WF_COLD
static bool wf_ov_check_qual_conv_cold(WfEngine* eng, WfType a, WfType p, uint8_t* out_qbits)
{
    bool ok = true;
    bool all_outer_const = true;
    uint8_t first_qp = 0u;
    uint32_t level = 0u;
    WfType ta = a;
    WfType tp = p;
    while (ok && wf_type_is_pointer(ta) && wf_type_is_pointer(tp))
    {
        ta = wf_type_target(eng, ta);
        tp = wf_type_target(eng, tp);
        const uint8_t qa = wf_ov_qual_mask(wf_type_own_quals(eng, ta.code));
        const uint8_t qp = wf_ov_qual_mask(wf_type_own_quals(eng, tp.code));
        if (level == 0u)
        {
            first_qp = qp;
        }
        if ((qa & ~qp) != 0u)
        {
            ok = false;
        }
        else if (qa != qp && !all_outer_const)
        {
            ok = false;
        }
        all_outer_const = all_outer_const && ((qp & 1u) != 0u);
        ta = wf_type_canonical(eng, ta);
        tp = wf_type_canonical(eng, tp);
        level += 1u;
    }
    ok = ok && level > 0u && wf_type_same(eng, ta, tp);
    *out_qbits = first_qp;
    return ok;
}

BUSTER_WF_COLD
static WfOvIcs wf_ov_classify_arg_cold(WfEngine* eng, WfType arg_t, uint8_t arg_npc, WfType param_t)
{
    WfOvIcs r = { .rank = BUSTER_WF_ICS_INVALID, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
    // Value decay and top-level qualifier/atomic stripping.
    const WfType a = wf_ov_type_unatomic(eng, wf_type_value(eng, arg_t));
    const WfType p = wf_ov_type_unatomic(eng, wf_type_plain(eng, param_t));
    const uint32_t aw = wf_ty_fresh(eng, a.word);
    const uint32_t pw = wf_ty_fresh(eng, p.word);

    if (aw == wf_ty_void() || pw == wf_ty_void())
    {
        // Void argument or parameter is never viable.
    }
    else if (wf_type_same(eng, a, p))
    {
        r = (WfOvIcs){ .rank = BUSTER_WF_ICS_EXACT, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
    }
    else if (wf_type_is_pointer(a) && wf_type_is_pointer(p))
    {
        uint8_t qbits = 0u;
        if (wf_ov_check_qual_conv_cold(eng, a, p, &qbits))
        {
            if (arg_npc == 2u && wf_type_canonical(eng, wf_type_target(eng, p)).word == wf_ty_void())
            {
                // (void*)0 -> qualified void*: Clang ranks null-pointer conversion to qualified void*
                // below non-void object pointers (sub 0) and above pointer-to-_Bool (sub 2).
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 1u, .qual_bits = 0u, .is_ptr_conv = false };
            }
            else
            {
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_EXACT, .sub = 1u, .qual_bits = qbits, .is_ptr_conv = true };
            }
        }
        else
        {
            const WfType ta = wf_type_target(eng, a);
            const WfType tp = wf_type_target(eng, p);
            const uint8_t qa = wf_ov_qual_mask(wf_type_own_quals(eng, ta.code));
            const uint8_t qp = wf_ov_qual_mask(wf_type_own_quals(eng, tp.code));
            const WfType ca = wf_type_canonical(eng, ta);
            const WfType cp = wf_type_canonical(eng, tp);
            const bool a_void = ca.word == wf_ty_void();
            const bool p_void = cp.word == wf_ty_void();
            const bool a_fn = wf_ty_is_fn_type(ca.word);
            const bool p_fn = wf_ty_is_fn_type(cp.word);
            if (p_void && !a_fn)
            {
                if ((qa & ~qp) == 0u)
                {
                    r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = qp, .is_ptr_conv = true };
                }
                else
                {
                    r = (WfOvIcs){ .rank = BUSTER_WF_ICS_C_BAD, .sub = 0u, .qual_bits = qp, .is_ptr_conv = true };
                }
            }
            else if (a_void && !p_fn)
            {
                if ((qa & ~qp) != 0u)
                {
                    r = (WfOvIcs){ .rank = BUSTER_WF_ICS_C_BAD, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
                }
                else if (arg_npc == 2u)
                {
                    // (void*)0 null pointer constant -> object pointer is standard pointer conversion.
                    r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
                }
                else
                {
                    // Non-null void* -> T* is a C-only conversion, ranked below pointer-to-bool and above ellipsis.
                    r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 3u, .qual_bits = 0u, .is_ptr_conv = false };
                }
            }
            else if ((p_void && a_fn) || (a_void && p_fn))
            {
                // Function pointer <-> void* is a C extension worse than ellipsis.
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_C_BAD, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
            }
            else if (wf_type_same(eng, ca, cp))
            {
                // Same pointee type, discarding qualifiers (e.g. const int* -> int*).
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_C_BAD, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
            }
            else if (a_fn && p_fn && wf_type_compatible(eng, ca, cp))
            {
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_EXACT, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
            }
            else
            {
                // Incompatible pointer conversion: C_BAD during ranking (so `...` beats it and pairs are ambiguous),
                // refused if selected as sole match.
                r = (WfOvIcs){ .rank = BUSTER_WF_ICS_C_BAD, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false, .incompat_ptr = true };
            }
        }
    }
    else if (wf_type_is_pointer(a))
    {
        if (wf_ty_is_bool(pw))
        {
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 2u, .qual_bits = 0u, .is_ptr_conv = false };
        }
    }
    else if (wf_type_is_pointer(p))
    {
        if (arg_npc == 1u && wf_ov_is_integer_or_enum(eng, a))
        {
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
    }
    else if (wf_ty_is_vector(eng, aw) || wf_ty_is_vector(eng, pw))
    {
        if (wf_ty_is_vector(eng, aw) && wf_ty_is_vector(eng, pw) &&
            wf_type_byte_size(eng, aw) == wf_type_byte_size(eng, pw))
        {
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
    }
    else if (wf_ty_is_complex(eng, aw) || wf_ty_is_complex(eng, pw))
    {
        const bool acx = wf_ty_is_complex(eng, aw);
        const bool pcx = wf_ty_is_complex(eng, pw);
        if (acx && pcx)
        {
            const uint32_t ar = wf_ov_float_rank(eng, eng->structs[(aw & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].vec_elem_ty);
            const uint32_t pr = wf_ov_float_rank(eng, eng->structs[(pw & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].vec_elem_ty);
            const uint8_t rk = (ar < pr) ? (uint8_t)BUSTER_WF_ICS_PROMO : (uint8_t)BUSTER_WF_ICS_CONV;
            r = (WfOvIcs){ .rank = rk, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
        else if (acx && wf_ty_is_bool(pw))
        {
            // Complex -> _Bool has standard conversion sub-rank (same tier as complex->complex, beats complex->real).
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
        else if ((acx && (wf_ov_is_real_float(eng, p) || wf_ov_is_integer_or_enum(eng, p))) ||
                 (pcx && (wf_ov_is_real_float(eng, a) || wf_ov_is_integer_or_enum(eng, a))))
        {
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 2u, .qual_bits = 0u, .is_ptr_conv = false };
        }
    }
    else if ((aw & BUSTER_WF_TY_STRUCT) != 0u || (pw & BUSTER_WF_TY_STRUCT) != 0u)
    {
        // Distinct struct/union types have no implicit conversion.
    }
    else
    {
        // Real arithmetic (integer, enum, real floating).
        const bool a_flt = wf_ov_is_real_float(eng, a);
        const bool p_flt = wf_ov_is_real_float(eng, p);
        const bool a_enum = wf_type_kind(eng, a) == WF_ROW_ENUM;
        const bool p_enum = wf_type_kind(eng, p) == WF_ROW_ENUM;
        if (a_flt && p_flt)
        {
            const uint32_t ar = wf_ov_float_rank(eng, aw);
            const uint32_t pr = wf_ov_float_rank(eng, pw);
            // Clang C treats float->{double,long double,__float128} and double->{long double,__float128} as floating promotion.
            const bool is_promo = (ar < pr) && !(ar == 3u && pr == 4u);
            r = (WfOvIcs){ .rank = is_promo ? (uint8_t)BUSTER_WF_ICS_PROMO : (uint8_t)BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
        else if (!a_flt && !p_flt && !p_enum)
        {
            bool is_promo = false;
            if (a_enum)
            {
                const uint32_t uw = wf_enum_word_cold(eng, a.code & BUSTER_WF_TYPE_NUMBER_MASK);
                const uint32_t promo_w = (uw != 0u && wf_ty_size_log2(uw) < 2u) ? wf_ty_scalar(2u, false) : uw;
                is_promo = (promo_w != 0u && pw == promo_w && (p.code & BUSTER_WF_TYPE_MARK) == 0u);
            }
            else if ((wf_ty_is_bool(aw) || wf_ty_size_log2(aw) < 2u) && pw == wf_ty_scalar(2u, false) && (p.code & BUSTER_WF_TYPE_MARK) == 0u)
            {
                is_promo = true;
            }
            r = (WfOvIcs){ .rank = is_promo ? (uint8_t)BUSTER_WF_ICS_PROMO : (uint8_t)BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
        else
        {
            r = (WfOvIcs){ .rank = BUSTER_WF_ICS_CONV, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false };
        }
    }
    return r;
}

static int wf_ov_compare_ics(WfOvIcs a, WfOvIcs b)
{
    int cmp = 0;
    if (a.rank != b.rank)
    {
        cmp = a.rank < b.rank ? -1 : 1;
    }
    else if (a.sub != b.sub)
    {
        cmp = a.sub < b.sub ? -1 : 1;
    }
    else if (a.is_ptr_conv && b.is_ptr_conv &&
             ((a.rank == BUSTER_WF_ICS_EXACT && a.sub == 1u) || a.rank == BUSTER_WF_ICS_CONV))
    {
        const bool a_sub_b = (a.qual_bits & ~b.qual_bits) == 0u && a.qual_bits != b.qual_bits;
        const bool b_sub_a = (b.qual_bits & ~a.qual_bits) == 0u && a.qual_bits != b.qual_bits;
        cmp = a_sub_b ? -1 : (b_sub_a ? 1 : 0);
    }
    return cmp;
}

// Whether candidate a (with ICS array ia) is strictly better than candidate b (with ICS array ib) over nargs.
// Any candidate without a C-extension bad pointer conversion strictly beats one that needs one (Clang SemaOverload).
static bool wf_ov_cand_better(const WfOvIcs* ia, bool a_bad, const WfOvIcs* ib, bool b_bad, uint32_t nargs)
{
    bool better = false;
    if (a_bad != b_bad)
    {
        better = !a_bad;
    }
    else
    {
        bool any_better = false;
        bool any_worse = false;
        for (uint32_t i = 0u; i < nargs && !any_worse; i += 1u)
        {
            const int c = wf_ov_compare_ics(ia[i], ib[i]);
            if (c < 0)
            {
                any_better = true;
            }
            else if (c > 0)
            {
                any_worse = true;
            }
        }
        better = any_better && !any_worse;
    }
    return better;
}

// Check whether candidate C is visible under eng->ov_visible_limit (0 = live unrestricted; L > 0 means order < L).
static inline bool wf_ov_cand_visible(const WfEngine* eng, const WfOvSet* set, const WfOvCand* c)
{
    return set->scope_depth > 0u || eng->ov_visible_limit == 0u || c->order < eng->ov_visible_limit;
}

// Classify all nargs arguments against candidate C into out_ics[0..nargs). Returns true iff C is viable.
BUSTER_WF_COLD
static bool wf_ov_eval_cand_ics_cold(
    WfEngine* eng, const WfOverloadTable* t, const WfOvCand* c,
    const WfType* arg_types, const uint8_t* arg_npcs, uint32_t nargs,
    WfOvIcs* out_ics, bool* out_bad, bool* out_incompat)
{
    bool ok = c->is_variadic ? (nargs >= (uint32_t)c->nparams) : (nargs == (uint32_t)c->nparams);
    bool has_bad = false;
    bool incompat = false;
    for (uint32_t a = 0u; a < nargs && ok; a += 1u)
    {
        WfOvIcs one;
        if (a < (uint32_t)c->nparams)
        {
            one = wf_ov_classify_arg_cold(eng, arg_types[a], arg_npcs[a], t->params[c->param_off + a]);
            if (one.rank == BUSTER_WF_ICS_INVALID)
            {
                ok = false;
            }
            has_bad = has_bad || one.rank == BUSTER_WF_ICS_C_BAD;
            incompat = incompat || one.incompat_ptr;
        }
        else
        {
            one = (WfOvIcs){ .rank = BUSTER_WF_ICS_ELLIPSIS, .sub = 0u, .qual_bits = 0u, .is_ptr_conv = false, .incompat_ptr = false };
        }
        out_ics[a] = one;
    }
    *out_bad = has_bad;
    *out_incompat = incompat;
    return ok;
}

// Resolve a call `base_id(args)` with argument types and null-pointer-constant flags.
// Two-pass scan over the full candidate list with no fixed candidate cap and all nargs compared.
// Returns the winning cand_id, or 0 after calling wf_fail_cold / wf_fail_ident_cold.
BUSTER_WF_COLD
static uint32_t wf_ov_resolve_with_types_cold(
    WfEngine* eng, uint32_t base_id, const WfType* arg_types, const uint8_t* arg_npcs, uint32_t nargs)
{
    uint32_t winner = 0u;
    const uint32_t set_idx = wf_ov_set_of(eng, base_id);
    if (set_idx == 0u)
    {
        if (wf_ov_is_unavailable_cold(eng, base_id))
        {
            wf_fail_ident_cold(eng, base_id, " is unavailable");
        }
        else
        {
            winner = base_id;
        }
    }
    else
    {
        WfOverloadTable* const t = eng->overloads;
        const WfOvSet* const set = &t->sets[set_idx];
        const uint32_t cmp_n = nargs <= BUSTER_WF_MAX_PARAMS ? nargs : BUSTER_WF_MAX_PARAMS;
        WfOvIcs best_ics[BUSTER_WF_MAX_PARAMS];
        WfOvIcs cur_ics[BUSTER_WF_MAX_PARAMS];
        uint32_t best_ci = 0u;
        bool best_bad = false;
        bool best_incompat = false;

        // Pass 1: find a candidate that is not beaten by any later viable candidate.
        for (uint32_t ci = set->first_cand; ci != 0u; ci = t->cands[ci].next)
        {
            const WfOvCand* const c = &t->cands[ci];
            bool cur_bad = false;
            bool cur_incompat = false;
            if (wf_ov_cand_visible(eng, set, c) &&
                wf_ov_eval_cand_ics_cold(eng, t, c, arg_types, arg_npcs, cmp_n, cur_ics, &cur_bad, &cur_incompat))
            {
                if (best_ci == 0u || wf_ov_cand_better(cur_ics, cur_bad, best_ics, best_bad, cmp_n))
                {
                    best_ci = ci;
                    best_bad = cur_bad;
                    best_incompat = cur_incompat;
                    if (cmp_n != 0u)
                    {
                        memcpy(best_ics, cur_ics, (size_t)cmp_n * sizeof(WfOvIcs));
                    }
                }
            }
        }

        if (best_ci == 0u)
        {
            wf_fail_ident_cold(eng, base_id, ": no matching function for call");
        }
        else
        {
            // Pass 2: verify best_ci is strictly better than every other viable candidate.
            bool ambig = false;
            for (uint32_t ci = set->first_cand; ci != 0u && !ambig; ci = t->cands[ci].next)
            {
                const WfOvCand* const c = &t->cands[ci];
                bool cur_bad = false;
                bool ignored_incompat = false;
                if (ci != best_ci && wf_ov_cand_visible(eng, set, c) &&
                    wf_ov_eval_cand_ics_cold(eng, t, c, arg_types, arg_npcs, cmp_n, cur_ics, &cur_bad, &ignored_incompat))
                {
                    ambig = !wf_ov_cand_better(best_ics, best_bad, cur_ics, cur_bad, cmp_n);
                }
            }
            if (ambig)
            {
                wf_fail_ident_cold(eng, base_id, ": call to overloaded function is ambiguous");
            }
            else if (best_incompat)
            {
                wf_fail_ident_cold(eng, base_id, ": incompatible pointer type for call to overloaded function");
            }
            else if (t->cands[best_ci].is_unavailable)
            {
                wf_fail_ident_cold(eng, base_id, " is unavailable");
            }
            else
            {
                winner = t->cands[best_ci].cand_id;
            }
        }
    }
    return winner;
}

// Fast pre-filter before calling wf_const_is_null_cold: C17 6.6p6 forbids function calls, assignments,
// increment/decrement, statement expressions, and non-enumerator identifiers outside unevaluated operands.
// Avoids re-walking nested calls inside overload arguments (which otherwise makes f(f(...)) exponential).
BUSTER_WF_COLD
static bool wf_ov_arg_is_zero_ice_cold(WfEngine* eng, uint32_t as, uint32_t ae)
{
    bool is_zero = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    if (as + 1u == ae)
    {
        if (kinds[as] == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[as]];
            if (wf_bind_is_enum_const(b))
            {
                const uint32_t idx = wf_bind_enum_index(b);
                is_zero = idx < eng->enum_const_count && eng->enum_const_pool[idx] == 0u;
            }
            else if (wf_bind_is_imm(b))
            {
                is_zero = wf_val_disp(b) == 0;
            }
        }
    }
    else if (as + 1u < ae)
    {
        bool may = true;
        for (uint32_t q = as; q < ae && may; q += 1u)
        {
            const uint8_t k = kinds[q];
            if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF || k == WF_TOK_KW_GENERIC || k == WF_TOK_KW_TYPEOF)
            {
                if (q + 1u < ae && kinds[q + 1u] == WF_TOK_LPAREN)
                {
                    const uint32_t rp = wf_find_rparen_depth(kinds, tile->paren_depth, q + 2u, ae, tile->paren_depth[q + 1u]);
                    q = rp < ae ? rp : ae - 1u;
                }
            }
            else if (k == WF_TOK_IDENT)
            {
                const uint8_t prev = q > as ? kinds[q - 1u] : (uint8_t)WF_TOK_EOF;
                const bool tag_or_member = prev == WF_TOK_DOT || prev == WF_TOK_ARROW || prev == WF_TOK_KW_STRUCT ||
                                           prev == WF_TOK_KW_UNION || prev == WF_TOK_KW_ENUM;
                if (!tag_or_member)
                {
                    const WfBind b = eng->binds[datas[q]];
                    if (q + 1u < ae && kinds[q + 1u] == WF_TOK_LPAREN)
                    {
                        // Any call to a declared function or pointer cannot be an integer constant expression.
                        if (b != 0u)
                        {
                            may = false;
                        }
                    }
                    else if (!wf_bind_is_enum_const(b) && !wf_bind_is_imm(b) && wf_bind_sym_kind(b) != WF_SYM_TYPEDEF)
                    {
                        may = false;
                    }
                }
            }
            else if ((k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) || k == WF_TOK_INC || k == WF_TOK_DEC || k == WF_TOK_LBRACE)
            {
                may = false;
            }
        }
        if (may)
        {
            is_zero = wf_const_is_null_cold(eng, as, ae);
        }
    }
    return is_zero;
}

// Whether the call whose `(` is at LPAREN is the last one that was resolved. Then its arguments have been typed and convert to the parameters of the
// function that was picked, and nobody types them once more: that would double the work with each call around it.
BUSTER_WF_COLD
static bool wf_ov_call_is_picked_cold(const WfEngine* eng, uint32_t lparen)
{
    const WfOverloadTable* const t = eng->overloads;
    return t != NULL && t->picked_lparen == lparen && t->picked_kinds == eng->tile->kind && !eng->failed;
}

// Resolve a call `base_id(...)` whose `(` is at lparen inside eng->tile up to limit.
BUSTER_WF_COLD
static uint32_t wf_ov_resolve_direct_call_cold(WfEngine* eng, uint32_t base_id, uint32_t lparen, uint32_t limit)
{
    uint32_t winner = 0u;
    const uint32_t set_idx = wf_ov_set_of(eng, base_id);
    if (set_idx == 0u)
    {
        if (wf_ov_is_unavailable_cold(eng, base_id))
        {
            wf_fail_ident_cold(eng, base_id, " is unavailable");
        }
        else
        {
            winner = base_id;
        }
    }
    else
    {
        WfOverloadTable* const t = eng->overloads;
        const WfTile* const tile = eng->tile;
        const uint32_t slot = ((lparen * UINT32_C(2654435761)) ^ (base_id * UINT32_C(40503))) & BUSTER_WF_OV_CACHE_MASK;
        WfOvCallCacheEntry* const ce = &t->call_cache[slot];
        if (ce->gen == t->call_cache_gen && ce->tile_kinds == tile->kind && ce->tile_count == tile->count &&
            ce->base_id == base_id && ce->lparen == lparen && ce->ov_limit == eng->ov_visible_limit &&
            ce->cand_count == t->cand_count && ce->undo_count == eng->undo_count &&
            ce->cur_fn_id == eng->cur_fn_name_id && ce->winner != 0u)
        {
            winner = ce->winner;
        }
        else
        {
            const uint32_t rp = wf_find_rparen_depth(tile->kind, tile->paren_depth, lparen + 1u, limit, tile->paren_depth[lparen]);
            uint32_t cuts[BUSTER_WF_MAX_PARAMS + 1u];
            cuts[0] = lparen;
            uint32_t nargs = 0u;
            if (lparen + 1u < rp)
            {
                nargs = wf_call_cuts(eng, lparen, rp, cuts);
            }
            WfType arg_types[BUSTER_WF_MAX_PARAMS];
            uint8_t arg_npcs[BUSTER_WF_MAX_PARAMS];
            for (uint32_t a = 0u; a < nargs && !eng->failed; a += 1u)
            {
                const uint32_t as = cuts[a] + 1u;
                const uint32_t ae = cuts[a + 1u];
                const WfExprInfo xi = wf_infer_expr_type_cold(eng, as, ae, NULL);
                arg_types[a] = xi.type;
                uint8_t npc = 0u;
                if ((xi.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u)
                {
                    npc = wf_type_is_pointer(xi.type) ? 2u : 1u;
                }
                else if (wf_ov_is_integer_or_enum(eng, xi.type) && wf_ov_arg_is_zero_ice_cold(eng, as, ae))
                {
                    npc = 1u;
                }
                arg_npcs[a] = npc;
            }
            if (!eng->failed)
            {
                winner = wf_ov_resolve_with_types_cold(eng, base_id, arg_types, arg_npcs, nargs);
                if (winner != 0u && !eng->failed)
                {
                    *ce = (WfOvCallCacheEntry){
                        .tile_kinds = tile->kind,
                        .tile_count = tile->count,
                        .gen = t->call_cache_gen,
                        .base_id = base_id,
                        .lparen = lparen,
                        .ov_limit = eng->ov_visible_limit,
                        .cand_count = t->cand_count,
                        .undo_count = eng->undo_count,
                        .cur_fn_id = eng->cur_fn_name_id,
                        .winner = winner,
                    };
                }
            }
        }
        t->picked_kinds = winner != 0u ? tile->kind : NULL;
        t->picked_lparen = lparen;
    }
    return winner;
}

// Resolve taking the address of an overloaded function `base_id` against a target function-pointer type.
// If target_ty.word == 0 (or non-fnptr / _Atomic), succeeds only when there is exactly one visible candidate.
// When is_cast is true, an explicit cast to an unrelated function-pointer type also falls back to a sole visible candidate.
BUSTER_WF_COLD
static uint32_t wf_ov_resolve_addr_ex_cold(WfEngine* eng, uint32_t base_id, WfType target_ty, bool is_cast)
{
    uint32_t winner = 0u;
    const uint32_t set_idx = wf_ov_set_of(eng, base_id);
    if (set_idx == 0u)
    {
        if (wf_ov_is_unavailable_cold(eng, base_id))
        {
            wf_fail_ident_cold(eng, base_id, " is unavailable");
        }
        else
        {
            winner = base_id;
        }
    }
    else
    {
        WfOverloadTable* const t = eng->overloads;
        const WfOvSet* const set = &t->sets[set_idx];
        const WfType ct = wf_type_canonical(eng, target_ty);
        const bool has_fnptr = target_ty.word != 0u && !wf_ov_type_is_atomic(eng, target_ty) &&
                               wf_type_is_pointer(ct) && wf_ty_is_fn_type(wf_type_target(eng, ct).word);
        if (!has_fnptr)
        {
            uint32_t count = 0u;
            uint32_t single = 0u;
            for (uint32_t ci = set->first_cand; ci != 0u; ci = t->cands[ci].next)
            {
                if (wf_ov_cand_visible(eng, set, &t->cands[ci]))
                {
                    single = ci;
                    count += 1u;
                }
            }
            if (count == 1u)
            {
                if (t->cands[single].is_unavailable)
                {
                    wf_fail_ident_cold(eng, base_id, " is unavailable");
                }
                else
                {
                    winner = t->cands[single].cand_id;
                }
            }
            else
            {
                wf_fail_ident_cold(eng, base_id, ": address of overloaded function is ambiguous");
            }
        }
        else
        {
            const WfType fnt = wf_type_canonical(eng, wf_type_target(eng, ct));
            const uint32_t did = (fnt.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            const WfArrayInfo* const ai = &eng->arr_info[did];
            const bool target_open = ai->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE;
            const uint32_t sig_idx = ai->elem_stride;
            const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
            const uint32_t tnp = sig != NULL ? sig->nparams : 0u;
            const bool tvar = sig != NULL && wf_fn_sig_is_variadic(sig);
            const WfType tret = wf_type_plain(eng, wf_type_result(eng, fnt));
            const bool word_only_ret = fnt.code == 0u;
            uint32_t match_ci = 0u;
            uint32_t matches = 0u;
            uint32_t visible_cnt = 0u;
            uint32_t single_vis = 0u;
            for (uint32_t ci = set->first_cand; ci != 0u; ci = t->cands[ci].next)
            {
                const WfOvCand* const c = &t->cands[ci];
                if (!wf_ov_cand_visible(eng, set, c))
                {
                    continue;
                }
                single_vis = ci;
                visible_cnt += 1u;
                const WfType cret = wf_type_plain(eng, c->ret_type);
                bool ok = word_only_ret ? wf_type_compatible(eng, wf_type_of_word(cret.word), tret)
                                        : wf_type_compatible(eng, cret, tret);
                if (ok && !target_open)
                {
                    ok = (uint32_t)c->nparams == tnp && c->is_variadic == tvar;
                    for (uint32_t i = 0u; ok && i < tnp; i += 1u)
                    {
                        const WfType tp = wf_type_plain(eng, wf_param_word_full(eng, wf_fn_sig_param_word(eng, sig, i)));
                        ok = wf_type_same(eng, wf_type_plain(eng, t->params[c->param_off + i]), tp);
                    }
                }
                if (ok)
                {
                    match_ci = ci;
                    matches += 1u;
                }
            }
            if (matches == 0u && is_cast && visible_cnt == 1u)
            {
                match_ci = single_vis;
                matches = 1u;
            }
            if (matches == 1u)
            {
                if (t->cands[match_ci].is_unavailable)
                {
                    wf_fail_ident_cold(eng, base_id, " is unavailable");
                }
                else
                {
                    winner = t->cands[match_ci].cand_id;
                }
            }
            else if (matches > 1u)
            {
                wf_fail_ident_cold(eng, base_id, ": address of overloaded function is ambiguous");
            }
            else
            {
                wf_fail_ident_cold(eng, base_id, ": address of overloaded function does not match target type");
            }
        }
    }
    return winner;
}

BUSTER_WF_COLD
static uint32_t wf_ov_resolve_addr_cold(WfEngine* eng, uint32_t base_id, WfType target_ty)
{
    return wf_ov_resolve_addr_ex_cold(eng, base_id, target_ty, false);
}

// Resolve an overloaded function designator against target_ty and emit `LEA` into dst_reg.
BUSTER_WF_COLD
static WfVal wf_ov_emit_addr_ex_cold(WfEngine* eng, uint32_t base_id, WfType target_ty, uint8_t dst_reg, bool is_cast)
{
    uint32_t fn_id = wf_ov_resolve_addr_ex_cold(eng, base_id, target_ty, is_cast);
    WfVal result;
    if (fn_id != 0u && !eng->failed)
    {
        const WfBind b = eng->binds[fn_id];
        wf_check_half_float_fn(eng, fn_id);
        uint32_t sym_idx = eng->ident_sym_idx[fn_id];
        if (sym_idx == 0u)
        {
            sym_idx = wf_add_sym_id(eng, fn_id, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
            wf_set_ident_sym_idx(eng, fn_id, sym_idx);
        }
        eng->outside_fns += eng->syms[sym_idx].shndx == SHN_UNDEF ? 1u : 0u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, dst_reg, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
        result = wf_val_pack(dst_reg, 0u, wf_ty_fnptr_fn_bind_cold(eng, fn_id, b), 0);
    }
    else
    {
        result = wf_val_pack(dst_reg, 0u, wf_ty_ptr(wf_ty_void(), 0u), 0);
    }
    return result;
}

BUSTER_WF_COLD
static WfVal wf_ov_emit_addr_cold(WfEngine* eng, uint32_t base_id, WfType target_ty, uint8_t dst_reg)
{
    return wf_ov_emit_addr_ex_cold(eng, base_id, target_ty, dst_reg, false);
}
// ---------------------------------------------------------------------------

// Whether [p, end) contains a trailing __attribute__((overloadable/unavailable)) at top paren depth.
BUSTER_WF_COLD
static bool wf_trailing_has_ov_cold(const WfEngine* eng, uint32_t p, uint32_t end)
{
    bool found = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    while (!found && p < end)
    {
        if (kinds[p] == WF_TOK_KW_ATTRIBUTE && p + 2u < end && kinds[p + 1u] == WF_TOK_LPAREN && kinds[p + 2u] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_find_rparen_depth(kinds, pdepths, p + 2u, end, pdepths[p + 1u]);
            const uint8_t item_pd = pdepths[p + 3u];
            for (uint32_t q = p + 3u; !found && q < rp; q += 1u)
            {
                if (kinds[q] == WF_TOK_IDENT && pdepths[q] == item_pd)
                {
                    const uint32_t aid = datas[q];
                    const uint32_t ak = wf_attr_kind(wf_ident_ptr(eng, aid), eng->ident_str_len[aid]);
                    found = ak == WF_ATTR_OVERLOADABLE || ak == WF_ATTR_UNAVAILABLE;
                }
            }
            p = rp < end ? rp + 1u : end;
        }
        else if (kinds[p] == WF_TOK_KW_ASM && p + 1u < end && kinds[p + 1u] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_find_rparen_depth(kinds, pdepths, p + 2u, end, pdepths[p + 1u]);
            p = rp < end ? rp + 1u : end;
        }
        else if (kinds[p] == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else
        {
            break;
        }
    }
    return found;
}

// Parse trailing __attribute__ / __asm__ / __extension__ after a function's `)` without mutating orig_id's asm label.
BUSTER_WF_COLD
static uint32_t wf_ov_read_trailing_meta_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_asm_off, bool* out_has_asm)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    uint32_t asm_off = 0u;
    bool has_asm = false;
    while (p < limit)
    {
        if (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_EXTENSION)
        {
            wf_skip_attr_cold(eng, &p, limit, NULL);
        }
        else if (kinds[p] == WF_TOK_KW_ASM)
        {
            has_asm = true;
            const uint32_t lbl = wf_read_asm_label_cold(eng, &p, limit);
            if (lbl != 0u)
            {
                if (asm_off != 0u && strcmp((const char*)eng->str_pool + asm_off, (const char*)eng->str_pool + lbl) != 0)
                {
                    wf_fail_cold(eng, "function has conflicting asm labels");
                }
                asm_off = lbl;
            }
        }
        else
        {
            break;
        }
    }
    *out_asm_off = asm_off;
    *out_has_asm = has_asm;
    return p;
}

// Compare candidate C's parameter list with (params[0..nparams), is_variadic).
BUSTER_WF_COLD
static bool wf_ov_params_same_cold(
    WfEngine* eng, const WfOverloadTable* t, const WfOvCand* c, const WfType* params, uint32_t nparams, bool is_variadic)
{
    bool same = (uint32_t)c->nparams == nparams && c->is_variadic == is_variadic;
    for (uint32_t i = 0u; same && i < nparams; i += 1u)
    {
        same = wf_type_same(eng, wf_type_plain(eng, t->params[c->param_off + i]), wf_type_plain(eng, params[i]));
    }
    return same;
}

// Promote a pre-existing unmarked function `base_id` into candidate 0 of a new overload set `set_idx`.
BUSTER_WF_COLD
static void wf_ov_promote_existing_cold(WfEngine* eng, uint32_t base_id, uint32_t set_idx)
{
    WfOverloadTable* const t = eng->overloads;
    WfOvSet* const set = &t->sets[set_idx];
    if (eng->fn_proto_idx[base_id] != 0u)
    {
        wf_materialize_fn_proto_cold(eng, base_id);
    }
    const WfBind old_b = eng->binds[base_id];
    const WfTypeCode old_ex = eng->ident_ty_extra[base_id];
    const uint32_t old_sym = eng->ident_sym_idx[base_id];
    const uint32_t old_asm = eng->ident_asm_off[base_id];
    const uint32_t label_off = old_asm != 0u ? old_asm : wf_pool_label_cold(eng, wf_ident_ptr(eng, base_id), eng->ident_str_len[base_id]);
    const uint32_t cand0_id = wf_alloc_synth_ident_cold(eng, label_off);
    if (cand0_id != 0u && t->cand_count < BUSTER_WF_MAX_OV_CANDS)
    {
        // Extract old parameter types from old_b.
        WfType ptys[BUSTER_WF_MAX_PARAMS];
        uint32_t np = 0u;
        bool is_var = false;
        const uint32_t sidx = wf_bind_fn_call_sig(old_b);
        if (sidx != 0u && sidx <= eng->fn_sig_count)
        {
            const WfFnSig* const sig = &eng->fn_sigs[sidx];
            np = sig->nparams;
            is_var = wf_fn_sig_is_variadic(sig);
            for (uint32_t i = 0u; i < np; i += 1u)
            {
                ptys[i] = wf_type_plain(eng, wf_param_word_full(eng, wf_fn_sig_param_word(eng, sig, i)));
            }
        }
        else if (wf_bind_fn_has_plain_sig(old_b))
        {
            const uint32_t off = wf_bind_fn_plain_off(old_b);
            np = wf_bind_fn_plain_nparams(old_b);
            for (uint32_t i = 0u; i < np; i += 1u)
            {
                ptys[i] = wf_type_plain(eng, wf_param_word_full(eng, eng->fn_sig_ext_words[off + i]));
            }
        }
        if (t->param_used + np > BUSTER_WF_MAX_OV_PARAMS)
        {
            wf_fail_cold(eng, "overload parameter table capacity exceeded");
        }
        else
        {
            const uint32_t poff = t->param_used;
            for (uint32_t i = 0u; i < np; i += 1u)
            {
                t->params[poff + i] = ptys[i];
            }
            t->param_used = poff + np;

            // Transfer binding, symbol, linkage/visibility, target(...), deferred inline, queued fn, fn_align, and opt store ownership to cand0_id.
            const uint32_t old_link = wf_ident_link(eng, base_id);
            const uint8_t old_tb = wf_fn_target_of(eng, base_id);
            wf_set_bind(eng, cand0_id, old_b);
            wf_set_ty_extra(eng, cand0_id, old_ex & BUSTER_WF_TYPE_CODE_MASK);
            if (old_link != 0u)
            {
                wf_note_ident_link(eng, cand0_id, old_link);
            }
            wf_set_ty_extra_full(eng, base_id, 0u);
            if (old_tb != 0u)
            {
                wf_note_fn_target_cold(eng, cand0_id, old_tb);
                eng->fn_target_bits[base_id] = 0u;
            }
            if (old_sym != 0u)
            {
                wf_set_ident_sym_idx(eng, cand0_id, old_sym);
                wf_set_ident_sym_idx(eng, base_id, 0u);
            }
            if (old_asm != 0u)
            {
                wf_set_asm_off(eng, base_id, 0u);
            }
            for (uint32_t i = 0u; i < eng->fn_align_count; i += 1u)
            {
                if (eng->fn_align_ids[i] == base_id)
                {
                    eng->fn_align_ids[i] = cand0_id;
                }
            }
            for (uint32_t i = 0u; i < eng->sec_obj_count; i += 1u)
            {
                if (eng->sec_objs[i].by_sym == 0u && eng->sec_objs[i].id == base_id)
                {
                    eng->sec_objs[i].id = cand0_id;
                }
            }
            for (uint32_t i = 0u; i < eng->init_fn_count; i += 1u)
            {
                if (eng->init_fns[i].name_id == base_id)
                {
                    eng->init_fns[i].name_id = cand0_id;
                }
            }
            for (uint32_t i = 0u; i < eng->sym_alias_count; i += 1u)
            {
                if (eng->sym_aliases[i].alias_id == base_id)
                {
                    eng->sym_aliases[i].alias_id = cand0_id;
                }
            }
            WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
            for (uint32_t i = 0u; defs != NULL && i < eng->inl_def_count; i += 1u)
            {
                if (defs[i].name_id == base_id)
                {
                    defs[i].name_id = cand0_id;
                }
            }
            wf_ai_rename_fn_cold(eng, base_id, cand0_id);
            for (uint32_t i = 0u; i < eng->qfn_count; i += 1u)
            {
                if (eng->qfn[i].name_id == base_id)
                {
                    eng->qfn[i].name_id = cand0_id;
                }
            }
            bool was_defined = old_sym != 0u && eng->syms[old_sym].shndx == BUSTER_WF_SH_TEXT;
            for (uint32_t i = 0u; !was_defined && defs != NULL && i < eng->inl_def_count; i += 1u)
            {
                was_defined = defs[i].name_id == cand0_id;
            }
#if BUSTER_WF_OPT
            if (wf_opt_rename_fn_cold(eng, base_id, cand0_id))
            {
                was_defined = true;
            }
#endif
            const bool was_unavail = wf_ov_is_unavailable_cold(eng, base_id);
            const uint32_t ci = ++t->cand_count;
            t->cands[ci] = (WfOvCand){
                .next = 0u,
                .cand_id = cand0_id,
                .order = 0u,
                .ret_type = wf_type_make(wf_val_type(old_b), old_ex & BUSTER_WF_TYPE_CODE_MASK),
                .param_off = poff,
                .nparams = (uint16_t)np,
                .is_variadic = is_var,
                .is_overloadable = false,
                .is_unavailable = was_unavail,
                .is_static = wf_bind_fn_is_static(old_b),
                .is_defined = was_defined,
                .has_asm_label = old_asm != 0u,
            };
            set->first_cand = ci;
            set->last_cand = ci;
            set->unmarked_cand = ci;
        }
    }
}

// Register an overloadable declaration/definition (or an unmarked declaration joining an active overload set).
// Returns the synthetic cand_id to declare/define under, or 0 on failure.
BUSTER_WF_COLD
static uint32_t wf_register_overload_cold(
    WfEngine* eng, uint32_t base_id, WfType ret_type, const uint32_t* param_ptys, const uint32_t* param_pids,
    uint32_t nparams, bool is_variadic, bool is_open, bool has_overloadable, bool has_unavailable,
    bool is_static, bool is_def, uint32_t asm_label, uint32_t decl_at, uint32_t brace_depth)
{
    uint32_t cand_id = 0u;
    WfOverloadTable* const t = wf_overload_ensure_cold(eng);
    if (t != NULL && !eng->failed)
    {
        if (has_overloadable && is_open)
        {
            wf_fail_ident_cold(eng, base_id, ": 'overloadable' function must have a prototype");
        }
        else
        {
            WfType params[BUSTER_WF_MAX_PARAMS];
            for (uint32_t i = 0u; i < nparams; i += 1u)
            {
                const WfTypeCode pc = param_pids != NULL ? (WfTypeCode)(param_pids[i] >> BUSTER_WF_PARAM_CODE_SHIFT) : 0u;
                params[i] = wf_type_plain(eng, wf_type_make(param_ptys[i], pc));
            }

            const uint32_t cur_scope = eng->local_scope_depth;
            uint32_t set_idx = wf_ov_set_of(eng, base_id);
            const bool need_new_set = (set_idx == 0u) || (t->sets[set_idx].scope_depth != cur_scope) ||
                                      (cur_scope > 0u && t->sets[set_idx].brace_depth != brace_depth);
            if (need_new_set)
            {
                if (t->set_count >= BUSTER_WF_MAX_OV_SETS)
                {
                    wf_fail_cold(eng, "overload set capacity exceeded");
                }
                else
                {
                    const uint32_t outer_set = set_idx;
                    const WfBind existing = eng->binds[base_id];
                    const bool existing_same_scope = (cur_scope == 0u && existing != 0u);
                    if (existing_same_scope && wf_bind_sym_kind(existing) != WF_SYM_FUNC)
                    {
                        wf_fail_ident_cold(eng, base_id, " redeclared as different kind of symbol");
                    }
                    else
                    {
                        set_idx = ++t->set_count;
                        const uint32_t umark = cur_scope > 0u ? eng->undo_count : 0u;
                        const uint32_t stamp = cur_scope > 0u ? (decl_at + 1u) : 0u;
                        t->sets[set_idx] = (WfOvSet){
                            .base_id = base_id,
                            .first_cand = 0u,
                            .last_cand = 0u,
                            .unmarked_cand = 0u,
                            .scope_depth = cur_scope,
                            .brace_depth = brace_depth,
                            .undo_mark = umark,
                            .decl_at = stamp,
                            .outer_set = outer_set,
                        };
                        if (existing_same_scope && !wf_bind_fn_is_overload(existing))
                        {
                            wf_ov_promote_existing_cold(eng, base_id, set_idx);
                        }
                        wf_ov_set_bind_slot_cold(eng, base_id, (uint16_t)set_idx);
                        const WfBind sentinel = wf_bind_func(wf_ty_scalar(2u, false), BUSTER_WF_FUNC_OVERLOAD_SIG, true, 0u);
                        if (cur_scope == 0u)
                        {
                            wf_set_bind(eng, base_id, sentinel);
                        }
                        else
                        {
                            wf_bind_push(eng, base_id, sentinel, 0u);
                            if (eng->undo_count > umark)
                            {
                                eng->undo_at[umark] = stamp;
                            }
                        }
                    }
                }
            }

            if (!eng->failed)
            {
                WfOvSet* const set = &t->sets[set_idx];
                uint32_t match_ci = 0u;
                for (uint32_t ci = set->first_cand; match_ci == 0u && ci != 0u; ci = t->cands[ci].next)
                {
                    if (wf_ov_params_same_cold(eng, t, &t->cands[ci], params, nparams, is_variadic))
                    {
                        match_ci = ci;
                    }
                }
                if (match_ci != 0u)
                {
                    WfOvCand* const c = &t->cands[match_ci];
                    if (c->is_overloadable && !has_overloadable)
                    {
                        wf_fail_ident_cold(eng, base_id, ": redeclaration must have the 'overloadable' attribute");
                    }
                    else if (!c->is_overloadable && has_overloadable)
                    {
                        wf_fail_ident_cold(eng, base_id, ": redeclaration must not have the 'overloadable' attribute");
                    }
                    else if (!wf_type_compatible(eng, wf_type_plain(eng, c->ret_type), wf_type_plain(eng, ret_type)))
                    {
                        wf_fail_ident_cold(eng, base_id, ": conflicting types for overloaded function");
                    }
                    else if (is_def && c->is_defined)
                    {
                        wf_fail_ident_cold(eng, base_id, ": redefinition of overloaded function");
                    }
                    else
                    {
                        c->is_defined = c->is_defined || is_def;
                        c->is_unavailable = c->is_unavailable || has_unavailable;
                        if (asm_label != 0u)
                        {
                            const uint32_t prev = eng->ident_asm_off[c->cand_id];
                            if (c->has_asm_label && prev != 0u &&
                                strcmp((const char*)eng->str_pool + prev, (const char*)eng->str_pool + asm_label) != 0)
                            {
                                wf_fail_ident_cold(eng, base_id, " has a conflicting asm label");
                            }
                            else
                            {
                                wf_set_asm_off(eng, c->cand_id, asm_label);
                                c->has_asm_label = true;
                            }
                        }
                        cand_id = c->cand_id;
                    }
                }
                else if (!has_overloadable && set->unmarked_cand != 0u)
                {
                    wf_fail_ident_cold(eng, base_id, ": at most one overload for a given name may lack the 'overloadable' attribute");
                }
                else if (t->cand_count >= BUSTER_WF_MAX_OV_CANDS || t->param_used + nparams > BUSTER_WF_MAX_OV_PARAMS)
                {
                    wf_fail_cold(eng, "overload candidate table capacity exceeded");
                }
                else
                {
                    if (eng->qfn_count != 0u)
                    {
                        wf_flush_queued_fns(eng);
                    }
                    uint32_t sym_off = asm_label;
                    if (sym_off == 0u)
                    {
                        sym_off = has_overloadable
                                      ? wf_mangle_overload_cold(eng, base_id, is_static, params, nparams, is_variadic)
                                      : wf_pool_label_cold(eng, wf_ident_ptr(eng, base_id), eng->ident_str_len[base_id]);
                    }
                    cand_id = wf_alloc_synth_ident_cold(eng, sym_off);
                    if (cand_id != 0u)
                    {
                        const uint32_t poff = t->param_used;
                        for (uint32_t i = 0u; i < nparams; i += 1u)
                        {
                            t->params[poff + i] = params[i];
                        }
                        t->param_used = poff + nparams;
                        const uint32_t ci = ++t->cand_count;
                        t->cands[ci] = (WfOvCand){
                            .next = 0u,
                            .cand_id = cand_id,
                            .order = ci,
                            .ret_type = ret_type,
                            .param_off = poff,
                            .nparams = (uint16_t)nparams,
                            .is_variadic = is_variadic,
                            .is_overloadable = has_overloadable,
                            .is_unavailable = has_unavailable,
                            .is_static = is_static,
                            .is_defined = is_def,
                            .has_asm_label = asm_label != 0u,
                        };
                        if (set->first_cand == 0u)
                        {
                            set->first_cand = ci;
                        }
                        else
                        {
                            t->cands[set->last_cand].next = ci;
                        }
                        set->last_cand = ci;
                        if (!has_overloadable)
                        {
                            set->unmarked_cand = ci;
                        }
                    }
                }
            }
        }
    }
    return cand_id;
}

// Whether tok_i is an overloaded function name wrapped only in balanced parens and at most one unary `&`
// directly followed by a call `(`, e.g. `(f)(args)`, `(&f)(args)`, `(&(f))(args)`.
// `(*f)(args)` is rejected by clang and therefore returns 0 here.
// Returns the index of the call's `(`, or 0 if tok_i is not in callee position.
BUSTER_WF_COLD
static uint32_t wf_ov_paren_call_lparen_cold(const WfEngine* eng, uint32_t tok_i, uint32_t limit)
{
    uint32_t call_lp = 0u;
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t lo = tok_i;
    uint32_t hi = tok_i + 1u;
    bool saw_amp = false;
    for (;;)
    {
        if (!saw_amp && lo > 0u && kinds[lo - 1u] == WF_TOK_AMP)
        {
            lo -= 1u;
            saw_amp = true;
        }
        if (lo > 0u && hi < limit && kinds[lo - 1u] == WF_TOK_LPAREN && kinds[hi] == WF_TOK_RPAREN)
        {
            const bool is_arg_list = lo >= 2u && (kinds[lo - 2u] == WF_TOK_IDENT || kinds[lo - 2u] == WF_TOK_RPAREN ||
                                                  kinds[lo - 2u] == WF_TOK_RBRACKET || kinds[lo - 2u] == WF_TOK_INC ||
                                                  kinds[lo - 2u] == WF_TOK_DEC);
            if (!is_arg_list)
            {
                lo -= 1u;
                hi += 1u;
                continue;
            }
        }
        break;
    }
    if (hi < limit && kinds[hi] == WF_TOK_LPAREN)
    {
        call_lp = hi;
    }
    return call_lp;
}
