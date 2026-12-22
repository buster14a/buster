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

static inline bool wf_b1d_is_local_ident(const WfB1ModuleCtx* mc, uint32_t id)
{
    return id != 0u && id < mc->ident_cap && (mc->loc_var[id] != UINT32_MAX || mc->loc_sym[id] != UINT32_MAX);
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

// Lazily run wf_structure_tile(eng) only if a function body actually needs tile->paren_depth / rbrace_b0_mask
// (local struct/union definition or _Generic or _Atomic(...) inside a function body).
static void wf_b1d_ensure_structured(WfEngine* eng, bool* io_structured)
{
    if (!(*io_structured))
    {
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        *io_structured = true;
    }
}

typedef struct WfB1dDeclSpec WfB1dDeclSpec;
struct WfB1dDeclSpec
{
    uint32_t wf_ty;
    uint32_t opt_ty;
    uint8_t quals;
    bool is_static;
    bool is_extern;
    bool is_typedef;
    bool is_inline;
    bool is_complex;
    bool seen;
};

static WfB1dDeclSpec wf_b1d_parse_decl_spec(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                            uint32_t* pos_io, uint32_t limit, bool* io_structured)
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
    bool has_explicit_ty = false;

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
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            ds.seen = true;
            p = wf_b1d_skip_attrs(kinds, p, limit);
        }
        else if (wf_tok_is_atomic_kw(k, datas[p]) ||
                 (k == WF_TOK_IDENT && opt != NULL && datas[p] == opt->id_atomic && opt->id_atomic != 0u))
        {
            ds.quals |= BUSTER_WF_OPT_Q_ATOMIC;
            ds.seen = true;
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                wf_b1d_ensure_structured(eng, io_structured);
                const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
                ds.wf_ty = wf_opt_parse_atomic_wf_ty_cold(eng, p + 1u, rp > 0u ? rp - 1u : rp);
                has_explicit_ty = true;
                p = rp;
            }
        }
        else if (k == WF_TOK_KW_COMPLEX)
        {
            wf_fail_cold(eng, "_Complex types are not supported (__STDC_NO_COMPLEX__ is defined)");
            ds.is_complex = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_VOID)
        {
            saw_void = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_BOOL)
        {
            saw_bool = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_CHAR)
        {
            saw_char = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SHORT)
        {
            saw_short = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT)
        {
            saw_int = true;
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
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_DOUBLE)
        {
            saw_double = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_FLOAT128 && !has_explicit_ty)
        {
            ds.wf_ty = wf_ty_float128();
            has_explicit_ty = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT128)
        {
            saw_i128 = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SIGNED)
        {
            saw_signed = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_UNSIGNED)
        {
            saw_unsigned = true;
            ds.seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION)
        {
            uint32_t sid = 0u;
            if (p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                (p + 2u >= limit || kinds[p + 2u] != WF_TOK_LBRACE) &&
                datas[p + 1u] <= eng->ident_count && wf_tag_struct_sid(eng, datas[p + 1u]) != 0u)
            {
                // Fast path (99.9% of function-body struct/union references): existing tag lookup, ZERO wf_structure_tile!
                sid = wf_tag_struct_sid(eng, datas[p + 1u]);
                p += 2u;
            }
            else
            {
                wf_b1d_ensure_structured(eng, io_structured);
                p += 1u;
                sid = wf_parse_struct_spec_cold(eng, &p, limit, k == WF_TOK_KW_UNION);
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
            ds.seen = true;
        }
        else if (k == WF_TOK_KW_ENUM)
        {
            wf_b1d_ensure_structured(eng, io_structured);
            p += 1u;
            const uint32_t ety = wf_parse_enum_body_cold(eng, &p, limit);
            ds.wf_ty = ety;
            has_explicit_ty = true;
            ds.seen = true;
        }
        else if (k == WF_TOK_KW_TYPEOF)
        {
            wf_b1d_ensure_structured(eng, io_structured);
            uint8_t ex = 0u;
            ds.wf_ty = wf_parse_typeof_cold(eng, &p, limit, &ex);
            has_explicit_ty = true;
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
            ds.wf_ty = wf_val_type(eng->binds[tid]);
            if (opt != NULL && tid < opt->ident_meta_cap)
            {
                ds.opt_ty = opt->ident_meta[tid].opt_ty;
            }
            has_explicit_ty = true;
            ds.seen = true;
        }
        else
        {
            break;
        }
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
    if (ds.seen && (ds.quals & BUSTER_WF_OPT_Q_ATOMIC) != 0u && ds.wf_ty != 0u)
    {
        ds.wf_ty = wf_atomic_adjust_type_cold(eng, ds.wf_ty);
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
            .pad0 = 0u,
            .target = target,
            .aux = 0u,
            .tbaa_class = BUSTER_WF_TBAA_POINTER,
            .align = 8u,
        };
        out = wf_opt_intern_type(opt, pt);
    }
    return out;
}

