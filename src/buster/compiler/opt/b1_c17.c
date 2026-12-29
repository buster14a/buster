// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 shared C17 token-level declaration, type, sizeof/offsetof,
// static-local global, and fast identifier resolution helpers (#5520, #5523 Opt-2.2).
// Shared verbatim by both B1 bake-off arms so both arms enforce identical C17 semantics.
#pragma once

// ---------------------------------------------------------------------------
// 2. Non-Emitting Balanced Token Skippers & C17 Type / Declarator Parsers
// ---------------------------------------------------------------------------

static uint32_t wf_b1d_skip_balanced(const uint8_t* kinds, uint32_t p, uint32_t limit, uint8_t open_k, uint8_t close_k)
{
    uint32_t d = 0u;
    while (p < limit)
    {
        const uint8_t k = kinds[p++];
        if (k == open_k)
        {
            d += 1u;
        }
        else if (k == close_k)
        {
            if (d <= 1u)
            {
                break;
            }
            d -= 1u;
        }
    }
    return p;
}

static uint32_t wf_b1d_skip_attrs(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            }
        }
        else if (k == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else
        {
            break;
        }
    }
    return p;
}

// The alignment that the aligned attribute whose name is at *POS, or the _Alignas there, asks for goes into fc->decl_align,
// and *POS to the last token of it.
BUSTER_WF_COLD
static void wf_b1d_requested_align(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t* pos, uint32_t limit)
{
    WfEngine* const eng = fc->eng;
    const uint32_t req = eng->decl_req_align;
    const uint32_t attr = eng->decl_attr_align;
    uint32_t want = 0u;
    if (kinds[*pos] == WF_TOK_KW_ALIGNAS)
    {
        uint32_t end = *pos;
        wf_skip_attr_cold(eng, &end, wf_b1d_skip_balanced(kinds, *pos + 1u, limit, WF_TOK_LPAREN, WF_TOK_RPAREN), &want);
        *pos = end - 1u;
    }
    else
    {
        *pos = wf_attr_aligned_cold(eng, *pos, limit, &want);
    }
    eng->decl_req_align = req;
    eng->decl_attr_align = attr;
    fc->decl_align = want > fc->decl_align ? want : fc->decl_align;
}

// wf_b1d_skip_attrs for a declaration: the attributes that change what is declared, such as mode, vector_size and cleanup,
// make B1 refuse the function; -O0 reads them. What aligned and _Alignas ask for goes into fc->decl_align.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1d_decl_attrs(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit)
{
    static const char* const harmless[] = { "unused", "maybe_unused", "used",     "uninitialized", "nonstring", "noinline", "cold",
                                            "hot",    "nothrow",      "noreturn", "format",        "nonnull",   "deprecated",
                                            "fallthrough" };
    const uint32_t end = wf_b1d_skip_attrs(kinds, p, limit);
    for (uint32_t q = p; q < end && wf_b1_ok(fc); q += 1u)
    {
        bool plain = true;
        if ((kinds[q] == WF_TOK_KW_ATTRIBUTE || kinds[q] == WF_TOK_KW_ALIGNAS) && kinds[q + 1u] != WF_TOK_LPAREN)
        {
            wf_b1_invalid(fc->eng, "__attribute__ or _Alignas without parentheses");
        }
        if (kinds[q] == WF_TOK_KW_EXTENSION)
        {
            wf_b1_invalid(fc->eng, "__extension__ in a declarator");
        }
        if (kinds[q] == WF_TOK_KW_ALIGNAS)
        {
            wf_b1d_requested_align(fc, kinds, &q, end);
        }
        else if (kinds[q] == WF_TOK_IDENT && (kinds[q - 1u] == WF_TOK_LPAREN || kinds[q - 1u] == WF_TOK_COMMA))
        {
            const uint8_t* s = wf_ident_ptr(fc->eng, datas[q]);
            uint32_t len = fc->eng->ident_str_len[datas[q]];
            const bool wrapped = len > 4u && s[0] == '_' && s[1] == '_' && s[len - 1u] == '_' && s[len - 2u] == '_';
            s += wrapped ? 2u : 0u;
            len -= wrapped ? 4u : 0u;
            plain = len == 7u && memcmp(s, "aligned", 7u) == 0;
            if (plain)
            {
                wf_b1d_requested_align(fc, kinds, &q, end);
            }
            for (uint32_t k = 0u; k < sizeof(harmless) / sizeof(harmless[0]) && !plain; k += 1u)
            {
                plain = strlen(harmless[k]) == len && memcmp(harmless[k], s, len) == 0;
            }
            if (plain && q + 1u < end && kinds[q + 1u] == WF_TOK_LPAREN)
            {
                q = wf_b1d_skip_balanced(kinds, q + 1u, end, WF_TOK_LPAREN, WF_TOK_RPAREN) - 1u;
            }
        }
        if (!plain)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local declaration's attribute");
        }
    }
    return end;
}

static inline bool wf_b1d_is_local_ident(const WfB1ModuleCtx* mc, uint32_t id)
{
    return id != 0u && id < mc->ident_cap && (mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u;
}

static inline bool wf_b1d_is_typedef_name(const WfB1FnCtx* fc, uint32_t id)
{
    return id != 0u && id <= fc->eng->ident_count && !wf_b1d_is_local_ident(fc->mc, id) &&
           wf_bind_sym_kind(fc->eng->binds[id]) == WF_SYM_TYPEDEF;
}

static inline bool wf_b1d_is_type_kw(uint8_t k)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_ENUM) ||
           k == WF_TOK_KW_CONST || k == WF_TOK_KW_VOLATILE || k == WF_TOK_KW_RESTRICT ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_DOUBLE) ||
           k == WF_TOK_KW_INT128 || k == WF_TOK_KW_COMPLEX || k == WF_TOK_KW_TYPEOF || k == WF_TOK_KW_FLOAT128;
}

static inline bool wf_b1d_is_decl_spec_kw(uint8_t k)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_RESTRICT) ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_REGISTER) ||
           (k >= WF_TOK_KW_INT128 && k <= WF_TOK_KW_TYPEOF) ||
           k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_FLOAT128;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_is_type_start_tok(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit)
{
    bool yes = false;
    p = wf_b1d_skip_attrs(kinds, p, limit);
    if (p < limit)
    {
        const uint8_t k = kinds[p];
        if (wf_b1d_is_type_kw(k) || wf_tok_is_atomic_kw(k, datas[p]))
        {
            yes = true;
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[p];
            if (fc->opt != NULL && id == fc->opt->id_atomic && id != 0u)
            {
                yes = true;
            }
            else if (wf_b1d_is_typedef_name(fc, id))
            {
                yes = true;
            }
        }
    }
    return yes;
}

static inline bool wf_b1d_is_decl_stmt_start(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit)
{
    bool yes = false;
    if (p < limit && kinds[p] == WF_TOK_KW_EXTENSION)
    {
        p += 1u;
    }
    if (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_IDENT && p + 1u < limit && kinds[p + 1u] == WF_TOK_COLON)
        {
            yes = false; // Label statement `T: ...`, even if T is a typedef!
        }
        else if (wf_b1d_is_decl_spec_kw(k))
        {
            yes = true;
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[p];
            if (fc->opt != NULL && id == fc->opt->id_atomic && id != 0u)
            {
                yes = true;
            }
            else if (wf_b1d_is_typedef_name(fc, id))
            {
                yes = true;
            }
        }
    }
    return yes;
}