// Parse an abstract type name (for casts `(T)x`, `sizeof(T)`, `_Alignof(T)`, `va_arg(ap, T)`, compound literals `(T){}`).
BUSTER_WF_COLD
static bool wf_b1d_parse_type_name(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                   uint32_t* pos_io, uint32_t limit, uint32_t* out_wty, uint32_t* out_oty,
                                   bool* io_structured)
{
    bool ok = false;
    uint32_t p = *pos_io;
    const WfB1dDeclSpec ds = wf_b1d_parse_decl_spec(fc, kinds, datas, &p, limit, io_structured);
    if (ds.seen)
    {
        uint32_t wty = ds.wf_ty;
        uint32_t oty = ds.opt_ty;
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
                else
                {
                    break;
                }
            }
            wty = wf_ty_ptr(wty, 0u);
            oty = wf_b1d_intern_opt_ptr(fc->opt, oty, pq);
        }
        // Abstract function pointer `T (*)(...)`, `T (ATTR *)(...)`, or pointer-to-array `T (*)[N]`!
        if (p + 2u < limit && kinds[p] == WF_TOK_LPAREN)
        {
            const uint32_t inner_p = wf_b1d_skip_attrs(kinds, p + 1u, limit);
            if (inner_p < limit && kinds[inner_p] == WF_TOK_STAR)
            {
                const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
                uint32_t stars = 0u;
                for (uint32_t q = inner_p; q + 1u < rp; q += 1u)
                {
                    if (kinds[q] == WF_TOK_STAR)
                    {
                        stars += 1u;
                    }
                }
                p = rp;
                if (p < limit && kinds[p] == WF_TOK_LPAREN)
                {
                    p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
                    const bool fn_ret_void = wty == wf_ty_void();
                    wty = wf_ty_fnptr_sig_cold(fc->eng, wty, 0u);
                    if (fc->opt != NULL && fn_ret_void && stars == 1u)
                    {
                        const WfOptType ft = {
                            .kind = WF_OPT_TY_FUNC,
                            .quals = 0u,
                            .flags = BUSTER_WF_OPT_TF_RETURNS_VOID,
                            .pad0 = 0u,
                            .target = 0u,
                            .aux = 0u,
                            .tbaa_class = BUSTER_WF_TBAA_UNIVERSAL,
                            .align = 0u,
                        };
                        oty = wf_opt_intern_type(fc->opt, ft);
                    }
                    for (uint32_t s = 1u; s < stars; s += 1u)
                    {
                        wty = wf_ty_ptr(wty, 0u);
                    }
                }
                else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    uint32_t dims[8];
                    uint32_t nd = 0u;
                    while (p < limit && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t elem_cnt = 0u;
                        if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                        {
                            uint32_t ep = p;
                            const int64_t cv = wf_eval_const_expr_cold(fc->eng, p, limit, &ep);
                            elem_cnt = cv > 0 ? (uint32_t)cv : 0u;
                            p = ep;
                        }
                        if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        if (nd < 8u)
                        {
                            dims[nd++] = elem_cnt;
                        }
                    }
                    for (uint32_t di = nd; di > 0u; di -= 1u)
                    {
                        wty = wf_make_array_type_cold(fc->eng, wty, dims[di - 1u]);
                    }
                    if (stars == 1u && (wty & BUSTER_WF_TY_ARRAY) != 0u)
                    {
                        wty = (wty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                    }
                    else
                    {
                        for (uint32_t s = 0u; s < stars; s += 1u)
                        {
                            wty = wf_ty_ptr(wty, 0u);
                        }
                    }
                }
            }
        }
        else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
        {
            uint32_t dims[8];
            uint32_t nd = 0u;
            while (p < limit && kinds[p] == WF_TOK_LBRACKET)
            {
                p += 1u;
                uint32_t elem_cnt = 0u;
                if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                {
                    uint32_t ep = p;
                    const int64_t cv = wf_eval_const_expr_cold(fc->eng, p, limit, &ep);
                    elem_cnt = cv > 0 ? (uint32_t)cv : 0u;
                    p = ep;
                }
                if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                {
                    p += 1u;
                }
                if (nd < 8u)
                {
                    dims[nd++] = elem_cnt;
                }
            }
            for (uint32_t di = nd; di > 0u; di -= 1u)
            {
                wty = wf_make_array_type_cold(fc->eng, wty, dims[di - 1u]);
            }
        }
        *out_wty = wty;
        *out_oty = oty;
        *pos_io = p;
        ok = true;
    }
    return ok;
}

typedef struct WfB1dDeclarator WfB1dDeclarator;
struct WfB1dDeclarator
{
    uint32_t name_id;
    uint32_t wf_ty;
    uint32_t opt_ty;
    uint32_t vla_expr_s;
    uint32_t vla_expr_e;
    uint32_t vla_elem_sz;
    bool is_vla;
    bool is_unsized_arr;
    bool is_fn_proto;
    bool ok;
};