// wf_type_qualify's qualifiers of BUSTER_WF_OPT_Q_*.
static inline uint32_t wf_b1d_quals(uint8_t quals)
{
    return ((quals & BUSTER_WF_OPT_Q_CONST) != 0u ? BUSTER_WF_TYPE_CONST : 0u) | ((quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u ? BUSTER_WF_TYPE_VOLATILE : 0u) |
           ((quals & BUSTER_WF_OPT_Q_RESTRICT) != 0u ? BUSTER_WF_TYPE_RESTRICT : 0u) | ((quals & BUSTER_WF_OPT_Q_ATOMIC) != 0u ? BUSTER_WF_TYPE_ATOMIC : 0u);
}

// The optimizer's type of T if something in it is volatile, or else 0. The atomic part is in the type's word.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1d_volatile_opt_type(WfB1FnCtx* fc, WfType t)
{
    WfEngine* const eng = fc->eng;
    WfOptCtx* const opt = fc->opt;
    uint32_t counts[16]; // from the outside in: an array's elements, or UINT32_MAX for a pointer, whose qualifiers are in QUALS
    uint8_t quals[16];
    const uint32_t most = (uint32_t)(sizeof(counts) / sizeof(counts[0]));
    uint32_t depth = 0u;
    bool is_volatile = false;
    bool more = true;
    while (more)
    {
        // An array's qualifiers are its elements'.
        const bool array = wf_type_is_array(t);
        const WfTypeCode own = array ? 0u : wf_type_own_quals(eng, t.code);
        quals[depth] = (uint8_t)(((own & BUSTER_WF_TYPE_CONST) != 0u ? BUSTER_WF_OPT_Q_CONST : 0u) | ((own & BUSTER_WF_TYPE_VOLATILE) != 0u ? BUSTER_WF_OPT_Q_VOLATILE : 0u));
        const uint32_t count = array ? eng->arr_info[wf_ty_arr_id(t.word)].elem_count : UINT32_MAX;
        counts[depth] = array && wf_count_varies(count) ? 0u : count;
        is_volatile |= (own & BUSTER_WF_TYPE_VOLATILE) != 0u;
        more = (array || wf_type_is_pointer(t)) && depth + 1u < most;
        if (more)
        {
            t = wf_type_target(eng, t);
            depth += 1u;
        }
    }
    uint32_t type = 0u;
    if (opt != NULL && is_volatile && !wf_ty_is_fn_type(t.word))
    {
        type = wf_opt_type_from_wftype(eng, opt, wf_ty_strip_atomic(t.word));
        type = wf_opt_add_quals(opt, type, quals[depth], BUSTER_WF_OPT_TF_MAY_ALIAS, 0u);
        while (depth > 0u)
        {
            depth -= 1u;
            type = counts[depth] != UINT32_MAX ? wf_opt_make_array(opt, type, counts[depth]) : wf_opt_make_ptr(opt, type, quals[depth], 0u, 0u);
        }
    }
    return type;
}

typedef struct WfB1dDeclSpec WfB1dDeclSpec;
struct WfB1dDeclSpec
{
    uint32_t wf_ty;
    uint32_t opt_ty;
    WfTypeCode code; // the type's
    uint8_t quals;
    bool is_static;
    bool is_extern;
    bool is_typedef;
    bool is_inline;
    bool is_complex;
    bool is_thread_local;
    bool is_auto;
    bool is_register;
    bool is_noreturn;
    bool seen;
    bool typed; // a type is among them, or __auto_type
};

// Refuses the type WTY, which the engine's readers found, if it has a variable size: only -O0 makes the code for one (#5560).
BUSTER_WF_COLD
static void wf_b1_refuse_varying(WfB1FnCtx* fc, uint32_t wty)
{
    if (wf_ty_varies_cold(fc->eng, wty, false) && wf_b1_ok(fc))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variably modified type");
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1dDeclSpec wf_b1d_parse_decl_spec(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                            uint32_t* pos_io, uint32_t limit)
{
    WfB1dDeclSpec ds;
    memset(&ds, 0, sizeof(ds));
    uint32_t p = *pos_io;
    WfEngine* const eng = fc->eng;
    WfOptCtx* const opt = fc->opt;

    bool saw_void = false;
    bool saw_bool = false;
    bool saw_char = false;
    bool saw_short = false;
    bool saw_int = false;
    bool saw_float = false;
    bool saw_double = false;
    bool saw_i128 = false;
    bool saw_signed = false;
    bool saw_unsigned = false;
    uint32_t long_cnt = 0u;
    uint32_t bases = 0u; // the words that name a type by themselves, `int` apart
    uint32_t ints = 0u;
    uint32_t signs = 0u;
    uint32_t shorts = 0u;
    bool has_explicit_ty = false;
    bool saw_auto = false;

    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_CONST)
        {
            ds.quals |= BUSTER_WF_OPT_Q_CONST;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_RESTRICT)
        {
            ds.quals |= BUSTER_WF_OPT_Q_RESTRICT;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_STATIC)
        {
            ds.is_static = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_EXTERN)
        {
            ds.is_extern = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_TYPEDEF)
        {
            ds.is_typedef = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INLINE)
        {
            ds.is_inline = true;
            ds.seen = true;
            p += 1u;
        }
        else if ((k == WF_TOK_KW_AUTO && !wf_tok_is_atomic_kw(k, datas[p])) || k == WF_TOK_KW_REGISTER || k == WF_TOK_KW_EXTENSION ||
                 k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL)
        {
            ds.is_thread_local = ds.is_thread_local || k == WF_TOK_KW_THREAD_LOCAL;
            ds.is_auto = ds.is_auto || (k == WF_TOK_KW_AUTO && !wf_tok_is_atomic_kw(k, datas[p]));
            ds.is_register = ds.is_register || k == WF_TOK_KW_REGISTER;
            ds.is_noreturn = ds.is_noreturn || k == WF_TOK_KW_NORETURN;
            saw_auto = saw_auto || k == WF_TOK_KW_AUTO;
            ds.seen = ds.seen || k != WF_TOK_KW_EXTENSION; // which starts an expression, too
            p += 1u;
        }
        else if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            ds.seen = true;
            p = wf_b1d_decl_attrs(fc, kinds, datas, p, limit);
        }
        else if (wf_tok_is_atomic_kw(k, datas[p]) ||
                 (k == WF_TOK_IDENT && opt != NULL && datas[p] == opt->id_atomic && opt->id_atomic != 0u))
        {
            ds.quals |= BUSTER_WF_OPT_Q_ATOMIC;
            ds.seen = true;
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                uint32_t after = p - 1u;
                WfType named = { 0 };
                if (wf_parse_atomic_type_spec_cold(eng, &after, limit, wf_walk_type(), &named))
                {
                    ds.wf_ty = named.word;
                    ds.code = named.code;
                    has_explicit_ty = true;
                    p = after;
                }
                else
                {
                    wf_b1_invalid(eng, "_Atomic() with something else than a type name");
                }
            }
        }
        else if (k == WF_TOK_KW_COMPLEX)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a _Complex type");
            ds.is_complex = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_VOID)
        {
            saw_void = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_BOOL)
        {
            saw_bool = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_CHAR)
        {
            saw_char = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SHORT)
        {
            saw_short = true;
            shorts += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT)
        {
            saw_int = true;
            ints += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_LONG)
        {
            long_cnt += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_FLOAT)
        {
            saw_float = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_DOUBLE)
        {
            saw_double = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_FLOAT128 && !has_explicit_ty)
        {
            ds.wf_ty = wf_ty_float128();
            has_explicit_ty = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT128)
        {
            saw_i128 = true;
            bases += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SIGNED)
        {
            saw_signed = true;
            signs += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_UNSIGNED)
        {
            saw_unsigned = true;
            signs += 1u;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION)
        {
            uint32_t sid = 0u;
            if (p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                (p + 2u >= limit || (kinds[p + 2u] != WF_TOK_LBRACE && kinds[p + 2u] != WF_TOK_SEMI)) &&
                datas[p + 1u] <= eng->ident_count && wf_tag_struct_sid(eng, datas[p + 1u]) != 0u)
            {
                // Most of them name a type that is known. `struct T;` declares another one in its own scope (C17 6.7.2.3p7, #6299).
                sid = wf_tag_struct_sid(eng, datas[p + 1u]);
                wf_check_tag(eng, datas[p + 1u], eng->tag_struct_id[datas[p + 1u]], k == WF_TOK_KW_UNION ? BUSTER_WF_TAG_UNION_BIT : 0u);
                p += 2u;
            }
            else
            {
                p += 1u;
                sid = wf_parse_struct_spec_cold(eng, &p, limit, k == WF_TOK_KW_UNION);
            }
            if (sid == 0u)
            {
                wf_b1_invalid(eng, "expected a struct's or a union's tag or members");
            }
            const uint32_t st_ty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            ds.wf_ty = st_ty;
            if (opt != NULL && (opt->cfg.strict_aliasing || ds.quals != 0u))
            {
                if (sid != 0u && sid < opt->struct_meta_cap && opt->struct_meta[sid].opt_ty != 0u)
                {
                    ds.opt_ty = opt->struct_meta[sid].opt_ty;
                }
                else
                {
                    ds.opt_ty = wf_opt_type_from_wftype(eng, opt, st_ty);
                }
            }
            has_explicit_ty = true;
            bases += 1u;
            ds.seen = true;
        }
        else if (k == WF_TOK_KW_ENUM)
        {
            if (BUSTER_UNLIKELY(p + 2u < limit && kinds[p + 1u] == WF_TOK_IDENT && (kinds[p + 2u] == WF_TOK_IDENT || kinds[p + 2u] == WF_TOK_RPAREN) &&
                                wf_opt_changes_later(eng, datas[p + 1u]) &&
                                eng->tag_struct_id[datas[p + 1u]] == 0u))
            {
                wf_b1_error(eng, "an enumeration that is declared later");
            }
            p += 1u;
            const WfType enumerated = wf_parse_enum_body_cold(eng, &p, limit);
            ds.wf_ty = enumerated.word;
            ds.code = enumerated.code;
            has_explicit_ty = true;
            bases += 1u;
            ds.seen = true;
        }
        else if (k == WF_TOK_KW_TYPEOF)
        {
            wf_expect(eng, kinds[p + 1u] == WF_TOK_LPAREN, p + 1u);
            const WfType named = wf_parse_typeof_cold(eng, &p, limit, wf_walk_type());
            wf_b1_refuse_varying(fc, named.word);
            ds.wf_ty = named.word;
            ds.code = named.code;
            ds.opt_ty = wf_b1d_volatile_opt_type(fc, named);
            has_explicit_ty = true;
            bases += 1u;
            ds.seen = true;
        }
        else if (k == WF_TOK_KW_VOLATILE)
        {
            ds.quals |= BUSTER_WF_OPT_Q_VOLATILE;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_IDENT && !has_explicit_ty && !saw_void && !saw_bool && !saw_char && !saw_short &&
                 !saw_int && !saw_float && !saw_double && !saw_i128 && long_cnt == 0u && !saw_signed && !saw_unsigned &&
                 wf_b1d_is_typedef_name(fc, datas[p]))
        {
            const uint32_t tid = datas[p++];
            if (BUSTER_UNLIKELY(tid == BUSTER_WF_AUTO_TYPE_KW_ID))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "__auto_type");
            }
            ds.wf_ty = wf_val_type(eng->binds[tid]);
            ds.code = wf_ident_code(eng, tid);
            if (tid < fc->mc->ident_cap && (fc->mc->loc_fast[tid].aux & BUSTER_WF_B1_LOC_TYPEDEF) != 0u)
            {
                ds.opt_ty = fc->mc->loc_fast[tid].aux >> 8;
            }
            else if (opt != NULL && tid < opt->ident_meta_cap)
            {
                wf_opt_ensure_ident_meta(eng, tid);
                ds.opt_ty = opt->ident_meta[tid].opt_ty;
            }
            has_explicit_ty = true;
            bases += 1u;
            ds.seen = true;
        }
        else
        {
            break;
        }
    }

    const bool basic = saw_void || saw_bool || saw_char || saw_short || saw_int || saw_float || saw_double || saw_i128 || saw_signed ||
                       saw_unsigned || long_cnt != 0u;
    const bool integer = ints + signs + shorts + long_cnt != 0u;
    const bool sized = saw_char || saw_i128 || (saw_double && long_cnt == 1u && ints + signs + shorts == 0u);
    const bool declares = ds.quals != 0u || ds.is_static || ds.is_extern || ds.is_typedef || ds.is_inline || ds.is_thread_local;
    ds.typed = saw_auto || has_explicit_ty || basic;
    if (declares && !ds.typed)
    {
        wf_b1_invalid(eng, "a declaration without a type");
    }
    else if (bases > 1u || (bases == 1u && integer && (!sized || ints != 0u || shorts != 0u || (long_cnt != 0u && !saw_double))) || ints > 1u ||
             signs > 1u || shorts > 1u || long_cnt > 2u || (shorts != 0u && long_cnt != 0u))
    {
        wf_b1_invalid(eng, "type specifiers that don't go together");
    }
    else if (ds.is_thread_local && !ds.is_static && !ds.is_extern)
    {
        wf_b1_error(eng, "a thread-local object in a function needs static or extern");
    }
    if (saw_auto && !has_explicit_ty && !basic)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "__auto_type");
    }
    if (ds.seen && !has_explicit_ty)
    {
        if (saw_void)
        {
            ds.wf_ty = wf_ty_void();
        }
        else if (saw_bool)
        {
            ds.wf_ty = wf_ty_bool();
        }
        else if (saw_double && long_cnt != 0u)
        {
            ds.wf_ty = wf_ty_ldouble();
        }
        else if (saw_double)
        {
            ds.wf_ty = wf_ty_float(true);
        }
        else if (saw_float)
        {
            ds.wf_ty = wf_ty_float(false);
        }
        else if (saw_i128)
        {
            ds.wf_ty = wf_ty_i128(saw_unsigned);
        }
        else if (saw_char)
        {
            ds.wf_ty = wf_ty_scalar(0u, saw_unsigned);
        }
        else if (saw_short)
        {
            ds.wf_ty = wf_ty_scalar(1u, saw_unsigned);
        }
        else if (long_cnt != 0u)
        {
            ds.wf_ty = wf_ty_scalar(3u, saw_unsigned);
        }
        else
        {
            ds.wf_ty = wf_ty_scalar(2u, saw_unsigned);
        }
    }
    // long long and signed char have the engine types of long and char.
    const bool shares = !has_explicit_ty && ((long_cnt >= 2u && !saw_double) || (saw_char && saw_signed));
    if (ds.seen)
    {
        const WfType type = wf_type_qualify(eng, wf_type_make(ds.wf_ty, ds.code | (shares ? BUSTER_WF_TYPE_MARK : 0u)), wf_b1d_quals(ds.quals));
        ds.wf_ty = type.word;
        ds.code = type.code;
    }
    if (ds.seen && opt != NULL && shares)
    {
        const uint8_t kind = saw_char ? WF_OPT_TY_SCHAR : saw_unsigned ? WF_OPT_TY_ULLONG : WF_OPT_TY_LLONG;
        ds.opt_ty = wf_opt_make_prim(opt, kind, 0u, 0u, 0u);
    }
    if (ds.seen && opt != NULL && (opt->cfg.strict_aliasing || ds.quals != 0u))
    {
        if (ds.opt_ty == 0u)
        {
            ds.opt_ty = wf_opt_type_from_wftype(eng, opt, ds.wf_ty);
        }
        if (ds.quals != 0u && ds.opt_ty != 0u && ds.opt_ty < opt->type_count)
        {
            WfOptType nt = opt->types[ds.opt_ty];
            nt.quals |= ds.quals;
            nt.ptr_cache = 0u;
            nt.const_cache = 0u;
            ds.opt_ty = wf_opt_intern_type(opt, nt);
        }
    }
    *pos_io = p;
    return ds;
}

static uint32_t wf_b1d_intern_opt_ptr(WfOptCtx* opt, uint32_t target, uint8_t quals)
{
    uint32_t out = 0u;
    if (opt != NULL && target != 0u && target < opt->type_count)
    {
        const WfOptType pt = {
            .kind = WF_OPT_TY_POINTER,
            .quals = quals,
            .flags = 0u,
            .meta_flags = 0u,
            .target = target,
            .aux = 0u,
            .tbaa_class = BUSTER_WF_TBAA_POINTER,
            .align = 8u,
        };
        out = wf_opt_intern_type(opt, pt);
    }
    return out;
}

// Whether the array extent in [S, E) names an object, so that it may not be constant (C17 6.7.6.2p4). What sizeof and the
// like hold counts only when it names an array of variable length.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_extent_is_runtime(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t s, uint32_t e)
{
    bool runtime = false;
    const uint32_t mark = fc->eng->undo_count;
    const uint32_t tag_mark = fc->eng->tag_undo_count;
    for (uint32_t t = s; t < e && !runtime; t += 1u)
    {
        const uint8_t k = kinds[t];
        if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF || k == WF_TOK_KW_BUILTIN_OFFSETOF)
        {
            const uint32_t after = wf_unary_expr_end_cold(fc->eng, t + 1u, e);
            for (uint32_t u = t + 1u; u < after && !runtime; u += 1u)
            {
                const bool member = kinds[u - 1u] == WF_TOK_DOT || kinds[u - 1u] == WF_TOK_ARROW;
                runtime = kinds[u] == WF_TOK_IDENT && !member && wf_b1d_is_local_ident(fc->mc, datas[u]) &&
                          (fc->mc->loc_fast[datas[u]].aux & BUSTER_WF_B1_LOC_VLA) != 0u;
            }
            t = after - 1u;
        }
        else if (k == WF_TOK_KW_GENERIC && t + 1u < e && kinds[t + 1u] == WF_TOK_LPAREN)
        {
            // Only the association that the type picks counts (C17 6.5.1.1p3), and the evaluator reads the whole
            // selection when that one is constant.
            const uint32_t after = wf_group_end(kinds, t + 1u, e);
            uint32_t next = t;
            const WfConst picked = wf_eval_const_expr_typed_cold(fc->eng, t, after, &next);
            runtime = next != after || wf_const_is_missing(&picked);
            t = after - 1u;
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[t];
            runtime = wf_b1d_is_local_ident(fc->mc, id) ||
                      (id <= fc->eng->ident_count && !wf_val_is_imm(fc->eng->binds[id]) && !wf_bind_is_enum_const(fc->eng->binds[id]) &&
                       wf_bind_sym_kind(fc->eng->binds[id]) != WF_SYM_TYPEDEF);
        }
    }
    if (BUSTER_UNLIKELY(fc->eng->undo_count != mark || fc->eng->tag_undo_count != tag_mark))
    {
        // The declarator is read for its types elsewhere, and what a parameter's extent defines is its list's.
        wf_forget_names_cold(fc->eng, mark, tag_mark);
    }
    return runtime;
}