static WfB1dDeclarator wf_b1d_parse_declarator(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                               uint32_t base_wty, uint32_t base_oty, uint32_t* pos_io, uint32_t limit)
{
    WfB1dDeclarator d;
    memset(&d, 0, sizeof(d));
    uint32_t p = *pos_io;
    uint32_t wty = base_wty;
    uint32_t oty = base_oty;
    p = wf_b1d_skip_attrs(kinds, p, limit);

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
            else
            {
                break;
            }
        }
        wty = wf_ty_ptr(wty, 0u);
        oty = wf_b1d_intern_opt_ptr(fc->opt, oty, pq);
    }

    uint32_t inner_stars = 0u;
    uint32_t inner_dims[8];
    uint32_t inner_nd = 0u;
    bool grouped = false;
    bool nested_fnptr_ret = false;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        grouped = true;
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        uint32_t q = wf_b1d_skip_attrs(kinds, p + 1u, rp > 0u ? rp - 1u : rp);
        const uint32_t qlim = rp > 0u ? rp - 1u : rp;
        while (q < qlim && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                            kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT))
        {
            if (kinds[q] == WF_TOK_STAR)
            {
                inner_stars += 1u;
            }
            q += 1u;
            q = wf_b1d_skip_attrs(kinds, q, qlim);
        }
        if (q < qlim && kinds[q] == WF_TOK_LPAREN)
        {
            // Nested declarator e.g. `int (*(*p)(int, int))(int, int)`!
            const uint32_t irp = wf_b1d_skip_balanced(kinds, q, qlim, WF_TOK_LPAREN, WF_TOK_RPAREN);
            uint32_t iq = wf_b1d_skip_attrs(kinds, q + 1u, irp > 0u ? irp - 1u : irp);
            const uint32_t iqlim = irp > 0u ? irp - 1u : irp;
            while (iq < iqlim && kinds[iq] == WF_TOK_STAR)
            {
                iq += 1u;
            }
            if (iq < iqlim && kinds[iq] == WF_TOK_IDENT)
            {
                d.name_id = datas[iq++];
                d.ok = true;
            }
            q = irp;
            if (q < qlim && kinds[q] == WF_TOK_LPAREN)
            {
                nested_fnptr_ret = true;
                q = wf_b1d_skip_balanced(kinds, q, qlim, WF_TOK_LPAREN, WF_TOK_RPAREN);
            }
        }
        else if (q < qlim && kinds[q] == WF_TOK_IDENT)
        {
            d.name_id = datas[q++];
            d.ok = true;
        }
        while (q < qlim && kinds[q] == WF_TOK_LBRACKET)
        {
            q += 1u;
            uint32_t ec = 0u;
            if (q < qlim && kinds[q] != WF_TOK_RBRACKET)
            {
                uint32_t ep = q;
                const int64_t cv = wf_eval_const_expr_cold(fc->eng, q, qlim, &ep);
                ec = cv > 0 ? (uint32_t)cv : 0u;
                q = ep;
            }
            if (q < qlim && kinds[q] == WF_TOK_RBRACKET)
            {
                q += 1u;
            }
            if (inner_nd < 8u)
            {
                inner_dims[inner_nd++] = ec;
            }
        }
        p = rp;
    }
    else if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        d.name_id = datas[p++];
        d.ok = true;
    }

    // Trailing `(params)` or `[dims]`
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        if (grouped && inner_stars != 0u)
        {
            const bool fn_ret_void = wty == wf_ty_void();
            bool fn_opt_placeholder = false;
            wty = wf_ty_fnptr_sig_cold(fc->eng, wty, 0u);
            if (fc->opt != NULL && fn_ret_void && inner_stars == 1u && !nested_fnptr_ret)
            {
                const WfOptType ft = {
                    .kind = WF_OPT_TY_FUNC,
                    .quals = 0u,
                    .flags = BUSTER_WF_OPT_TF_RETURNS_VOID,
                    .pad0 = 0u,
                    .target = 0u,
                    .aux = 0u,
                    .tbaa_class = BUSTER_WF_TBAA_UNIVERSAL,
                    .align = 0u,
                };
                oty = wf_opt_intern_type(fc->opt, ft);
                fn_opt_placeholder = true;
            }
            if (nested_fnptr_ret)
            {
                wty = wf_ty_fnptr_sig_cold(fc->eng, wty, 0u);
            }
            else
            {
                for (uint32_t s = 1u; s < inner_stars; s += 1u)
                {
                    wty = wf_ty_ptr(wty, 0u);
                }
            }
            for (uint32_t di = inner_nd; di > 0u; di -= 1u)
            {
                wty = wf_make_array_type_cold(fc->eng, wty, inner_dims[di - 1u]);
                if (fn_opt_placeholder)
                {
                    oty = wf_opt_make_array(fc->opt, oty, inner_dims[di - 1u]);
                }
            }
        }
        else
        {
            d.is_fn_proto = true;
        }
    }
    else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
    {
        uint32_t dims[8];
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
                }
                if (nd < 8u)
                {
                    dims[nd++] = 0u;
                }
            }
            else
            {
                // Detect if dimension expression references any runtime local/global variable (VLA!).
                // Skip all tokens inside sizeof(...), _Alignof(...), or __builtin_offsetof(...)!
                bool is_rt = false;
                for (uint32_t t = es; t < ee; t += 1u)
                {
                    const uint8_t tk = kinds[t];
                    if (tk == WF_TOK_KW_SIZEOF || tk == WF_TOK_KW_ALIGNOF || tk == WF_TOK_KW_BUILTIN_OFFSETOF)
                    {
                        if (t + 1u < ee && kinds[t + 1u] == WF_TOK_LPAREN)
                        {
                            t = wf_b1d_skip_balanced(kinds, t + 1u, ee, WF_TOK_LPAREN, WF_TOK_RPAREN);
                            if (t > 0u)
                            {
                                t -= 1u;
                            }
                        }
                        else if (t + 1u < ee)
                        {
                            t += 1u;
                        }
                        continue;
                    }
                    if (tk == WF_TOK_IDENT)
                    {
                        const uint32_t id = datas[t];
                        if (wf_b1d_is_local_ident(fc->mc, id) ||
                            (id <= fc->eng->ident_count && !wf_val_is_imm(fc->eng->binds[id]) &&
                             wf_bind_sym_kind(fc->eng->binds[id]) != WF_SYM_TYPEDEF))
                        {
                            is_rt = true;
                            break;
                        }
                    }
                }
                if (is_rt && nd == 0u)
                {
                    d.is_vla = true;
                    d.vla_expr_s = es;
                    d.vla_expr_e = ee;
                    d.vla_elem_sz = wf_type_byte_size(fc->eng, wty);
                }
                else
                {
                    uint32_t ep = es;
                    const int64_t cv = wf_eval_const_expr_cold(fc->eng, es, ee, &ep);
                    if (nd < 8u)
                    {
                        dims[nd++] = cv > 0 ? (uint32_t)cv : 1u;
                    }
                }
            }
            p = br_close;
        }
        if (d.is_vla)
        {
            wty = wf_ty_ptr(wty, 0u);
        }
        else
        {
            for (uint32_t di = nd; di > 0u; di -= 1u)
            {
                wty = wf_make_array_type_cold(fc->eng, wty, dims[di - 1u]);
            }
            if (grouped && inner_stars != 0u)
            {
                if (inner_stars == 1u && (wty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    wty = (wty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                }
                else
                {
                    for (uint32_t s = 0u; s < inner_stars; s += 1u)
                    {
                        wty = wf_ty_ptr(wty, 0u);
                    }
                }
                for (uint32_t di = inner_nd; di > 0u; di -= 1u)
                {
                    wty = wf_make_array_type_cold(fc->eng, wty, inner_dims[di - 1u]);
                }
            }
        }
    }
    p = wf_b1d_skip_attrs(kinds, p, limit);
    d.wf_ty = wty;
    d.opt_ty = oty;
    *pos_io = p;
    return d;
}

// ---------------------------------------------------------------------------
// 3. Static Local Constant Initializer Helper (Handles `luaV_execute` disptab[] Too!)
// ---------------------------------------------------------------------------

// Whether a static initializer names a label. A `&&` after `)` may follow a cast, so it counts; the table below then
// refuses the initializer.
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
static bool wf_b1d_emit_blockaddr_table_local(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                              uint32_t name_id, uint32_t var_wty, uint32_t var_oty,
                                              uint32_t init_s, uint32_t init_e)
{
    // Handles `static const void *const disptab[N] = { &&L_0, &&L_1, ... };` (luaV_execute)!
    // Its elements are the pointers `&&label` alone: a difference, an offset or a cast (#5857) is refused.
    bool ok = false;
    uint32_t cnt = 0u;
    uint32_t q = init_s;
    if (q < init_e && kinds[q] == WF_TOK_LBRACE)
    {
        q += 1u;
    }
    const uint32_t elem_wty = (var_wty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_deref_ext(fc->eng, var_wty) : var_wty;
    bool plain = (elem_wty & BUSTER_WF_TY_PTR_MASK) != 0u;
    for (uint32_t t = q; t + 1u < init_e; t += 1u)
    {
        if (kinds[t] == WF_TOK_LAND)
        {
            const uint8_t before = t > init_s ? kinds[t - 1u] : WF_TOK_ASSIGN;
            const uint8_t after = t + 2u < init_e ? kinds[t + 2u] : WF_TOK_SEMI;
            plain = plain && (before == WF_TOK_LBRACE || before == WF_TOK_COMMA || before == WF_TOK_ASSIGN) &&
                    (after == WF_TOK_COMMA || after == WF_TOK_RBRACE || after == WF_TOK_SEMI);
        }
    }
    if (!plain)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "static initializer computes with label addresses");
        q = init_e;
    }
    for (uint32_t t = q; t + 1u < init_e && kinds[t] != WF_TOK_RBRACE; t += 1u)
    {
        if (kinds[t] == WF_TOK_LAND && kinds[t + 1u] == WF_TOK_IDENT)
        {
            cnt += 1u;
        }
    }
    if (cnt != 0u)
    {
        const uint32_t arr_wty = (var_wty & BUSTER_WF_TY_ARRAY) != 0u && wf_type_byte_size(fc->eng, var_wty) >= cnt * 8u
                                     ? var_wty
                                     : wf_make_array_type_cold(fc->eng, wf_ty_ptr(wf_ty_void(), 0u), cnt);
        const uint32_t sz = wf_type_byte_size(fc->eng, arr_wty);
        const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, WF_IR_TY_AGG, true, false, sz, 8u);
        if (vid != UINT32_MAX)
        {
            const uint32_t base_ptr = fc->ssa->vars[vid].alloca_inst;
            uint32_t idx = 0u;
            uint32_t t = q;
            while (t < init_e && kinds[t] != WF_TOK_RBRACE && wf_b1_ok(fc))
            {
                if (kinds[t] == WF_TOK_LAND && t + 1u < init_e && kinds[t + 1u] == WF_TOK_IDENT)
                {
                    const uint32_t lid = datas[t + 1u];
                    const uint32_t lbb = wf_b1_get_label_bb(fc, lid, true);
                    if (wf_b1_ok(fc))
                    {
                        const uint32_t ba = wf_b1_emit_checked(fc, WF_IR_OP_BLOCKADDR, WF_IR_TY_PTR, 0u,
                                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                               BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(lbb, 0u), 0u, 0u);
                        const uint32_t ep = wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)(idx * 8u));
                        (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, 0u, ep, ba, BUSTER_WF_IR_VAL_NONE,
                                                 0u, 0u, wf_ir_meta_pack(8u, 0u));
                    }
                    idx += 1u;
                    t += 2u;
                }
                else
                {
                    t += 1u;
                }
            }
            wf_b1_loc_bind(fc, name_id, vid, UINT32_MAX, arr_wty, var_oty, 0u);
            ok = wf_b1_ok(fc);
        }
    }
    return ok;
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
        const uint32_t mapped = fc->mc->objsym_to_sym[low];
        if (mapped != BUSTER_WF_IR_SYM_NONE && mapped < fc->mc->mod->sym_count)
        {
            result = mapped;
        }
    }
    return result;
}