// Refuses a type name or grouped declarator in [S, E) that has such an extent: only the outermost one of a plain
// declarator is lowered.
static void wf_b1d_refuse_runtime_extents(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t s, uint32_t e)
{
    for (uint32_t t = s; t < e; t += 1u)
    {
        if (kinds[t] == WF_TOK_LBRACKET)
        {
            const uint32_t after = wf_b1d_skip_balanced(kinds, t, e, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
            if (wf_b1d_extent_is_runtime(fc, kinds, datas, t + 1u, after - 1u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a type with an extent that is not constant");
            }
            t = after - 1u;
        }
    }
}

// Parse an abstract type name (for casts `(T)x`, `sizeof(T)`, `_Alignof(T)`, `va_arg(ap, T)`, compound literals `(T){}`).
BUSTER_WF_COLD
// The optimizing type of a function that returns void, whose engine type is that of one returning char (#5568).
static uint32_t wf_b1d_void_fn_opt_ty(WfOptCtx* opt)
{
    const WfOptType ft = {
        .kind = WF_OPT_TY_FUNC,
        .flags = BUSTER_WF_OPT_TF_RETURNS_VOID,
        .tbaa_class = BUSTER_WF_TBAA_UNIVERSAL,
    };
    return opt != NULL ? wf_opt_intern_type(opt, ft) : 0u;
}

// Adds an array's next dimension, as wf_type_array_of takes it, to the ND that DIMS has, and returns how many there are then. It has
// COUNT elements, if SIZED: GNU C has arrays of none.
static uint32_t wf_b1d_add_dim(WfEngine* eng, uint32_t* dims, uint32_t nd, bool sized, int64_t count)
{
    const uint32_t dim = sized ? wf_count_of_dim(wf_array_dim(eng, count)) : 0u;
    if (nd < BUSTER_WF_MAX_DIMS)
    {
        dims[nd] = dim;
        nd += 1u;
    }
    else
    {
        wf_b1_invalid(eng, "a declarator with more than sixteen array dimensions in a row is not supported");
    }
    return nd;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_parse_type_name_ex(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                      uint32_t* pos_io, uint32_t limit, uint32_t* out_wty, uint32_t* out_oty,
                                      uint32_t* out_align)
{
    bool ok = false;
    uint32_t p = *pos_io;
    const uint32_t saved_align = fc->decl_align;
    fc->decl_align = 0u;
    const WfB1dDeclSpec ds = wf_b1d_parse_decl_spec(fc, kinds, datas, &p, limit);
    if (BUSTER_UNLIKELY(ds.is_static || ds.is_extern || ds.is_typedef || ds.is_inline || ds.is_thread_local ||
                        ds.is_auto || ds.is_register || ds.is_noreturn))
    {
        wf_b1_invalid(fc->eng, "a type name with a storage class");
    }
    uint32_t req_align = fc->decl_align;
    fc->decl_align = saved_align;
    if (ds.seen)
    {
        uint32_t wty = ds.wf_ty;
        uint32_t oty = ds.opt_ty;
        WfTypeCode code = ds.code;
        while (p < limit && kinds[p] == WF_TOK_STAR)
        {
            p += 1u;
            uint8_t pq = 0u;
            while (p < limit)
            {
                if (kinds[p] == WF_TOK_KW_CONST)
                {
                    pq |= BUSTER_WF_OPT_Q_CONST;
                    p += 1u;
                }
                else if (kinds[p] == WF_TOK_KW_RESTRICT)
                {
                    pq |= BUSTER_WF_OPT_Q_RESTRICT;
                    p += 1u;
                }
                else if (wf_tok_is_atomic_kw(kinds[p], datas[p]) ||
                         (fc->opt != NULL && kinds[p] == WF_TOK_IDENT && datas[p] == fc->opt->id_atomic && fc->opt->id_atomic != 0u))
                {
                    pq |= BUSTER_WF_OPT_Q_ATOMIC;
                    p += 1u;
                }
                else if (kinds[p] == WF_TOK_KW_VOLATILE)
                {
                    pq |= BUSTER_WF_OPT_Q_VOLATILE;
                    p += 1u;
                }
                else if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                {
                    const uint32_t align = fc->decl_align; // of a declaration around it
                    p = wf_b1d_decl_attrs(fc, kinds, datas, p, limit);
                    fc->decl_align = align;
                }
                else
                {
                    break;
                }
            }
            wty = wf_ty_pointer_to(fc->eng, wty);
            oty = wf_b1d_intern_opt_ptr(fc->opt, oty, pq);
            code = 0u;
        }
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            // Pointers to functions, with their parameters, and to arrays: the engine's reader.
            const bool returns_void = wty == wf_ty_void();
            WfDeclItem item;
            p = wf_parse_decl_item_cold(fc->eng, p, limit, wf_type_make(wty, code), WF_DECL_MODE_TYPE_NAME, wf_walk_type(), &item);
            wf_expect(fc->eng, item.ok, p);
            const WfType item_t = item.ok ? wf_decl_item_type(fc->eng, &item, limit) : wf_type_make(wty, code);
            wty = item_t.word;
            code = item_t.code;
            wf_b1_refuse_varying(fc, wty);
            oty = returns_void && wf_ty_is_fnptr(wty) ? wf_b1d_void_fn_opt_ty(fc->opt) : oty;
        }
        else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
        {
            uint32_t dims[BUSTER_WF_MAX_DIMS];
            uint32_t nd = 0u;
            while (p < limit && kinds[p] == WF_TOK_LBRACKET)
            {
                // Refused before its extent is read as a constant.
                wf_b1d_refuse_runtime_extents(fc, kinds, datas, p, wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET));
                p += 1u;
                int64_t count = 0;
                const bool sized = p < limit && kinds[p] != WF_TOK_RBRACKET;
                if (sized)
                {
                    uint32_t ep = p;
                    count = wf_const_count_cold(fc->eng, p, limit, WF_CONTEXT_BLOCK_EXTENT, &ep);
                    p = ep;
                }
                if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                {
                    p += 1u;
                }
                nd = wf_b1d_add_dim(fc->eng, dims, nd, sized, count);
            }
            WfType arr = wf_type_make(wty, code);
            for (uint32_t di = nd; di > 0u; di -= 1u)
            {
                arr = wf_type_array_of(fc->eng, arr, dims[di - 1u]);
            }
            wty = arr.word;
            code = arr.code;
        }
        wf_b1d_refuse_runtime_extents(fc, kinds, datas, *pos_io, p);
        if (BUSTER_UNLIKELY(fc->eng->has_half_float_typedef))
        {
            (void)wf_type_byte_size(fc->eng, wty);
            wf_check_half_float(fc->eng, wty);
        }
        if (BUSTER_UNLIKELY((code & BUSTER_WF_TYPE_ROW) != 0u))
        {
            const uint32_t own = wf_type_alignment(fc->eng, wf_type_make(wty, code));
            req_align = own > wf_type_align(fc->eng, wty) && own > req_align ? own : req_align;
        }
        *out_wty = wty;
        *out_oty = oty;
        *pos_io = p;
        ok = true;
    }
    if (out_align != NULL)
    {
        *out_align = ok ? req_align : 0u;
    }
    return ok;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_parse_type_name(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                   uint32_t* pos_io, uint32_t limit, uint32_t* out_wty, uint32_t* out_oty)
{
    return wf_b1d_parse_type_name_ex(fc, kinds, datas, pos_io, limit, out_wty, out_oty, NULL);
}

// Parses `(Type)` for casts and compound literals in B1, accepting C23 `(static Type){ ... }` (#6910).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_parse_paren_type(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                    uint32_t* pos_io, uint32_t limit, uint32_t* out_wty, uint32_t* out_oty,
                                    uint8_t* out_clit_sc, uint32_t* out_align)
{
    *out_clit_sc = 0u;
    *out_align = 0u;
    uint32_t p = *pos_io;
    while (p < limit && kinds[p] == WF_TOK_KW_EXTENSION)
    {
        p += 1u;
    }
    const bool has_static = p < limit && kinds[p] == WF_TOK_KW_STATIC;
    p += has_static ? 1u : 0u;
    uint32_t wty = 0u;
    uint32_t oty = 0u;
    uint32_t req_align = 0u;
    const bool ok = wf_b1d_parse_type_name_ex(fc, kinds, datas, &p, limit, &wty, &oty, &req_align);
    bool result = false;
    if (ok && p < limit && kinds[p] == WF_TOK_RPAREN)
    {
        const bool is_lit = p + 1u < limit && kinds[p + 1u] == WF_TOK_LBRACE;
        if (has_static)
        {
            if (!is_lit)
            {
                wf_b1_invalid(fc->eng, "a type name with a storage class");
            }
            else if (wf_c_std_effective(fc->eng->pp_c_std) < WF_C_STD_23)
            {
                wf_b1_invalid(fc->eng, "storage-class specifier in a compound literal requires C23");
            }
            else
            {
                *out_clit_sc = BUSTER_WF_CLIT_STATIC;
            }
        }
        *out_wty = wty;
        *out_oty = oty;
        *out_align = req_align;
        *pos_io = p;
        result = true;
    }
    else if (has_static)
    {
        wf_b1_invalid(fc->eng, "a type name with a storage class");
    }
    return result;
}

typedef struct WfB1dDeclarator WfB1dDeclarator;
struct WfB1dDeclarator
{
    uint32_t name_id;
    uint32_t wf_ty;
    uint32_t opt_ty;
    WfTypeCode code; // the type's, or for a function its return type's
    uint32_t vla_expr_s;
    uint32_t vla_expr_e;
    uint32_t vla_elem_sz;
    bool is_vla;
    uint32_t fnptr_ty; // of a function: the type of a pointer to it
    uint32_t params;   // and the `(` of its parameters
    bool is_unsized_arr;
    bool no_size; // its first `[]` is empty, not a `[0]`
    bool is_fn_proto;
    bool ok;
};

// A declarator with parentheses, at *POS_IO: the engine's reader, which knows every form and keeps the parameters of a
// pointer to a function in its type. False when it can't be read or has an extent that may not be constant.
BUSTER_WF_COLD
static bool wf_b1d_parse_grouped_declarator(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t base_wty,
                                            uint32_t base_oty, WfTypeCode base_code, uint32_t* pos_io, uint32_t limit, WfB1dDeclarator* d)
{
    WfDeclItem item;
    memset(&item, 0, sizeof(item));
    // The engine's reader also takes a qualifier between a `(` and the `*`.
    uint8_t before = WF_TOK_LPAREN;
    uint32_t at = *pos_io;
    while (at < limit && (kinds[at] == WF_TOK_LPAREN || kinds[at] == WF_TOK_STAR || kinds[at] == WF_TOK_KW_ATTRIBUTE || kinds[at] == WF_TOK_KW_CONST ||
                          kinds[at] == WF_TOK_KW_VOLATILE || kinds[at] == WF_TOK_KW_RESTRICT))
    {
        const uint8_t k = kinds[at];
        const bool qualifier = k != WF_TOK_LPAREN && k != WF_TOK_STAR && k != WF_TOK_KW_ATTRIBUTE;
        if (qualifier && before == WF_TOK_LPAREN)
        {
            wf_b1_invalid(fc->eng, "a qualifier in the parentheses of a declarator");
        }
        before = qualifier || k == WF_TOK_KW_ATTRIBUTE ? before : k;
        at = k == WF_TOK_KW_ATTRIBUTE ? wf_b1d_skip_attrs(kinds, at, limit) : at + 1u;
    }
    const uint32_t end = wf_parse_decl_item_cold(fc->eng, *pos_io, limit, wf_type_make(base_wty, base_code), WF_DECL_MODE_BLOCK, wf_walk_type(), &item);
    wf_b1d_refuse_runtime_extents(fc, kinds, datas, *pos_io, end);
    if (item.ok)
    {
        wf_b1_refuse_varying(fc, item.type.word);
        uint32_t under = item.type.word;
        uint32_t depth = 0u;
        while ((under & BUSTER_WF_TY_ARRAY) != 0u)
        {
            under = wf_ty_deref_ext(fc->eng, under);
            depth += 1u;
        }
        uint32_t ret_ty = 0u;
        const bool returns_void = !item.is_function && wf_ty_fnptr_desc_get(fc->eng, under, &ret_ty) && ret_ty == wf_ty_void();
        d->name_id = item.name_id;
        d->wf_ty = item.type.word;
        d->code = item.type.code;
        d->opt_ty = returns_void ? wf_b1d_void_fn_opt_ty(fc->opt) : base_oty;
        for (uint32_t k = 0u; returns_void && k < depth && fc->opt != NULL; k += 1u)
        {
            d->opt_ty = wf_opt_make_array(fc->opt, d->opt_ty, 1u);
        }
        d->is_fn_proto = item.is_function;
        if (item.is_function)
        {
            uint32_t next = item.fn_lparen;
            const bool before = fc->eng->failed;
            d->params = item.fn_lparen;
            d->fnptr_ty = wf_parse_fnptr_type_cold(fc->eng, item.type.word, item.fn_lparen, limit, &next);
            wf_b1_error_holds(fc->eng, before); // that copy doesn't look at the parameters of a function that is known
        }
        d->is_unsized_arr = wf_type_is_array(item.type) && wf_type_byte_size(fc->eng, item.type.word) == 0u;
        d->no_size = wf_type_is_array(item.type) && !wf_type_array_is_counted(fc->eng, item.type);
        d->ok = true;
        for (uint32_t q = *pos_io; q < end; q += 1u)
        {
            q = kinds[q] == WF_TOK_KW_ATTRIBUTE ? wf_b1d_decl_attrs(fc, kinds, datas, q, end) - 1u : q;
        }
        *pos_io = wf_b1d_decl_attrs(fc, kinds, datas, end, limit);
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a declarator B1 can't read");
    }
    return item.ok;
}

// Whether the declarator at P has parentheses, other than those of an array's extent or an attribute.
static bool wf_b1d_declarator_is_grouped(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    bool grouped = false;
    bool done = false;
    while (p < limit && !done)
    {
        const uint8_t k = kinds[p];
        grouped = k == WF_TOK_LPAREN;
        done = grouped || k == WF_TOK_LBRACKET || k == WF_TOK_COMMA || k == WF_TOK_SEMI || k == WF_TOK_ASSIGN || k == WF_TOK_COLON;
        p = k == WF_TOK_KW_ATTRIBUTE ? wf_b1d_skip_attrs(kinds, p, limit) : p + 1u;
    }
    return grouped;
}

static WfB1dDeclarator wf_b1d_parse_plain_declarator(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t base_wty,
                                                     uint32_t base_oty, WfTypeCode base_code, uint32_t* pos_io, uint32_t limit)
{
    WfB1dDeclarator d;
    memset(&d, 0, sizeof(d));
    uint32_t p = *pos_io;
    WfType type = wf_type_make(base_wty, base_code);
    uint32_t oty = base_oty;
    p = wf_b1d_decl_attrs(fc, kinds, datas, p, limit);

    // Leading pointers
    while (p < limit && kinds[p] == WF_TOK_STAR)
    {
        p += 1u;
        uint8_t pq = 0u;
        while (p < limit)
        {
            if (kinds[p] == WF_TOK_KW_CONST)
            {
                pq |= BUSTER_WF_OPT_Q_CONST;
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_RESTRICT)
            {
                pq |= BUSTER_WF_OPT_Q_RESTRICT;
                p += 1u;
            }
            else if (wf_tok_is_atomic_kw(kinds[p], datas[p]) ||
                     (fc->opt != NULL && kinds[p] == WF_TOK_IDENT && datas[p] == fc->opt->id_atomic && fc->opt->id_atomic != 0u))
            {
                pq |= BUSTER_WF_OPT_Q_ATOMIC;
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_VOLATILE)
            {
                pq |= BUSTER_WF_OPT_Q_VOLATILE;
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
            {
                p = wf_b1d_decl_attrs(fc, kinds, datas, p, limit); // the declarator's own (#6176)
            }
            else
            {
                break;
            }
        }
        type = wf_type_qualify(fc->eng, wf_type_pointer_to(fc->eng, type), wf_b1d_quals(pq));
        oty = wf_b1d_intern_opt_ptr(fc->opt, oty, pq);
    }

    if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        d.name_id = datas[p++];
        d.ok = true;
    }

    // A typedef of an array without a size gives this object its initializer's, as in typedef char T[]; T t = "abc";.
    d.is_unsized_arr = (type.word & BUSTER_WF_TY_ARRAY) != 0u && (p >= limit || kinds[p] != WF_TOK_LBRACKET) && wf_type_byte_size(fc->eng, type.word) == 0u;
    if (p < limit && kinds[p] == WF_TOK_LBRACKET)
    {
        uint32_t dims[BUSTER_WF_MAX_DIMS];
        uint32_t nd = 0u;
        while (p < limit && kinds[p] == WF_TOK_LBRACKET)
        {
            const uint32_t br_open = p;
            const uint32_t br_close = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
            const uint32_t es = br_open + 1u;
            const uint32_t ee = br_close > 0u ? br_close - 1u : br_close;
            if (es >= ee)
            {
                if (nd == 0u)
                {
                    d.is_unsized_arr = true;
                    d.no_size = true;
                }
                nd = wf_b1d_add_dim(fc->eng, dims, nd, false, 0);
            }
            else
            {
                const bool is_rt = wf_b1d_extent_is_runtime(fc, kinds, datas, es, ee);
                if (d.is_vla || (is_rt && nd != 0u))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an array of variable length with more than one extent");
                }
                if (is_rt && nd == 0u)
                {
                    d.is_vla = true;
                    d.vla_expr_s = es;
                    d.vla_expr_e = ee;
                    d.vla_elem_sz = wf_type_byte_size(fc->eng, type.word);
                }
                else
                {
                    uint32_t ep = es;
                    const int64_t count = wf_const_count_cold(fc->eng, es, ee, WF_CONTEXT_BLOCK_EXTENT, &ep);
                    wf_expect(fc->eng, ep == ee, ep);
                    nd = wf_b1d_add_dim(fc->eng, dims, nd, true, count);
                }
            }
            p = br_close;
        }
        if (d.is_vla)
        {
            type = wf_type_pointer_to(fc->eng, type);
        }
        else
        {
            for (uint32_t di = nd; di > 0u; di -= 1u)
            {
                type = wf_type_array_of(fc->eng, type, dims[di - 1u]);
            }
        }
    }
    p = wf_b1d_decl_attrs(fc, kinds, datas, p, limit);
    d.wf_ty = type.word;
    d.code = type.code;
    d.opt_ty = oty;
    *pos_io = p;
    return d;
}

static WfB1dDeclarator wf_b1d_parse_declarator(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t base_wty,
                                               uint32_t base_oty, WfTypeCode base_code, uint32_t* pos_io, uint32_t limit)
{
    WfB1dDeclarator d;
    memset(&d, 0, sizeof(d));
    if (wf_b1d_declarator_is_grouped(kinds, wf_b1d_skip_attrs(kinds, *pos_io, limit), limit))
    {
        *pos_io = wf_b1d_decl_attrs(fc, kinds, datas, *pos_io, limit);
        (void)wf_b1d_parse_grouped_declarator(fc, kinds, datas, base_wty, base_oty, base_code, pos_io, limit, &d);
    }
    else
    {
        d = wf_b1d_parse_plain_declarator(fc, kinds, datas, base_wty, base_oty, base_code, pos_io, limit);
    }
    return d;
}

// ---------------------------------------------------------------------------
// 3. Static Local Constant Initializer Helper (Handles `luaV_execute` disptab[] Too!)
// ---------------------------------------------------------------------------

// A thread-local initializer may name a label. A logical AND after a
// parenthesis could also be the address of a label under a cast.
static bool wf_b1d_init_has_blockaddr(const uint8_t* kinds, uint32_t s, uint32_t e)
{
    bool found = false;
    for (uint32_t q = s; q + 1u < e; q += 1u)
    {
        const uint8_t pk = q > 0u ? kinds[q - 1u] : WF_TOK_EOF;
        const bool after_value = pk == WF_TOK_INT || pk == WF_TOK_CHAR || pk == WF_TOK_INT64 || pk == WF_TOK_FLOAT ||
                                 pk == WF_TOK_STR || pk == WF_TOK_IDENT || pk == WF_TOK_RBRACKET;
        if (!after_value && kinds[q] == WF_TOK_LAND && kinds[q + 1u] == WF_TOK_IDENT)
        {
            found = true;
            break;
        }
    }
    return found;
}

BUSTER_WF_COLD
static void wf_b1d_mark_statics(WfB1FnCtx* fc)
{
    WfB1ModuleCtx* const mc = fc->mc;
    const WfOptModule* const mod = mc->mod;
    const uint32_t owner = mc->fn_desc_to_sym[fc->fn_desc->fn_index];
    mc->statics = (WfB1StaticMark){
        .owner = owner,
        .params = mod->param_used,
        .funcs = mod->func_count,
        .function = mod->syms[owner - 1u],
        .calls = mc->fn_cache_count,
        .syms = mod->sym_count,
        .strings = mod->str_used,
        .bytes = mod->data_used,
        .relocs = mod->reloc_count,
        .libraries = mc->library_count,
        .static_loc_seq = mc->static_loc_seq,
        .anon_str_seq = mc->anon_str_seq,
    };
}