BUSTER_WF_COLD
static bool wf_b1d_tokens_have_func_name(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas,
                                         uint32_t s, uint32_t e)
{
    bool result = false;
    if (eng->cur_fn_name_id != 0u)
    {
        for (uint32_t p = s; p < e && !result; p += 1u)
        {
            result = kinds[p] == WF_TOK_IDENT && wf_func_name_is_ident(eng, datas[p]);
        }
    }
    return result;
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
                                               uint32_t init_s, uint32_t init_e)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    uint32_t wty = *io_wty;
    const uint32_t al = wf_b1_pow2_align(wf_type_align(fc->eng, wty));
    char sname[64];
    const int sn = snprintf(sname, sizeof(sname), "__wf_sloc_%u_%u", fc->fn_desc->fn_index, fc->mc->static_loc_seq++);
    const uint32_t slen = sn > 0 ? (uint32_t)sn : 10u;
    (void)name_id;

    if (!has_init)
    {
        const uint32_t sz = wf_type_byte_size(fc->eng, wty);
        sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_BSS, al, NULL, sz == 0u ? 1u : sz);
    }
    else if (kinds[init_s] == WF_TOK_STR && (wty & BUSTER_WF_TY_ARRAY) != 0u)
    {
        uint32_t sp = init_s;
        uint32_t sl = 0u;
        bool sw = false;
        const uint32_t rsym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &sp, init_e, &sl, &sw);
        if (rsym != BUSTER_WF_IR_SYM_NONE)
        {
            uint32_t sz = wf_type_byte_size(fc->eng, wty);
            if (sz < sl)
            {
                wty = wf_make_array_type_cold(fc->eng, wf_ty_scalar(sw ? 2u : 0u, false), sw ? (sl / 4u) : sl);
                *io_wty = wty;
                sz = sl;
            }
            const size_t mark = fc->ssa->scratch.used;
            uint8_t* const buf = (uint8_t*)wf_opt_ir_arena_zalloc(&fc->ssa->scratch, (size_t)sz, 16u);
            if (buf != NULL)
            {
                const WfOptSymbol* const rs = &fc->mc->mod->syms[rsym];
                const uint32_t cp = sl < sz ? sl : sz;
                memcpy(buf, fc->mc->mod->data_pool + rs->data_off, cp);
                sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_DATA, al, buf, sz);
                fc->ssa->scratch.used = mark;
            }
        }
    }
    else
    {
        // Evaluate static constant initializer (scalar, pointer, or flat brace array/struct).
        uint32_t sz = wf_type_byte_size(fc->eng, wty);
        if (sz == 0u && kinds[init_s] == WF_TOK_LBRACE)
        {
            // Count top-level comma items for unsized static array `static int a[] = { 1, 2, 3 };`
            uint32_t items = 0u;
            uint32_t bd = 0u;
            uint32_t pd = 0u;
            bool any = false;
            for (uint32_t q = init_s + 1u; q < init_e; q += 1u)
            {
                const uint8_t qk = kinds[q];
                if (qk == WF_TOK_LBRACE)
                {
                    bd += 1u;
                    any = true;
                }
                else if (qk == WF_TOK_RBRACE)
                {
                    if (bd == 0u)
                    {
                        break;
                    }
                    bd -= 1u;
                }
                else if (qk == WF_TOK_LPAREN)
                {
                    pd += 1u;
                    any = true;
                }
                else if (qk == WF_TOK_RPAREN && pd > 0u)
                {
                    pd -= 1u;
                }
                else if (qk == WF_TOK_COMMA && bd == 0u && pd == 0u)
                {
                    items += 1u;
                }
                else
                {
                    any = true;
                }
            }
            const uint32_t n = any ? (items + 1u) : 1u;
            const uint32_t aid = wf_ty_arr_id(wty);
            const uint32_t ety = (aid != 0u && aid <= fc->eng->arr_count) ? fc->eng->arr_info[aid].elem_type : wf_ty_scalar(2u, false);
            wty = wf_make_array_type_cold(fc->eng, ety, n);
            *io_wty = wty;
            sz = wf_type_byte_size(fc->eng, wty);
        }
        if (sz == 0u)
        {
            sz = 8u;
        }
        const size_t mark = fc->ssa->scratch.used;
        uint8_t* const buf = (uint8_t*)wf_opt_ir_arena_zalloc(&fc->ssa->scratch, (size_t)sz, 16u);
        if (buf != NULL)
        {
            uint32_t rel_off[64];
            uint32_t rel_sym[64];
            int64_t rel_add[64];
            uint32_t nrel = 0u;
            const bool has_func_name = wf_b1d_tokens_have_func_name(fc->eng, kinds, datas, init_s, init_e);
            if (has_func_name)
            {
                // Let Wavefront's static initializer evaluator lay out the aggregate and resolve __func__ addresses.
                WfEngine* const eng = fc->eng;
                const uint32_t ro_align = wf_b1d_init_str_align(eng, kinds, init_s, init_e);
                const uint32_t saved_ro_used = eng->rodata_used;
                const uint32_t slice_ro_off = (saved_ro_used + ro_align - 1u) & ~(ro_align - 1u);
                bool ro_ok = slice_ro_off >= saved_ro_used;
                if (ro_ok && slice_ro_off > saved_ro_used)
                {
                    if (slice_ro_off <= eng->rodata_cap)
                    {
                        memset(eng->rodata + saved_ro_used, 0, (size_t)(slice_ro_off - saved_ro_used));
                        eng->rodata_used = slice_ro_off;
                    }
                    else
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "rodata capacity exceeded in static initializer");
                        ro_ok = false;
                    }
                }
                uint8_t* const saved_ds = eng->data_sec;
                const uint32_t saved_dc = eng->data_cap;
                const uint32_t saved_du = eng->data_used;
                WfObjReloc* const saved_drs = eng->data_relocs;
                const uint32_t saved_drc_cap = eng->data_reloc_cap;
                const uint32_t saved_drc = eng->data_reloc_count;
                const uint32_t saved_drm = eng->data_reloc_max_off;
                WfObjReloc temp_relocs[64];
                eng->data_sec = buf;
                eng->data_cap = sz;
                eng->data_used = 0u;
                eng->data_relocs = temp_relocs;
                eng->data_reloc_cap = (uint32_t)(sizeof(temp_relocs) / sizeof(temp_relocs[0]));
                eng->data_reloc_count = 0u;
                eng->data_reloc_max_off = 0u;
                uint32_t init_p = init_s;
                const uint32_t wr = ro_ok ? wf_init_global_mem_cold(eng, 0u, wty, &init_p, init_e) : 0u;
                const WfObjReloc* const init_relocs = eng->data_relocs;
                const uint32_t init_reloc_count = eng->data_reloc_count;
                eng->data_sec = saved_ds;
                eng->data_cap = saved_dc;
                eng->data_used = saved_du;
                eng->data_relocs = saved_drs;
                eng->data_reloc_cap = saved_drc_cap;
                eng->data_reloc_count = saved_drc;
                eng->data_reloc_max_off = saved_drm;
                uint32_t new_ro_sym = BUSTER_WF_IR_SYM_NONE;
                const uint32_t new_ro_len = eng->rodata_used > slice_ro_off ? eng->rodata_used - slice_ro_off : 0u;
                if (wr > sz)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "static initializer larger than object");
                }
                if (init_reloc_count > 64u)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "static initializer relocation capacity exceeded");
                }
                for (uint32_t ri = 0u; ri < init_reloc_count && ri < 64u && wf_b1_ok(fc); ri += 1u)
                {
                    const WfObjReloc r = init_relocs[ri];
                    uint32_t tsym = BUSTER_WF_IR_SYM_NONE;
                    int64_t tadd = (int64_t)r.addend;
                    if ((r.sym_idx & UINT32_C(0x80000000)) != 0u)
                    {
                        const uint32_t sec = r.sym_idx & UINT32_C(0x7fffffff);
                        if (sec == BUSTER_WF_SH_RODATA && r.addend >= 0)
                        {
                            if ((uint32_t)r.addend < slice_ro_off)
                            {
                                tsym = fc->mc->sym_rodata;
                            }
                            else if ((uint32_t)r.addend >= slice_ro_off && new_ro_len != 0u)
                            {
                                if (new_ro_sym == BUSTER_WF_IR_SYM_NONE)
                                {
                                    char rname[48];
                                    const int rn = snprintf(rname, sizeof(rname), "__wf_fn_ro_%u", fc->mc->anon_str_seq++);
                                    new_ro_sym = wf_opt_mod_add_global_unique(fc->mc->mod, rname, (uint32_t)(rn > 0 ? rn : 0),
                                                                              WF_IR_SYM_GLOBAL_RODATA, ro_align,
                                                                              eng->rodata + slice_ro_off, new_ro_len);
                                    if (new_ro_sym != BUSTER_WF_IR_SYM_NONE)
                                    {
                                        fc->mc->mod->syms[new_ro_sym].flags |= BUSTER_WF_IR_SYM_STATIC;
                                    }
                                }
                                tsym = new_ro_sym;
                                tadd = (int64_t)((uint32_t)r.addend - slice_ro_off);
                            }
                        }
                    }
                    else
                    {
                        tsym = wf_b1d_lower_sym_to_mod(fc, r.sym_idx);
                    }
                    if (tsym == BUSTER_WF_IR_SYM_NONE)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported static initializer address target in B1");
                    }
                    else
                    {
                        rel_off[nrel] = (uint32_t)r.offset;
                        rel_sym[nrel] = tsym;
                        rel_add[nrel] = tadd;
                        nrel += 1u;
                    }
                }
            }
            else if (kinds[init_s] != WF_TOK_LBRACE)
            {
                if (kinds[init_s] == WF_TOK_STR && (wty & BUSTER_WF_TY_PTR_MASK) != 0u)
                {
                    uint32_t sp = init_s;
                    const uint32_t ssym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &sp, init_e, NULL, NULL);
                    if (ssym != BUSTER_WF_IR_SYM_NONE && nrel < 64u)
                    {
                        rel_off[nrel] = 0u;
                        rel_sym[nrel] = ssym;
                        rel_add[nrel] = 0;
                        nrel += 1u;
                    }
                }
                else if (kinds[init_s] == WF_TOK_AMP && init_s + 1u < init_e && kinds[init_s + 1u] == WF_TOK_IDENT &&
                         (wty & BUSTER_WF_TY_PTR_MASK) != 0u)
                {
                    const uint32_t tid = datas[init_s + 1u];
                    const bool is_fn = tid <= fc->eng->ident_count && wf_bind_sym_kind(fc->eng->binds[tid]) == WF_SYM_FUNC;
                    const uint32_t tsym = wf_b1_get_or_add_ident_sym(fc->mc, tid, is_fn, WF_IR_TY_I32);
                    if (tsym != BUSTER_WF_IR_SYM_NONE && nrel < 64u)
                    {
                        rel_off[nrel] = 0u;
                        rel_sym[nrel] = tsym;
                        rel_add[nrel] = 0;
                        nrel += 1u;
                    }
                }
                else if (wf_ty_is_float128(wty))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "binary128 initializer refused in B1");
                }
                else if (wf_ty_is_float(wty) || wf_ty_is_ldouble(wty))
                {
                    long double ldv = 0.0L;
                    double dv = 0.0;
                    uint32_t q = init_s;
                    bool neg = false;
                    if (q < init_e && kinds[q] == WF_TOK_MINUS)
                    {
                        neg = true;
                        q += 1u;
                    }
                    if (q < init_e && kinds[q] == WF_TOK_FLOAT)
                    {
                        const uint32_t fid = datas[q];
                        if (fid < fc->eng->f64_count)
                        {
                            const uint8_t kind = fc->eng->f64_kind[fid];
                            if (kind == WF_FLOAT_LIT_LONG_DOUBLE)
                            {
                                ldv = wf_f64_literal_ldouble(fc->eng, fid);
                                dv = (double)ldv;
                            }
                            else if (kind == WF_FLOAT_LIT_FLOAT)
                            {
                                float fv = 0.0f;
                                const uint32_t fb = (uint32_t)fc->eng->f64_pool[fid];
                                memcpy(&fv, &fb, 4u);
                                dv = (double)fv;
                                ldv = (long double)fv;
                            }
                            else
                            {
                                memcpy(&dv, &fc->eng->f64_pool[fid], 8u);
                                ldv = (long double)dv;
                            }
                        }
                    }
                    else
                    {
                        uint32_t ep = q;
                        const int64_t iv = wf_eval_const_expr_cold(fc->eng, q, init_e, &ep);
                        dv = (double)iv;
                        ldv = (long double)iv;
                    }
                    if (neg)
                    {
                        dv = -dv;
                        ldv = -ldv;
                    }
                    if (wf_ty_is_ldouble(wty) && sz >= 16u)
                    {
                        wf_ldouble_store_bytes(buf, ldv);
                    }
                    else if (wf_ty_is_f64(wty) && sz >= 8u)
                    {
                        memcpy(buf, &dv, 8u);
                    }
                    else if (sz >= 4u)
                    {
                        const float fv = (float)ldv;
                        memcpy(buf, &fv, 4u);
                    }
                }
                else
                {
                    uint32_t ep = init_s;
                    const int64_t cv = wf_eval_const_expr_cold(fc->eng, init_s, init_e, &ep);
                    const uint32_t csz = sz > 8u ? 8u : sz;
                    memcpy(buf, &cv, csz);
                }
            }
            else
            {
                // Flat brace initializer for static local array/struct.
                const uint32_t aid = wf_ty_arr_id(wty);
                const uint32_t stride = (aid != 0u && aid <= fc->eng->arr_count && fc->eng->arr_info[aid].elem_stride != 0u)
                                            ? fc->eng->arr_info[aid].elem_stride
                                            : 4u;
                const uint32_t ety = (aid != 0u && aid <= fc->eng->arr_count) ? fc->eng->arr_info[aid].elem_type : wf_ty_scalar(2u, false);
                uint32_t q = init_s + 1u;
                uint32_t off = 0u;
                while (q < init_e && kinds[q] != WF_TOK_RBRACE && off + stride <= sz)
                {
                    if (kinds[q] == WF_TOK_COMMA)
                    {
                        q += 1u;
                        continue;
                    }
                    if (kinds[q] == WF_TOK_STR && (ety & BUSTER_WF_TY_PTR_MASK) != 0u && stride == 8u)
                    {
                        const uint32_t ssym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &q, init_e, NULL, NULL);
                        if (ssym != BUSTER_WF_IR_SYM_NONE && nrel < 64u)
                        {
                            rel_off[nrel] = off;
                            rel_sym[nrel] = ssym;
                            rel_add[nrel] = 0;
                            nrel += 1u;
                        }
                    }
                    else
                    {
                        uint32_t ep = q;
                        const int64_t cv = wf_eval_const_expr_cold(fc->eng, q, init_e, &ep);
                        const uint32_t csz = stride > 8u ? 8u : stride;
                        memcpy(buf + off, &cv, csz);
                        q = ep > q ? ep : (q + 1u);
                    }
                    off += stride;
                    if (q < init_e && kinds[q] == WF_TOK_COMMA)
                    {
                        q += 1u;
                    }
                }
            }
            sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_DATA, al, buf, sz);
            if (sym_id != BUSTER_WF_IR_SYM_NONE)
            {
                for (uint32_t ri = 0u; ri < nrel; ri += 1u)
                {
                    (void)wf_opt_mod_add_global_reloc(fc->mc->mod, sym_id, rel_off[ri], rel_sym[ri], rel_add[ri]);
                }
            }
            fc->ssa->scratch.used = mark;
        }
    }
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        fc->mc->mod->syms[sym_id].flags |= BUSTER_WF_IR_SYM_STATIC;
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "failed to create static local global");
    }
    return sym_id;
}