// The ordinary initializer reader has already decided which elements and
// relocations survive, including a designator that replaces a label. Translate
// only its surviving addresses. A difference or an offset still takes -O0.
BUSTER_WF_COLD
static void wf_b1d_label_relocs(WfB1FnCtx* fc, uint32_t first, uint32_t first_reloc, uint32_t names, uint32_t labels)
{
    WfEngine* const eng = fc->eng;
    if (fc->ssa->first_label_reloc == UINT32_MAX)
    {
        fc->ssa->first_label_reloc = fc->mc->mod->reloc_count;
    }
    // The initializer reader numbers new names consecutively. Also handle
    // names it already knew and labels allocated between two of its names.
    uint32_t blocks[BUSTER_WF_MAX_GOTO_LABELS];
    memset(blocks, 0xff, (size_t)eng->goto_label_count * sizeof(uint32_t));
    for (uint32_t i = first; i < eng->label_data_fixup_count && wf_b1_ok(fc); i += 1u)
    {
        const WfLabelDataFixup f = eng->label_data_fixups[i];
        uint32_t j = names + (uint32_t)f.label_a - labels;
        if (j >= eng->goto_label_count || eng->goto_labels[j].label_id != f.label_a)
        {
            j = 0u;
            while (j < eng->goto_label_count && (eng->goto_labels[j].label_id & ~BUSTER_WF_GOTO_LABEL_PLACED) != f.label_a)
            {
                j += 1u;
            }
        }
        if (j >= eng->goto_label_count || f.data_reloc_idx < first_reloc || f.data_reloc_idx >= eng->data_reloc_count ||
            f.add != 0 || f.is_tls || f.width != 8u || eng->data_relocs[f.data_reloc_idx].offset != f.data_off)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a static initializer with a difference or an offset of labels");
        }
        else
        {
            WfObjReloc* const r = &eng->data_relocs[f.data_reloc_idx];
            if (blocks[j] == UINT32_MAX)
            {
                blocks[j] = wf_b1_get_label_bb(fc, eng->goto_labels[j].ident_id, true);
            }
            r->sym_idx = BUSTER_WF_IR_SYM_NONE;
            r->addend = (int32_t)blocks[j];
        }
    }
    // A later designator can remove a relocation. Its earlier label still
    // has to exist, even if the initializer has no addresses left.
    for (uint32_t j = names; j < eng->goto_label_count && wf_b1_ok(fc); j += 1u)
    {
        if (blocks[j] == UINT32_MAX)
        {
            (void)wf_b1_get_label_bb(fc, eng->goto_labels[j].ident_id, false);
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_b1d_func_name_mod_sym(WfB1FnCtx* fc)
{
    uint32_t result = fc->func_name_mod_sym;
    if (result == BUSTER_WF_IR_SYM_NONE)
    {
        WfEngine* const eng = fc->eng;
        const uint32_t low = eng->cur_fn_name_sym;
        if (low != 0u && low < eng->sym_count)
        {
            const WfObjSym* const s = &eng->syms[low];
            if (s->shndx == BUSTER_WF_SH_RODATA && (uint64_t)s->value + (uint64_t)s->size <= (uint64_t)eng->rodata_used)
            {
                char sname[48];
                const int sn = snprintf(sname, sizeof(sname), "__wf_fn_%u", fc->mc->anon_str_seq++);
                result = wf_opt_mod_add_global_unique(fc->mc->mod, sname, (uint32_t)(sn > 0 ? sn : 0),
                                                      WF_IR_SYM_GLOBAL_RODATA, 1u, eng->rodata + s->value, s->size);
                if (result != BUSTER_WF_IR_SYM_NONE)
                {
                    fc->mc->mod->syms[result].flags |= BUSTER_WF_IR_SYM_STATIC;
                    fc->func_name_mod_sym = result;
                    fc->mc->inl.fn_flags |= WF_INL_OWN_DATA;
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_lower_sym_to_mod(WfB1FnCtx* fc, uint32_t low)
{
    uint32_t result = BUSTER_WF_IR_SYM_NONE;
    if (low != 0u && low == fc->eng->cur_fn_name_sym)
    {
        result = wf_b1d_func_name_mod_sym(fc);
    }
    else if (low != 0u && low < fc->mc->objsym_cap && low < fc->eng->sym_count)
    {
        const uint32_t mapped_raw = fc->mc->objsym_to_sym[low];
        if (mapped_raw != 0u && mapped_raw - 1u < fc->mc->mod->sym_count)
        {
            result = mapped_raw - 1u;
        }
    }
    if (result == BUSTER_WF_IR_SYM_NONE && low != 0u && low < fc->eng->sym_count &&
        (fc->eng->syms[low].name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
    {
        // One that the engine added since B1 imported the unit's.
        const uint32_t id = fc->eng->syms[low].name_off & ~BUSTER_WF_IDENT_SRC_BIT;
        const bool is_fn = id <= fc->eng->ident_count && wf_bind_sym_kind(fc->eng->binds[id]) == WF_SYM_FUNC;
        const uint8_t ret_ty = is_fn ? wf_b1_ir_ty_from_wfty(fc->eng, wf_val_type(fc->eng->binds[id])) : (uint8_t)WF_IR_TY_I32;
        result = wf_b1_get_or_add_ident_sym(fc->mc, id, is_fn, ret_ty);
    }
    return result;
}

// A static initializer's address in the engine's terms as a module symbol and an addend; false when it has none. FIRST_RO
// on, .rodata is the initializer's own, whose module copy *OWN_RO is made on first use; SELF is the object itself, and
// OWN_DATA holds any nested compound literals placed at LIT_START..eng->data_used.
typedef struct WfB1dStaticInit WfB1dStaticInit;
struct WfB1dStaticInit
{
    uint32_t first_ro;
    uint32_t ro_align;
    uint32_t own_ro;
    uint32_t own_data;
    uint32_t lit_start;
    uint32_t lit_align;
    uint32_t self;
    uint32_t off; // the object in .data, while it is evaluated
    uint32_t size;
};

BUSTER_WF_COLD
static uint32_t wf_b1d_static_own_data(WfB1FnCtx* fc, WfB1dStaticInit* st)
{
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    if (st->own_data == BUSTER_WF_IR_SYM_NONE && st->lit_start < eng->data_used)
    {
        const uint32_t al = wf_b1_pow2_align(st->lit_align > 16u ? st->lit_align : 16u);
        if ((st->lit_start & (al - 1u)) != 0u)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "over-aligned literal in static initializer");
        }
        else
        {
            char name[48];
            const int n = snprintf(name, sizeof(name), "__wf_init_lit_%u", mc->static_loc_seq++);
            st->own_data = wf_opt_mod_add_global_unique(mc->mod, name, (uint32_t)(n > 0 ? n : 0), WF_IR_SYM_GLOBAL_DATA,
                                                        al, eng->data_sec + st->lit_start, eng->data_used - st->lit_start);
            if (st->own_data != BUSTER_WF_IR_SYM_NONE)
            {
                mc->mod->syms[st->own_data].flags |= BUSTER_WF_IR_SYM_STATIC;
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's static objects");
            }
        }
    }
    return st->own_data;
}

BUSTER_WF_COLD
static bool wf_b1d_static_target(WfB1FnCtx* fc, WfB1dStaticInit* st, WfObjReloc r, uint32_t* out_sym, int64_t* out_add)
{
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    uint32_t sym = BUSTER_WF_IR_SYM_NONE;
    int64_t add = (int64_t)r.addend;
    if ((r.sym_idx & UINT32_C(0x80000000)) != 0u)
    {
        const uint32_t sec = r.sym_idx & UINT32_C(0x7fffffff);
        const uint32_t off = (uint32_t)r.addend;
        uint32_t base = 0u;
        if (sec == BUSTER_WF_SH_RODATA && off < st->first_ro)
        {
            sym = mc->sym_rodata;
        }
        else if (sec == BUSTER_WF_SH_RODATA)
        {
            if (st->own_ro == BUSTER_WF_IR_SYM_NONE && eng->rodata_used > st->first_ro)
            {
                char name[48];
                const int n = snprintf(name, sizeof(name), "__wf_init_ro_%u", mc->anon_str_seq++);
                st->own_ro = wf_opt_mod_add_global_unique(mc->mod, name, (uint32_t)(n > 0 ? n : 0), WF_IR_SYM_GLOBAL_RODATA,
                                                          st->ro_align, eng->rodata + st->first_ro, eng->rodata_used - st->first_ro);
                if (st->own_ro != BUSTER_WF_IR_SYM_NONE)
                {
                    mc->mod->syms[st->own_ro].flags |= BUSTER_WF_IR_SYM_STATIC;
                }
                else
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's static objects");
                }
            }
            sym = st->own_ro;
            add -= (int64_t)st->first_ro;
        }
        else if (sec == BUSTER_WF_SH_DATA && off >= st->lit_start && st->lit_start < eng->data_used)
        {
            sym = wf_b1d_static_own_data(fc, st);
            add -= (int64_t)st->lit_start;
        }
        else if (sec == BUSTER_WF_SH_DATA && off > st->off + st->size)
        {
            // Outside the object and not a nested literal of this initializer.
        }
        else if (sec == BUSTER_WF_SH_DATA && off >= st->off)
        {
            sym = st->self;
            add -= (int64_t)st->off;
        }
        else if (sec == BUSTER_WF_SH_DATA)
        {
            sym = wf_b1_find_span(mc, &mc->data_spans, off, &base);
            add -= (int64_t)base;
        }
        else if (sec == BUSTER_WF_SH_BSS)
        {
            sym = wf_b1_find_span(mc, &mc->bss_spans, off, &base);
            add -= (int64_t)base;
        }
    }
    else if ((r.sym_idx & BUSTER_WF_B1D_LOCAL_SYM) != 0u)
    {
        sym = r.sym_idx & ~BUSTER_WF_B1D_LOCAL_SYM;
        sym = sym < mc->mod->sym_count ? sym : BUSTER_WF_IR_SYM_NONE;
    }
    else
    {
        sym = wf_b1d_lower_sym_to_mod(fc, r.sym_idx);
    }
    *out_sym = sym;
    *out_add = add;
    return sym != BUSTER_WF_IR_SYM_NONE;
}

// Evaluates the initializer at INIT_S for ST's object of type WTY, with the engine's own evaluator, the one -O0's static
// locals go through, past the end of .data, where -O0 would put it. The function's locals are bound in the sink rather
// than in binds, so the ones the initializer names are bound there meanwhile: a static one to its module symbol, an
// automatic one, which sizeof may name, to none. Leaves the object there, with its relocations after the engine's own.
BUSTER_WF_COLD
static void wf_b1d_eval_static_init(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t name_id,
                                    uint32_t wty, uint32_t init_s, uint32_t init_e, WfB1dStaticInit* st)
{
    WfEngine* const eng = fc->eng;
    const WfB1ModuleCtx* const mc = fc->mc;
    const WfNames names = wf_names_now(eng);
    for (uint32_t p = init_s; p < init_e; p += 1u)
    {
        const uint32_t id = kinds[p] == WF_TOK_IDENT ? datas[p] : 0u;
        const bool member = p > init_s && (kinds[p - 1u] == WF_TOK_DOT || kinds[p - 1u] == WF_TOK_ARROW);
        if (id != 0u && !member && id <= eng->ident_count && !wf_b1d_is_local_ident(mc, id) && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC)
        {
            wf_b1_refer(fc->mc, id);
        }
        if (id != 0u && id < mc->ident_cap && !member && (mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u)
        {
            const WfB1LocFast lf = mc->loc_fast[id];
            const bool has_sym = (lf.aux & BUSTER_WF_B1_LOC_HAS_SYM) != 0u;
            const bool is_tls = has_sym && lf.var_id < mc->mod->sym_count &&
                                (mc->mod->syms[lf.var_id].flags & BUSTER_WF_IR_SYM_TLS) != 0u;
            const WfBind bind = has_sym
                                    ? (wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, lf.wf_ty) |
                                       ((uint64_t)(BUSTER_WF_B1D_LOCAL_SYM | lf.var_id) << 32))
                                    : wf_bind_local_stack(0, lf.wf_ty);
            const uint32_t align = wf_own_align_code_cold(eng, id);
            wf_bind_push(eng, id, bind, wf_ident_code(eng, id));
            wf_note_own_align(eng, align);
        }
    }
    // The object itself, which sizeof may name (#6205), hides an outer one of its name; an address goes by init_self_id.
    if (name_id != 0u)
    {
        wf_bind_push(eng, name_id, wf_bind_sym(WF_SYM_GLOBAL_DATA, wty), wf_ident_code(eng, name_id));
        wf_note_own_align(eng, wf_align_code(fc->decl_align));
    }
    st->lit_start = ((st->off + st->size + 1u) + 63u) & ~63u;
    eng->data_used = st->lit_start;
    eng->data_align = 16u;
    eng->init_self_id = name_id;
    eng->init_self_ty = wty;
    eng->init_self_off = st->off;
    eng->init_self_local = true;
    const uint32_t own = eng->undo_count;
    uint32_t p = init_s;
    const uint32_t written = wf_init_global_mem_cold(eng, st->off, wty, &p, init_e);
    wf_expect(eng, p == init_e, p);
    eng->init_self_id = 0u;
    st->lit_align = eng->data_align;
    // A flexible array member's elements lie past the type's size.
    st->size = written > st->size ? written : st->size;
    if (st->off + st->size >= st->lit_start)
    {
        st->lit_start = UINT32_MAX;
    }
    eng->data_used = eng->data_used > st->off + st->size + 16u ? eng->data_used : st->off + st->size + 16u;
    // What the initializer declares, the block goes on with. The names from here don't.
    const bool declares = eng->undo_count != own || eng->tag_undo_count != names.tags;
    wf_names_take_back(eng, names);
    if (BUSTER_UNLIKELY(declares))
    {
        wf_declare_unread_size_cold(eng, init_s, init_e, wf_walk_type());
    }
}

// Whether a string literal, all its adjacent pieces, bare or behind parentheses, `__extension__`, `_Generic`, or
// `__builtin_choose_expr` (#5940, #6722), is the whole value at P of a braced list rather than part of an expression.
static bool wf_b1d_str_is_whole(WfEngine* eng, uint32_t p, uint32_t limit)
{
    WfInitStr ws;
    return wf_init_str_may_start(eng, p, limit) && wf_init_str_unwrap_cold(eng, p, limit, &ws);
}

// The elements of type ETY that the initializer at P gives an array without a size.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1d_unsized_count(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t ety, uint32_t p, uint32_t limit)
{
    const bool braced = p < limit && kinds[p] == WF_TOK_LBRACE;
    const uint32_t end = braced ? wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACE, WF_TOK_RBRACE) : limit;
    const WfInitStr ws = !braced ? wf_init_str_pos(fc->eng, p, limit, ety, true) : (WfInitStr){ 0 };
    uint32_t count = 1u;
    if (braced)
    {
        // A value may be a whole element or its first member's, which its type tells.
        count = wf_count_unsized_elems_cold(fc->eng, ety, p, end);
    }
    else if (ws.ok)
    {
        count = wf_adj_str_len_cold(fc->eng, ws.str_s, ws.str_e) / wf_str_adj_width(fc->eng, ws.str_s, ws.str_e) + 1u;
    }
    return count;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_init_str_align(const WfEngine* eng, const uint8_t* kinds, uint32_t s, uint32_t e)
{
    uint32_t result = 1u;
    for (uint32_t p = s; p < e; p += 1u)
    {
        if (kinds[p] == WF_TOK_STR)
        {
            const uint32_t width = wf_str_adj_width(eng, p, e);
            if (width > result)
            {
                result = width;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_add_static_local_global(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                               uint32_t name_id, uint32_t* io_wty, bool has_init,
                                               uint32_t init_s, uint32_t init_e, uint32_t req_align)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    uint32_t wty = *io_wty;
    const uint32_t own_align = wf_b1_pow2_align(wf_type_align(fc->eng, wty));
    const uint32_t al = req_align > own_align ? req_align : own_align;
    if (fc->mc->statics.owner == 0u)
    {
        wf_b1d_mark_statics(fc);
    }
    char sname[64];
    const int sn = snprintf(sname, sizeof(sname), "__wf_sloc_%u_%u", fc->fn_desc->fn_index, fc->mc->static_loc_seq++);
    fc->mc->inl.fn_flags |= WF_INL_OWN_DATA;
    const uint32_t slen = sn > 0 ? (uint32_t)sn : 10u;
    (void)name_id;

    if (!has_init)
    {
        const uint32_t sz = wf_type_byte_size(fc->eng, wty);
        sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_BSS, al, NULL, sz == 0u ? 1u : sz);
    }
    else if (wf_b1_refuse_type(fc, wty))
    {
        // Its bytes are -O0's to make.
    }
    else
    {
        WfEngine* const eng = fc->eng;
        uint32_t sz = wf_type_byte_size(eng, wty);
        if (sz == 0u && (wty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            const uint32_t aid = wf_ty_arr_id(wty);
            const uint32_t ety = (aid != 0u && aid <= eng->arr_count) ? eng->arr_info[aid].elem_type : wf_ty_scalar(2u, false);
            const bool listed = kinds[init_s] == WF_TOK_LBRACE || wf_init_str_pos(eng, init_s, init_e, ety, true).ok;
            if (listed)
            {
                wty = wf_make_array_type_cold(eng, ety, wf_b1d_unsized_count(fc, kinds, ety, init_s, init_e), wf_walk_type());
            }
            else
            {
                WfType declared = wf_type_make(wty, 0u);
                (void)wf_array_literal_init_cold(eng, init_s, init_e, &declared); // a compound literal's size (#6664)
                wty = declared.word;
            }
            *io_wty = wty;
            sz = wf_type_byte_size(eng, wty);
        }
        sz = sz == 0u ? 1u : sz;
        WfB1dStaticInit st = {
            .ro_align = wf_b1d_init_str_align(eng, kinds, init_s, init_e),
            .own_ro = BUSTER_WF_IR_SYM_NONE,
            .own_data = BUSTER_WF_IR_SYM_NONE,
            .lit_start = UINT32_MAX,
            .lit_align = 16u,
            .off = (eng->data_used + 63u) & ~63u,
            .size = sz,
        };
        st.first_ro = (eng->rodata_used + st.ro_align - 1u) & ~(st.ro_align - 1u);
        const uint32_t data_used = eng->data_used;
        const uint32_t rodata_used = eng->rodata_used;
        const uint32_t data_align = eng->data_align;
        const uint32_t rodata_align = eng->rodata_align;
        const uint32_t first_reloc = eng->data_reloc_count;
        const uint32_t reloc_max_off = eng->data_reloc_max_off;
        if ((uint64_t)st.off + sz + 64u > eng->data_cap || st.first_ro > eng->rodata_cap)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "static initializer too large");
        }
        else
        {
            memset(eng->rodata + eng->rodata_used, 0, st.first_ro - eng->rodata_used);
            eng->rodata_used = st.first_ro;
            const uint32_t saved_ro_min = eng->ro_str.min_off;
            eng->ro_str.min_off = st.first_ro;
            const uint32_t fixups = eng->label_data_fixup_count;
            const uint32_t fix_end = eng->label_data_end;
            const uint32_t names = eng->goto_label_count;
            const uint32_t labels = eng->label_count;
            const uint8_t pad = eng->fn_pad0;
            wf_b1d_eval_static_init(fc, kinds, datas, name_id, wty, init_s, init_e, &st);
            if (eng->label_data_fixup_count != fixups || eng->goto_label_count != names)
            {
                wf_b1d_label_relocs(fc, fixups, first_reloc, names, labels);
                eng->label_data_fixup_count = fixups;
                eng->label_data_end = fix_end;
            }
            eng->goto_label_count = names;
            eng->label_count = labels;
            eng->fn_pad0 = pad;
            const uint32_t count = eng->data_reloc_count - first_reloc;
            WfObjReloc* const relocs = eng->data_relocs + first_reloc; // it may have grown
            if (!eng->failed && wf_b1_ok(fc))
            {
                sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_DATA, al, eng->data_sec + st.off, st.size);
                st.self = sym_id;
            }
            bool has_lit_relocs = false;
            for (uint32_t ri = 0u; ri < count && sym_id != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc); ri += 1u)
            {
                uint32_t target = BUSTER_WF_IR_SYM_NONE;
                int64_t add = 0;
                const uint32_t roff = relocs[ri].offset;
                const bool in_self = roff >= st.off && (uint64_t)roff + 8u <= (uint64_t)st.off + st.size;
                const bool in_lit = !in_self && st.lit_start < eng->data_used &&
                                    roff >= st.lit_start && (uint64_t)roff + 8u <= (uint64_t)eng->data_used;
                if (!in_self && !in_lit)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a static initializer address outside its object");
                }
                else
                {
                    if (in_lit)
                    {
                        has_lit_relocs = true;
                        (void)wf_b1d_static_own_data(fc, &st);
                    }
                    const uint32_t rel_off = roff - (in_lit ? st.lit_start : st.off);
                    if (relocs[ri].sym_idx == BUSTER_WF_IR_SYM_NONE)
                    {
                        relocs[ri].offset = rel_off;
                        relocs[ri].type = in_lit ? 1u : 0u;
                    }
                    else if (!wf_b1d_static_target(fc, &st, relocs[ri], &target, &add))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported static initializer address target in B1");
                    }
                    else
                    {
                        relocs[ri] = (WfObjReloc){
                            .offset = rel_off,
                            .sym_idx = target,
                            .addend = (int32_t)add,
                            .type = in_lit ? 1u : 0u,
                        };
                    }
                }
            }
            // The object's own relocations go in after every global they lead to, whose own would else lie between them.
            for (uint32_t ri = 0u; ri < count && sym_id != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc); ri += 1u)
            {
                if (relocs[ri].type == 0u)
                {
                    const uint32_t target = relocs[ri].sym_idx;
                    const int64_t add = target == BUSTER_WF_IR_SYM_NONE
                                            ? (int64_t)wf_ir_aux_pack(fc->mc->statics.owner - 1u, (uint32_t)relocs[ri].addend)
                                            : relocs[ri].addend;
                    if (!wf_opt_mod_add_global_reloc(fc->mc->mod, sym_id, relocs[ri].offset, target, add))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's relocations");
                    }
                }
            }
            if (has_lit_relocs && st.own_data != BUSTER_WF_IR_SYM_NONE)
            {
                for (uint32_t ri = 0u; ri < count && wf_b1_ok(fc); ri += 1u)
                {
                    if (relocs[ri].type == 1u)
                    {
                        const uint32_t target = relocs[ri].sym_idx;
                        const int64_t add = target == BUSTER_WF_IR_SYM_NONE
                                                ? (int64_t)wf_ir_aux_pack(fc->mc->statics.owner - 1u, (uint32_t)relocs[ri].addend)
                                                : relocs[ri].addend;
                        if (!wf_opt_mod_add_global_reloc(fc->mc->mod, st.own_data, relocs[ri].offset, target, add))
                        {
                            wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's relocations");
                        }
                    }
                }
            }
            // The engine's sections end where they did, with zeros past that.
            memset(eng->data_sec + data_used, 0, eng->data_used - data_used);
            wf_rodata_rewind(eng, rodata_used);
            eng->data_used = data_used;
            eng->ro_str.min_off = saved_ro_min;
            eng->data_align = data_align;
            eng->rodata_align = rodata_align;
            eng->data_reloc_count = first_reloc;
            wf_data_reloc_index_cut(eng);
            eng->data_reloc_max_off = reloc_max_off;
        }
    }
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        fc->mc->mod->syms[sym_id].flags |= BUSTER_WF_IR_SYM_STATIC;
    }
    else if (wf_b1_ok(fc) && !fc->eng->failed)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's static objects");
    }
    return sym_id;
}


BUSTER_WF_COLD
static int64_t wf_b1d_eval_offsetof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                    uint32_t* pos_io, uint32_t limit,
                                    WfOffsetofIndex* indexes, uint32_t* count)
{
    uint64_t total_off = 0u;
    bool after_member = false; // where only `.`, `[` and the end may follow; a member's name does anywhere else
    uint32_t p = *pos_io + 1u; // skip __builtin_offsetof
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        const uint32_t end_p = rp > 0u ? rp - 1u : rp;
        p += 1u;
        uint32_t cur_ty = 0u;
        uint32_t cur_oty = 0u;
        (void)wf_b1d_parse_type_name(fc, kinds, datas, &p, end_p, &cur_ty, &cur_oty);
        wf_expect(fc->eng, kinds[p] == WF_TOK_COMMA, p);
        p += kinds[p] == WF_TOK_COMMA ? 1u : 0u;
        while (p < end_p)
        {
            wf_expect(fc->eng, after_member ? kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET : kinds[p] == WF_TOK_IDENT, p);
            after_member = kinds[p] != WF_TOK_DOT;
            if (kinds[p] == WF_TOK_DOT)
            {
                p += 1u;
                continue;
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != BUSTER_WF_TY_STRUCT)
            {
                wf_b1_invalid(fc->eng, "offsetof a member of something that isn't a struct or union");
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfVal mf = wf_member_lookup(fc->eng, sid, datas[p++]);
                total_off += (uint64_t)(uint32_t)wf_val_disp(mf);
                cur_ty = wf_val_type(mf);
                continue;
            }
            if (kinds[p] == WF_TOK_LBRACKET)
            {
                const uint32_t s = p + 1u;
                const uint32_t after = wf_b1d_skip_balanced(kinds, p, end_p, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
                const uint32_t e = after - 1u;
                const uint32_t ety = wf_ty_deref_ext(fc->eng, (cur_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, cur_ty) : cur_ty);
                const uint32_t size = wf_type_byte_size(fc->eng, ety);
                int64_t idx = 0;
                if (wf_b1d_extent_is_runtime(fc, kinds, datas, s, e) || !wf_try_const_expr_cold(fc->eng, s, e, &idx))
                {
                    idx = 0;
                    if (*count < BUSTER_WF_OFFSETOF_INDEXES)
                    {
                        indexes[*count] = (WfOffsetofIndex){
                            .s = s,
                            .e = e,
                            .size = size,
                        };
                        *count += 1u;
                    }
                    else
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "an offsetof with more than eight subscripts that are not constant");
                    }
                }
                p = after;
                total_off += (uint64_t)idx * (uint64_t)size;
                cur_ty = ety;
                continue;
            }
            p += 1u;
        }
        wf_expect(fc->eng, after_member, p);
        p = rp;
    }
    *pos_io = p;
    return (int64_t)total_off;
}