BUSTER_WF_COLD
static int64_t wf_b1d_eval_offsetof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                    uint32_t* pos_io, uint32_t limit, bool* io_structured)
{
    int64_t total_off = 0;
    uint32_t p = *pos_io + 1u; // skip __builtin_offsetof
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        const uint32_t end_p = rp > 0u ? rp - 1u : rp;
        p += 1u;
        uint32_t cur_ty = 0u;
        uint32_t cur_oty = 0u;
        (void)wf_b1d_parse_type_name(fc, kinds, datas, &p, end_p, &cur_ty, &cur_oty, io_structured);
        if (p < end_p && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        while (p < end_p)
        {
            if (kinds[p] == WF_TOK_DOT)
            {
                p += 1u;
                continue;
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfVal mf = wf_member_lookup(fc->eng, sid, datas[p++]);
                total_off += (int64_t)wf_val_disp(mf);
                cur_ty = wf_val_type(mf);
                continue;
            }
            if (kinds[p] == WF_TOK_LBRACKET)
            {
                p += 1u;
                uint32_t ep = p;
                const int64_t idx = wf_eval_const_expr_cold(fc->eng, p, end_p, &ep);
                p = ep;
                if (p < end_p && kinds[p] == WF_TOK_RBRACKET)
                {
                    p += 1u;
                }
                const uint32_t ety = wf_ty_deref_ext(fc->eng, (cur_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, cur_ty) : cur_ty);
                total_off += idx * (int64_t)wf_type_byte_size(fc->eng, ety);
                cur_ty = ety;
                continue;
            }
            p += 1u;
        }
        p = rp;
    }
    *pos_io = p;
    return total_off;
}