BUSTER_WF_COLD
static void wf_b1d_select_generic_branch_cold(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t g_pos, uint32_t limit,
                                              uint32_t* out_sel_s, uint32_t* out_sel_e, uint32_t* out_end_p)
{
    WfEngine* const eng = fc->eng;
    uint32_t sel_s = 0u;
    uint32_t sel_e = 0u;
    uint32_t end_p = g_pos + 1u;

    uint32_t p = g_pos + 1u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        end_p = rp;
        const uint32_t glim = rp > 0u ? rp - 1u : rp;
        const uint32_t ctrl_s = p + 1u;
        uint32_t q = wf_find_comma(kinds, ctrl_s, glim);
        const uint32_t ctrl_e = q;
        const uint32_t saved_u = eng->undo_count;
        const uint32_t saved_tag_u = eng->tag_undo_count;
        const WfType control = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e);
        wf_bind_pop_to(eng, saved_u);
        if (BUSTER_UNLIKELY(saved_tag_u < eng->tag_undo_count))
        {
            wf_tag_pop_to(eng, saved_tag_u);
        }

        if (q < glim && kinds[q] == WF_TOK_COMMA)
        {
            q += 1u;
        }
        (void)wf_generic_pick_cold(eng, q, glim, control, &sel_s, &sel_e);
    }
    *out_sel_s = sel_s;
    *out_sel_e = sel_e;
    *out_end_p = end_p;
}

// Whether the name ID is a function or a pointer to one.
static bool wf_b1d_is_function_value(const WfB1FnCtx* fc, uint32_t id)
{
    const bool local = wf_b1d_is_local_ident(fc->mc, id);
    const WfBind b = !local && id <= fc->eng->ident_count ? fc->eng->binds[id] : 0u;
    return local ? wf_ty_is_fnptr(fc->mc->loc_fast[id].wf_ty) : (wf_bind_sym_kind(b) == WF_SYM_FUNC || wf_ty_is_fnptr(wf_val_type(b)));
}

// The operand [S, E) of sizeof is only inferred, by functions that take any closing bracket for the open one.
BUSTER_WF_COLD
static void wf_b1d_check_nesting(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t s, uint32_t e)
{
    uint8_t open[64];
    uint32_t depth = 0u;
    for (uint32_t p = s; p < e && depth < sizeof(open); p += 1u)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE)
        {
            open[depth] = k == WF_TOK_LPAREN ? WF_TOK_RPAREN : k == WF_TOK_LBRACKET ? WF_TOK_RBRACKET : WF_TOK_RBRACE;
            depth += 1u;
        }
        else if (k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE)
        {
            wf_expect(fc->eng, depth != 0u && open[depth - 1u] == k, p);
            depth -= depth != 0u ? 1u : 0u;
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_b1d_expr_type_sizeof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                        uint32_t s, uint32_t e, bool is_alignof)
{
    uint32_t sz = 4u;
    if (s < e)
    {
        bool resolved = false;
        uint32_t p = s;
        if (kinds[p] == WF_TOK_LPAREN && !is_alignof)
        {
            const uint32_t rp = wf_b1d_skip_balanced(kinds, p, e, WF_TOK_LPAREN, WF_TOK_RPAREN);
            if (rp == e && wf_b1d_is_type_start_tok(fc, kinds, datas, p + 1u, rp > 0u ? rp - 1u : rp))
            {
                uint32_t tp = p + 1u;
                uint32_t wty = 0u;
                uint32_t oty = 0u;
                if (wf_b1d_parse_type_name(fc, kinds, datas, &tp, rp > 0u ? rp - 1u : rp, &wty, &oty))
                {
                    wf_expect(fc->eng, tp + 1u == rp, tp);
                    sz = is_alignof ? wf_type_align(fc->eng, wty) : wf_type_byte_size(fc->eng, wty);
                    resolved = true;
                }
            }
        }
        // Expression operand `sizeof expr` or `sizeof(expr)`: infer type without emitting IR!
        if (!resolved)
        {
            if (kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t rp = wf_b1d_skip_balanced(kinds, p, e, WF_TOK_LPAREN, WF_TOK_RPAREN);
                if (rp == e)
                {
                    p += 1u;
                    e = rp - 1u;
                }
            }
            // Functions and the alignment of an object or a string are the engine's to answer, below.
            const uint32_t name = p + (p < e && kinds[p] == WF_TOK_STAR ? 1u : 0u);
            const bool plain = name < e && kinds[name] == WF_TOK_IDENT && !wf_b1d_is_function_value(fc, datas[name]);
            if (p < e && kinds[p] == WF_TOK_STR && p + 1u == e && !is_alignof)
            {
                uint32_t sp = p;
                uint32_t sl = 0u;
                (void)wf_b1_decode_str_to_rodata(fc, kinds, datas, &sp, e, &sl, NULL);
                sz = sl;
            }
            else if (plain && name == p && p + 1u == e && !is_alignof)
            {
                const uint32_t id = datas[p];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id) && (fc->mc->loc_fast[id].aux & 3u) == 1u)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "sizeof a variable length array");
                }
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_fast[id].wf_ty;
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    if (b == 0u)
                    {
                        wf_fail_undeclared_cold(fc->eng, id, "use of undeclared identifier");
                    }
                    wty = wf_val_type(b);
                    // The type word of `int a[]` is that of `int a[0]`.
                    if (BUSTER_UNLIKELY((wty & BUSTER_WF_TY_ARRAY) != 0u && wf_opt_changes_later(fc->eng, id) && wf_type_byte_size(fc->eng, wty) == 0u))
                    {
                        wf_b1_error(fc->eng, "sizeof an array whose size is declared later");
                    }
                }
                const WfType type = wf_type_make(wty, wf_ident_code(fc->eng, id));
                sz = wf_type_byte_size(fc->eng, wty);
                wf_check_half_float(fc->eng, wty);
                if (BUSTER_UNLIKELY(wf_ty_may_be_incomplete(wty, sz) && !wf_type_complete(fc->eng, type)))
                {
                    wf_b1_error(fc->eng, wf_type_is_array(type) ? "sizeof or _Alignof of an array whose size is not known"
                                                                : "sizeof or _Alignof of an incomplete struct or union type");
                }
            }
            else if (plain && name != p && p + 2u == e)
            {
                const uint32_t id = datas[p + 1u];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_fast[id].wf_ty;
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    if (b == 0u)
                    {
                        wf_fail_undeclared_cold(fc->eng, id, "use of undeclared identifier");
                    }
                    wty = wf_val_type(b);
                }
                (void)wf_unary_invalid_cold(fc->eng, WF_TOK_STAR, wty);
                const WfType target = wf_type_target(fc->eng, wf_type_make(wty, wf_ident_code(fc->eng, id)));
                sz = is_alignof ? wf_type_alignment(fc->eng, target) : wf_type_byte_size(fc->eng, target.word);
                if (BUSTER_UNLIKELY(wf_ty_may_be_incomplete(target.word, sz)))
                {
                    sz = wf_sizeof_type_cold(fc->eng, target, sz, is_alignof);
                }
            }
            else
            {
                // Delegate complex sizeof(expr) / _Alignof(expr) to Wavefront's proven evaluator (syncing local bindings)!
                const uint32_t saved_u = fc->eng->undo_count;
                const uint32_t saved_tag_u = fc->eng->tag_undo_count;
                uint32_t dummy_next = s;
                sz = wf_eval_sizeof_size_cold(fc->eng, s > 0u ? (s - 1u) : s, fc->eng->tile->count, is_alignof, &dummy_next);
                wf_b1_refuse_varying(fc, fc->eng->sizeof_vla);
                wf_bind_pop_to(fc->eng, saved_u);
                if (BUSTER_UNLIKELY(saved_tag_u < fc->eng->tag_undo_count))
                {
                    wf_tag_pop_to(fc->eng, saved_tag_u);
                }
            }
        }
    }
    return sz;
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_b1d_eval_ident_fast(WfB1FnCtx* fc, uint32_t id)
{
    WfB1Val out = wf_b1_v_none();
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    const WfB1LocFast lf = id < mc->ident_cap ? mc->loc_fast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
    if ((lf.aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u)
    {
        const uint32_t oty = lf.aux >> 8;
        const uint16_t mfl = wf_b1_opt_mfl_fast(fc->opt, oty);
        if ((lf.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u)
        {
            const WfOptSsaVar* const sv = &fc->ssa->vars[lf.var_id];
            if (sv->is_stack_homed == 1u && (lf.aux & BUSTER_WF_B1_LOC_VLA) == 0u &&
                (lf.wf_ty & BUSTER_WF_TY_ARRAY) == 0u && sv->alloca_inst != BUSTER_WF_IR_VAL_NONE)
            {
                out = wf_b1_v_make_addr(WF_B1_V_ADDR, sv->alloca_inst, (int32_t)sv->alloca_off, lf.wf_ty, oty, mfl);
            }
            else
            {
                out = wf_b1_v_make_addr(WF_B1_V_VAR, lf.var_id, 0, lf.wf_ty, oty, mfl);
            }
        }
        else
        {
            out = wf_b1_v_make_addr(WF_B1_V_SYM, lf.var_id, 0, lf.wf_ty, oty, mfl);
        }
    }
    else if (id <= eng->ident_count)
    {
        const WfBind bv = eng->binds[id];
        const uint32_t bk = wf_bind_sym_kind(bv);
        if (wf_bind_is_imm(bv))
        {
            out = wf_b1_make_imm_i(wf_bind_fast_imm_i64(bv), wf_val_type(bv));
        }
        else if (wf_bind_is_enum_const(bv))
        {
            const uint32_t idx = wf_bind_enum_index(bv);
            const int64_t val = idx < eng->enum_const_count ? (int64_t)eng->enum_const_pool[idx] : 0;
            out = wf_b1_make_imm_i(val, wf_val_type(bv));
        }
        else if (bk == WF_SYM_FUNC)
        {
            if (BUSTER_UNLIKELY(id >= mc->ident_cap || mc->ident_fn_cache[id] == 0u))
            {
                wf_b1_refer(mc, id);
                wf_b1_materialize_proto(eng, id);
            }
            wf_check_half_float_fn(eng, id);
            const uint32_t f_wty = wf_val_type(bv);
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, true, wf_b1_ir_ty_from_wfty(eng, f_wty));
            wf_opt_ensure_ident_meta(eng, id);
            const uint32_t oty = (fc->opt != NULL && id < fc->opt->ident_meta_cap) ? fc->opt->ident_meta[id].opt_ty : 0u;
            out = wf_b1_v_make_fn_sym(sym, id, f_wty, oty);
        }
        else if (bk == WF_SYM_GLOBAL_DATA || bk == WF_SYM_GLOBAL_RODATA ||
                 bk == WF_SYM_GLOBAL_BSS || bk == WF_SYM_TLS)
        {
            const uint32_t g_wty = wf_val_type(bv);
            wf_check_half_float(eng, g_wty);
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, false, WF_IR_TY_PTR);
            wf_opt_ensure_ident_meta(eng, id);
            const uint32_t oty = (fc->opt != NULL && id < fc->opt->ident_meta_cap) ? fc->opt->ident_meta[id].opt_ty : 0u;
            out = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, g_wty, oty, wf_b1_opt_mfl_fast(fc->opt, oty));
        }
    }
    return out;
}