BUSTER_WF_COLD
static void wf_b1d_select_generic_branch_cold(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t g_pos, uint32_t limit,
                                              bool* io_structured, uint32_t* out_sel_s, uint32_t* out_sel_e,
                                              uint32_t* out_end_p)
{
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    uint32_t sel_s = 0u;
    uint32_t sel_e = 0u;
    uint32_t end_p = g_pos + 1u;

    wf_b1d_ensure_structured(eng, io_structured);
    uint32_t p = g_pos + 1u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        end_p = rp;
        const uint32_t glim = rp > 0u ? rp - 1u : rp;
        uint32_t q = p + 1u;
        uint32_t pd = 0u;
        const uint32_t ctrl_s = q;
        while (q < glim && !(kinds[q] == WF_TOK_COMMA && pd == 0u))
        {
            if (kinds[q] == WF_TOK_LPAREN)
            {
                pd += 1u;
            }
            else if (kinds[q] == WF_TOK_RPAREN && pd > 0u)
            {
                pd -= 1u;
            }
            q += 1u;
        }
        const uint32_t ctrl_e = q;
        const uint32_t saved_u = eng->undo_count;
        const uint32_t saved_tag_u = eng->tag_undo_count;
        uint8_t saved_ex[256];
        uint32_t saved_ex_ids[256];
        uint32_t saved_ex_n = 0u;
        for (uint32_t di = 0u; di < fc->loc_dirty_count; di += 1u)
        {
            const uint32_t id = fc->loc_dirty[di];
            if (wf_b1d_is_local_ident(mc, id))
            {
                wf_bind_push(eng, id, wf_bind_local_stack(0, mc->loc_wf_ty[id]));
                if (fc->opt != NULL && id <= eng->ident_count && saved_ex_n < 256u)
                {
                    saved_ex_ids[saved_ex_n] = id;
                    saved_ex[saved_ex_n] = (uint8_t)(eng->ident_ty_extra[id] & BUSTER_WF_IDENT_TY_MASK);
                    saved_ex_n += 1u;
                    uint8_t ex_v = 0u;
                    const uint32_t oty = mc->loc_opt_ty[id];
                    if (oty != 0u && oty < fc->opt->type_count)
                    {
                        const WfOptType* const ot = &fc->opt->types[oty];
                        if ((ot->quals & BUSTER_WF_OPT_Q_CONST) != 0u)
                        {
                            ex_v |= 8u;
                        }
                        if (ot->kind == WF_OPT_TY_POINTER && ot->target != 0u && ot->target < fc->opt->type_count)
                        {
                            const WfOptType* const pt = &fc->opt->types[ot->target];
                            if ((pt->quals & BUSTER_WF_OPT_Q_CONST) != 0u)
                            {
                                ex_v |= 1u;
                            }
                            if (pt->kind == WF_OPT_TY_SCHAR)
                            {
                                ex_v |= 2u;
                            }
                        }
                        else if (ot->kind == WF_OPT_TY_SCHAR)
                        {
                            ex_v |= 2u;
                        }
                        else if (ot->kind == WF_OPT_TY_LLONG || ot->kind == WF_OPT_TY_ULLONG)
                        {
                            ex_v |= 4u;
                        }
                    }
                    wf_set_ty_extra(eng, id, ex_v);
                }
            }
        }
        uint8_t ctrl_ex = 0u;
        bool ctrl_fn = false;
        const uint32_t ctrl_ty = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e, &ctrl_ex, &ctrl_fn);
        for (uint32_t si = 0u; si < saved_ex_n; si += 1u)
        {
            wf_set_ty_extra(eng, saved_ex_ids[si], saved_ex[si]);
        }
        wf_bind_pop_to(eng, saved_u);
        if (BUSTER_UNLIKELY(saved_tag_u < eng->tag_undo_count))
        {
            wf_tag_pop_to(eng, saved_tag_u);
        }

        const bool ctrl_is_ptr = (ctrl_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
        const bool ctrl_is_char = (!ctrl_is_ptr && (ctrl_ty & BUSTER_WF_TY_STRUCT) == 0u &&
                                   !wf_ty_is_float(ctrl_ty) && !wf_ty_is_bool(ctrl_ty) && (ctrl_ty & 3u) == 0u) ||
                                  (ctrl_is_ptr && ((ctrl_ty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) == 0u &&
                                   (ctrl_ty & BUSTER_WF_TY_STRUCT) == 0u);
        uint32_t match_s = 0u;
        uint32_t match_e = 0u;
        uint32_t def_s = 0u;
        uint32_t def_e = 0u;
        if (q < glim && kinds[q] == WF_TOK_COMMA)
        {
            q += 1u;
        }
        while (q < glim)
        {
            const uint32_t ts = q;
            const bool is_def = (kinds[q] == WF_TOK_KW_DEFAULT);
            uint32_t cpd = 0u;
            while (q < glim && !(kinds[q] == WF_TOK_COLON && cpd == 0u))
            {
                if (kinds[q] == WF_TOK_LPAREN)
                {
                    cpd += 1u;
                }
                else if (kinds[q] == WF_TOK_RPAREN && cpd > 0u)
                {
                    cpd -= 1u;
                }
                q += 1u;
            }
            const uint32_t te = q;
            if (q < glim && kinds[q] == WF_TOK_COLON)
            {
                q += 1u;
            }
            const uint32_t es = q;
            uint32_t epd = 0u;
            while (q < glim && !(kinds[q] == WF_TOK_COMMA && epd == 0u))
            {
                if (kinds[q] == WF_TOK_LPAREN)
                {
                    epd += 1u;
                }
                else if (kinds[q] == WF_TOK_RPAREN && epd > 0u)
                {
                    epd -= 1u;
                }
                q += 1u;
            }
            const uint32_t ee = q;
            if (q < glim && kinds[q] == WF_TOK_COMMA)
            {
                q += 1u;
            }
            if (is_def)
            {
                def_s = es;
                def_e = ee;
            }
            else if (match_s == 0u && te > ts)
            {
                uint32_t aty = 0u;
                uint32_t tp = ts;
                eng->last_ty_extra = 0u;
                if (wf_parse_type(eng, &tp, te, &aty, NULL, NULL, NULL))
                {
                    uint8_t aex = eng->last_ty_extra;
                    wf_parse_abstract_declarator_cold(eng, &tp, te, &aty, &aex);
                    const bool a_fnptr = wf_ty_is_fnptr(aty);
                    bool eq = ((aex & 24u) == 0u) && ((aty & BUSTER_WF_TY_ARRAY) == 0u);
                    if (eq)
                    {
                        if (ctrl_fn || a_fnptr)
                        {
                            eq = (ctrl_fn && a_fnptr);
                        }
                        else if ((ctrl_ty & BUSTER_WF_TY_STRUCT) != 0u || (aty & BUSTER_WF_TY_STRUCT) != 0u)
                        {
                            eq = (ctrl_ty == aty) && (((ctrl_ex ^ aex) & 1u) == 0u);
                        }
                        else if (ctrl_ty != aty)
                        {
                            eq = false;
                        }
                        else
                        {
                            if (ctrl_is_ptr && (((ctrl_ex ^ aex) & 1u) != 0u))
                            {
                                eq = false;
                            }
                            if (ctrl_is_char && (ctrl_ty & BUSTER_WF_TY_UNSIGNED) == 0u && (((ctrl_ex ^ aex) & 2u) != 0u))
                            {
                                eq = false;
                            }
                            if (!ctrl_is_ptr && !wf_ty_is_float(ctrl_ty) && (ctrl_ty & 3u) == 3u && (((ctrl_ex ^ aex) & 4u) != 0u))
                            {
                                eq = false;
                            }
                        }
                    }
                    if (eq)
                    {
                        match_s = es;
                        match_e = ee;
                    }
                }
            }
        }
        sel_s = match_s != 0u ? match_s : def_s;
        sel_e = match_s != 0u ? match_e : def_e;
    }
    *out_sel_s = sel_s;
    *out_sel_e = sel_e;
    *out_end_p = end_p;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_expr_type_sizeof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                        uint32_t s, uint32_t e, bool is_alignof, bool* io_structured)
{
    uint32_t sz = 4u;
    if (s < e)
    {
        bool resolved = false;
        uint32_t p = s;
        if (kinds[p] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_b1d_skip_balanced(kinds, p, e, WF_TOK_LPAREN, WF_TOK_RPAREN);
            if (rp == e && wf_b1d_is_type_start_tok(fc, kinds, datas, p + 1u, rp > 0u ? rp - 1u : rp))
            {
                uint32_t tp = p + 1u;
                uint32_t wty = 0u;
                uint32_t oty = 0u;
                if (wf_b1d_parse_type_name(fc, kinds, datas, &tp, rp > 0u ? rp - 1u : rp, &wty, &oty, io_structured))
                {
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
            if (p < e && kinds[p] == WF_TOK_STR && p + 1u == e)
            {
                uint32_t sp = p;
                uint32_t sl = 0u;
                (void)wf_b1_decode_str_to_rodata(fc, kinds, datas, &sp, e, &sl, NULL);
                sz = is_alignof ? 1u : sl;
            }
            else if (p < e && kinds[p] == WF_TOK_IDENT && p + 1u == e)
            {
                const uint32_t id = datas[p];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_wf_ty[id];
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    wty = wf_val_type(b);
                }
                sz = is_alignof ? wf_type_align(fc->eng, wty) : wf_type_byte_size(fc->eng, wty);
                if (BUSTER_UNLIKELY(is_alignof && fc->eng->fn_align_count != 0u))
                {
                    sz = wf_expr_fn_align_cold(fc->eng, kinds, datas, p, e, sz);
                }
            }
            else if (p < e && kinds[p] == WF_TOK_STAR && p + 1u < e && kinds[p + 1u] == WF_TOK_IDENT && p + 2u == e)
            {
                const uint32_t id = datas[p + 1u];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_wf_ty[id];
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    wty = wf_val_type(b);
                }
                const uint32_t dty = wf_ty_deref_ext(fc->eng, (wty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, wty) : wty);
                sz = is_alignof ? wf_type_align(fc->eng, dty) : wf_type_byte_size(fc->eng, dty);
            }
            else
            {
                // Delegate complex sizeof(expr) / _Alignof(expr) to Wavefront's proven evaluator (syncing local bindings)!
                wf_b1d_ensure_structured(fc->eng, io_structured);
                const uint32_t saved_u = fc->eng->undo_count;
                const uint32_t saved_tag_u = fc->eng->tag_undo_count;
                for (uint32_t di = 0u; di < fc->loc_dirty_count; di += 1u)
                {
                    const uint32_t id = fc->loc_dirty[di];
                    if (wf_b1d_is_local_ident(fc->mc, id))
                    {
                        wf_bind_push(fc->eng, id, wf_bind_local_stack(0, fc->mc->loc_wf_ty[id]));
                    }
                }
                uint32_t dummy_next = s;
                sz = wf_eval_sizeof_size_cold(fc->eng, s > 0u ? (s - 1u) : s, fc->eng->tile->count, is_alignof, &dummy_next);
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
static bool wf_b1d_eval_ident_fast(WfB1FnCtx* fc, uint32_t id, WfB1Val* out_v)
{
    bool ok = true;
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    if (id < mc->ident_cap && mc->loc_var[id] != UINT32_MAX)
    {
        const uint32_t oty = mc->loc_opt_ty[id];
        *out_v = wf_b1_v_make_addr(WF_B1_V_VAR, mc->loc_var[id], 0, mc->loc_wf_ty[id], oty,
                                   wf_b1_opt_mfl_fast(fc->opt, oty));
    }
    else if (id < mc->ident_cap && mc->loc_sym[id] != UINT32_MAX)
    {
        const uint32_t oty = mc->loc_opt_ty[id];
        *out_v = wf_b1_v_make_addr(WF_B1_V_SYM, mc->loc_sym[id], 0, mc->loc_wf_ty[id], oty,
                                   wf_b1_opt_mfl_fast(fc->opt, oty));
    }
    else if (id <= eng->ident_count)
    {
        const WfBind bv = eng->binds[id];
        const uint32_t bk = wf_bind_sym_kind(bv);
        if (wf_val_is_imm(bv))
        {
            *out_v = wf_b1_make_imm_i(wf_bind_fast_imm_i64(bv), wf_val_type(bv));
        }
        else if (wf_bind_is_enum_const(bv))
        {
            const uint32_t idx = wf_bind_enum_index(bv);
            const int64_t val = idx < eng->enum_const_count ? (int64_t)eng->enum_const_pool[idx] : 0;
            *out_v = wf_b1_make_imm_i(val, wf_val_type(bv));
        }
        else if (bk == WF_SYM_FUNC)
        {
            const uint32_t f_wty = wf_val_type(bv);
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, true, wf_b1_ir_ty_from_wfty(eng, f_wty));
            const uint32_t oty = (fc->opt != NULL && id < fc->opt->ident_meta_cap) ? fc->opt->ident_meta[id].opt_ty : 0u;
            *out_v = wf_b1_v_make_fn_sym(sym, id, f_wty, oty);
        }
        else if (bk == WF_SYM_GLOBAL_DATA || bk == WF_SYM_GLOBAL_RODATA ||
                 bk == WF_SYM_GLOBAL_BSS || bk == WF_SYM_TLS)
        {
            const uint32_t g_wty = wf_val_type(bv);
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, false, WF_IR_TY_PTR);
            const uint32_t oty = (fc->opt != NULL && id < fc->opt->ident_meta_cap) ? fc->opt->ident_meta[id].opt_ty : 0u;
            *out_v = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, g_wty, oty, wf_b1_opt_mfl_fast(fc->opt, oty));
        }
        else
        {
            ok = false;
        }
    }
    else
    {
        *out_v = wf_b1_v_none();
    }
    return ok;
}
