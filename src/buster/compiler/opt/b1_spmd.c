// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// _Foreach checks at the for reader, after binding the index, before lowering its condition.
// They concern the source. In particular a use that folds to a constant is still a use.
#pragma once

static bool wf_spmd_assign(uint8_t k)
{
    return (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) || k == WF_TOK_INC || k == WF_TOK_DEC;
}

enum WfSpmdCalls
{
    WF_SPMD_UNSEEN,
    WF_SPMD_ACTIVE,
    WF_SPMD_CHECKED,
};

static bool wf_spmd_known_call(const WfB1ModuleCtx* mc, uint32_t id);

// Member names, tags and labels have their own namespaces. In
// particular, the i in p->i cannot refer to an induction variable i.
static bool wf_spmd_label(const uint8_t* k, uint32_t i)
{
    bool label = false;
    if (k[i] == WF_TOK_IDENT && k[i + 1u] == WF_TOK_COLON)
    {
        const uint8_t t = k[i - 1u];
        label = t == WF_TOK_LBRACE || t == WF_TOK_RBRACE || t == WF_TOK_SEMI || t == WF_TOK_KW_ELSE ||
                t == WF_TOK_KW_DO;
        if (t == WF_TOK_COLON)
        {
            // A colon can also be the middle of a conditional expression.
            uint32_t p = i - 1u;
            while (p > 1u && k[p] != WF_TOK_LBRACE && k[p] != WF_TOK_SEMI && k[p] != WF_TOK_QUESTION)
            {
                p -= 1u;
            }
            label = k[p] != WF_TOK_QUESTION;
        }
        if (t == WF_TOK_RPAREN)
        {
            const uint32_t open = wf_group_start(k, i - 1u);
            const uint8_t before = open > 0u ? k[open - 1u] : 0u;
            label = before == WF_TOK_KW_IF || before == WF_TOK_KW_WHILE || before == WF_TOK_KW_FOR || before == WF_TOK_KW_SWITCH;
        }
    }
    return label;
}

static bool wf_spmd_ident(const uint8_t* k, uint32_t i)
{
    const uint8_t prev = k[i - 1u];
    return k[i] == WF_TOK_IDENT && prev != WF_TOK_DOT && prev != WF_TOK_ARROW && prev != WF_TOK_KW_GOTO &&
           prev != WF_TOK_KW_STRUCT && prev != WF_TOK_KW_UNION && prev != WF_TOK_KW_ENUM && !wf_spmd_label(k, i);
}

// Whether a parenthesized group [LP, AFTER) following a unary operator inside sizeof is a C cast `(type-name)`.
static bool wf_spmd_is_cast_paren(const WfEngine* eng, const WfB1ModuleCtx* mc, const uint8_t* k, const uint32_t* d,
                                  const uint32_t* bindings, const uint8_t* storage, const uint32_t* pids,
                                  uint32_t nparams, uint32_t lp, uint32_t after)
{
    bool cast = false;
    uint32_t q = lp + 1u;
    while (q + 1u < after && (k[q] == WF_TOK_KW_EXTENSION || k[q] == WF_TOK_KW_ATTRIBUTE))
    {
        q = k[q] == WF_TOK_KW_ATTRIBUTE && q + 1u < after && k[q + 1u] == WF_TOK_LPAREN
                ? wf_group_end(k, q + 1u, after)
                : q + 1u;
    }
    if (q + 1u < after)
    {
        if (wf_b1d_is_decl_spec_kw(k[q]))
        {
            cast = true;
        }
        else if (k[q] == WF_TOK_IDENT)
        {
            if (bindings != NULL && storage != NULL && bindings[q] != 0u)
            {
                cast = storage[bindings[q]] == WF_TOK_KW_TYPEDEF;
            }
            else if (eng != NULL && d != NULL && d[q] != 0u && d[q] <= eng->ident_count)
            {
                bool shadowed = mc != NULL && wf_b1d_is_local_ident(mc, d[q]);
                for (uint32_t pi = 0u; !shadowed && pi < nparams; pi += 1u)
                {
                    shadowed = pids[pi] == d[q];
                }
                cast = !shadowed && wf_bind_sym_kind(eng->binds[d[q]]) == WF_SYM_TYPEDEF;
            }
        }
    }
    return cast;
}

// End token (exclusive) of an unevaluated sizeof/_Alignof operand starting at I, or I if K[I] is not one.
// The ordinary reader checks these operands for type errors; their assignments and calls do not execute.
static uint32_t wf_spmd_unevaluated_end(const WfEngine* eng, const WfB1ModuleCtx* mc, const uint8_t* k, const uint32_t* d,
                                        const uint32_t* bindings, const uint8_t* storage, const uint32_t* pids,
                                        uint32_t nparams, uint32_t i, uint32_t end)
{
    uint32_t p = i;
    if (k[i] == WF_TOK_KW_ALIGNOF && i + 1u < end && k[i + 1u] == WF_TOK_LPAREN)
    {
        p = wf_group_end(k, i + 1u, end);
    }
    else if (k[i] == WF_TOK_KW_SIZEOF && i + 1u < end)
    {
        p = i + 1u;
        bool need_primary = true;
        bool allow_postfix = true;
        bool saw_unary_op = false;
        while (need_primary && p < end)
        {
            const uint8_t t = k[p];
            if (t == WF_TOK_LPAREN)
            {
                const uint32_t after = wf_group_end(k, p, end);
                if (after < end && k[after] == WF_TOK_LBRACE)
                {
                    p = wf_group_end(k, after, end);
                    need_primary = false;
                }
                else if (saw_unary_op && wf_spmd_is_cast_paren(eng, mc, k, d, bindings, storage, pids, nparams, p, after))
                {
                    p = after;
                }
                else
                {
                    p = after;
                    allow_postfix = p < end && (k[p] == WF_TOK_LPAREN || k[p] == WF_TOK_LBRACKET ||
                                                k[p] == WF_TOK_DOT || k[p] == WF_TOK_ARROW ||
                                                k[p] == WF_TOK_INC || k[p] == WF_TOK_DEC);
                    need_primary = false;
                }
            }
            else if (t == WF_TOK_KW_SIZEOF || t == WF_TOK_KW_ALIGNOF)
            {
                if (t == WF_TOK_KW_ALIGNOF && p + 1u < end && k[p + 1u] == WF_TOK_LPAREN)
                {
                    p = wf_group_end(k, p + 1u, end);
                    need_primary = false;
                    allow_postfix = false;
                }
                else
                {
                    saw_unary_op = false;
                    p += 1u;
                }
            }
            else if (t == WF_TOK_KW_GENERIC && p + 1u < end && k[p + 1u] == WF_TOK_LPAREN)
            {
                p = wf_group_end(k, p + 1u, end);
                need_primary = false;
            }
            else if (t == WF_TOK_KW_EXTENSION)
            {
                p += 1u;
            }
            else if (t == WF_TOK_PLUS || t == WF_TOK_MINUS || t == WF_TOK_LNOT || t == WF_TOK_BITNOT ||
                     t == WF_TOK_STAR || t == WF_TOK_AMP || t == WF_TOK_INC || t == WF_TOK_DEC ||
                     t == WF_TOK_KW_REAL || t == WF_TOK_KW_IMAG)
            {
                saw_unary_op = true;
                p += 1u;
            }
            else if (t == WF_TOK_STR)
            {
                while (p < end && k[p] == WF_TOK_STR)
                {
                    p += 1u;
                }
                need_primary = false;
            }
            else
            {
                p += 1u;
                need_primary = false;
            }
        }
        while (allow_postfix && p < end)
        {
            const uint8_t t = k[p];
            if (t == WF_TOK_LPAREN || t == WF_TOK_LBRACKET)
            {
                p = wf_group_end(k, p, end);
            }
            else if ((t == WF_TOK_DOT || t == WF_TOK_ARROW) && p + 1u < end)
            {
                p += 2u;
            }
            else if (t == WF_TOK_INC || t == WF_TOK_DEC)
            {
                p += 1u;
            }
            else
            {
                break;
            }
        }
    }
    return p;
}

// Qualifiers on a pointer's target, including ones hidden behind typedefs,
// are known on the draft accesses. Check before B1's refusal can send a
// region down the serial path, even at -O0.
static void wf_spmd_rows(const WfB1ModuleCtx* mc, const WfSpmdLoop* loop, uint32_t first, uint32_t name)
{
    WfEngine* const eng = mc->eng;
    const WfOptSsaBuilder* const ssa = mc->ssa;
    for (uint32_t i = first; i < ssa->draft_count && !eng->failed; i += 1u)
    {
        const WfOptInst ins = ssa->draft_inst[i];
        if (ins.op == WF_IR_OP_CALL_IND)
        {
            wf_spmd_error(eng, loop, name, "indirect call outside _Ordered");
        }
        else if (ins.op == WF_IR_OP_CALL)
        {
            if ((ssa->draft_aux[i].meta & BUSTER_WF_IR_CALL_KNOWN_PURE) == 0u)
            {
                // A function designator such as (*f) can still become a
                // direct call. Require the actual destination to be checked.
                const WfOptSymbol* const sym = &mc->mod->syms[ssa->draft_aux[i].alias_id];
                const uint8_t* const text = (const uint8_t*)mc->mod->str_pool + sym->name_off;
                const uint32_t id = wf_pp_intern_raw(eng, text, sym->name_len);
                const uint32_t raw = id < mc->ident_cap ? mc->ident_to_fn_desc[id] : 0u;
                if ((raw == 0u || eng->opt->store.fns[raw - 1u].spmd_calls != WF_SPMD_CHECKED) && !wf_spmd_known_call(mc, id))
                {
                    wf_spmd_error(eng, loop, id, "unchecked call outside _Ordered");
                }
            }
        }
        else if (ins.op == WF_IR_OP_SYSCALL)
        {
            wf_spmd_error(eng, loop, name, "system call outside _Ordered");
        }
        else if (ins.op == WF_IR_OP_ALLOCA && ins.op0 != BUSTER_WF_IR_VAL_NONE)
        {
            wf_spmd_error(eng, loop, name, "variable length array or alloca in the body");
        }
        else if ((ins.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || ins.op == WF_IR_OP_ATOMIC_LOAD ||
                 ins.op == WF_IR_OP_ATOMIC_STORE || ins.op == WF_IR_OP_ATOMIC_RMW || ins.op == WF_IR_OP_ATOMIC_CAS ||
                 ins.op == WF_IR_OP_FENCE)
        {
            wf_spmd_error(eng, loop, name, "volatile or atomic access");
        }
    }
}

static void wf_spmd_memory(WfB1FnCtx* fc, uint32_t body)
{
    for (const WfSpmdLoop* loop = fc->fn_desc->spmd; loop != NULL; loop = loop->next)
    {
        if (loop->body == body)
        {
            wf_spmd_rows(fc->mc, loop, loop->draft, loop->access);
            if (fc->eng->failed)
            {
                wf_b1_error_holds(fc->eng, false);
            }
        }
    }
}

static bool wf_spmd_forbidden(uint8_t t, uint32_t data)
{
    return wf_tok_is_atomic_kw(t, data) || t == WF_TOK_KW_ASM || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_STATIC ||
           (t >= WF_TOK_KW_ATOMIC_LOAD_N && t <= WF_TOK_KW_SYNC_SYNCHRONIZE) ||
           (t >= WF_TOK_KW_ATOMIC_EXCHANGE_N && t <= WF_TOK_KW_ATOMIC_FETCH_XOR);
}

// Treat parentheses on either side of an lvalue consistently. Stop at
// the delimiters of calls and conditions, e.g. if (flag) ++sum.
typedef struct WfSpmdUse WfSpmdUse;
struct WfSpmdUse
{
    uint32_t first;
    uint32_t after;
    uint8_t op;
    bool prefix;
    bool suffix;
};

static WfSpmdUse wf_spmd_use(const uint8_t* k, uint32_t first, uint32_t after)
{
    while (first > 1u && k[first - 1u] == WF_TOK_LPAREN && k[after] == WF_TOK_RPAREN)
    {
        const uint8_t t = k[first - 2u];
        if (t == WF_TOK_IDENT || t == WF_TOK_KW_IF || t == WF_TOK_KW_SWITCH || t == WF_TOK_KW_WHILE || t == WF_TOK_KW_FOR)
        {
            break;
        }
        first -= 1u;
        after += 1u;
    }
    const uint8_t before = k[first - 1u];
    const uint8_t next = k[after];
    const bool prefix = before == WF_TOK_INC || before == WF_TOK_DEC;
    const bool suffix = next == WF_TOK_INC || next == WF_TOK_DEC;
    const uint8_t op = prefix || suffix || next == WF_TOK_SUB_ASSIGN ? WF_TOK_ADD_ASSIGN : wf_spmd_assign(next) ? next : 0u;
    return (WfSpmdUse){ first, after, op, prefix, suffix };
}

static bool wf_spmd_address(const WfB1FnCtx* fc, uint32_t i)
{
    const uint8_t* const k = fc->eng->tok_kind;
    const uint8_t prev = i > 1u ? k[i - 2u] : 0u;
    bool address = k[i - 1u] == WF_TOK_AMP && prev != WF_TOK_IDENT && prev != WF_TOK_INC && prev != WF_TOK_DEC &&
                   prev != WF_TOK_RBRACKET && prev != WF_TOK_INT && prev != WF_TOK_INT64;
    if (address && prev == WF_TOK_RPAREN)
    {
        const uint32_t open = wf_group_start(k, i - 2u);
        address = wf_b1d_is_decl_stmt_start(fc, k, fc->eng->tok_data, open + 1u, i - 2u) ||
                  (open > 0u && k[open - 1u] == WF_TOK_KW_IF);
    }
    return address;
}

static void wf_spmd_peel(const uint8_t* k, uint32_t* first, uint32_t* end)
{
    while (*end > *first + 1u && k[*first] == WF_TOK_LPAREN && k[*end - 1u] == WF_TOK_RPAREN && wf_group_end(k, *first, *end) == *end)
    {
        *first += 1u;
        *end -= 1u;
    }
}

static bool wf_spmd_name(const WfEngine* eng, uint32_t first, uint32_t end, uint32_t id)
{
    wf_spmd_peel(eng->tok_kind, &first, &end);
    return end == first + 1u && eng->tok_kind[first] == WF_TOK_IDENT && eng->tok_data[first] == id;
}

// The assignment is the only allowed reference to a carried sum. Using
// its value, as in out[i] = (sum += x), would need a prefix scan.
static bool wf_spmd_reads_update(const uint8_t* k, WfSpmdUse use, uint32_t body)
{
    uint32_t first = use.first - use.prefix;
    while (first > body)
    {
        if (k[first - 1u] == WF_TOK_LPAREN)
        {
            first -= 1u;
        }
        else if (k[first - 1u] == WF_TOK_COMMA || k[first - 1u] == WF_TOK_COLON)
        {
            // The final operand of a comma or conditional expression gives
            // the enclosing value too. Look outside its parentheses and
            // distinguish a conditional's colon from a statement label.
            const bool colon = k[first - 1u] == WF_TOK_COLON;
            uint32_t p = first - 1u;
            bool question = false;
            while (p > body && k[p - 1u] != WF_TOK_LPAREN && k[p - 1u] != WF_TOK_LBRACKET &&
                   k[p - 1u] != WF_TOK_LBRACE && k[p - 1u] != WF_TOK_SEMI)
            {
                p -= 1u;
                question |= k[p] == WF_TOK_QUESTION;
                if (k[p] == WF_TOK_RPAREN || k[p] == WF_TOK_RBRACKET || k[p] == WF_TOK_RBRACE)
                {
                    p = wf_group_start(k, p);
                }
                else if (question && wf_spmd_assign(k[p]))
                {
                    break;
                }
            }
            if (colon && !question)
            {
                break;
            }
            first = p + (uint32_t)(question && wf_spmd_assign(k[p]));
        }
        else
        {
            break;
        }
    }
    const uint8_t prev = k[first - 1u];
    bool read = first > body && prev != WF_TOK_SEMI && prev != WF_TOK_COMMA && prev != WF_TOK_LBRACE &&
                prev != WF_TOK_RBRACE && prev != WF_TOK_RPAREN && prev != WF_TOK_KW_ELSE && prev != WF_TOK_COLON;
    if (use.prefix || use.suffix)
    {
        uint32_t after = use.after + use.suffix;
        while (k[after] == WF_TOK_RPAREN)
        {
            after += 1u;
        }
        read |= k[after] != WF_TOK_SEMI && k[after] != WF_TOK_COMMA;
    }
    return read;
}

// Calls are serial in S2. Falling back must still reject an unknown
// effect, and a call in the bound must be safe to evaluate only once.
static bool wf_spmd_known_call(const WfB1ModuleCtx* mc, uint32_t id)
{
    WfEngine* const eng = mc->eng;
    const uint32_t attrs = id < eng->opt->ident_meta_cap ? eng->opt->ident_meta[id].attr_flags : 0u;
    bool ok = (attrs & BUSTER_WF_LINK_SIDE_EFFECT_FREE) != 0u;
    const bool in_unit = id < mc->ident_cap && mc->ident_to_fn_desc[id] != 0u;
    if (!ok && !in_unit && id != 0u && id <= eng->ident_count)
    {
        typedef struct WfSpmdMathOp WfSpmdMathOp;
        struct WfSpmdMathOp
        {
            const char* name;
            uint8_t arity;
            bool is_double;
        };
        static const WfSpmdMathOp ops[] = {
            { "sqrt", 1u, true }, { "sqrtf", 1u, false },
            { "fabs", 1u, true }, { "fabsf", 1u, false },
            { "floor", 1u, true }, { "floorf", 1u, false },
            { "ceil", 1u, true }, { "ceilf", 1u, false },
            { "trunc", 1u, true }, { "truncf", 1u, false },
            { "rint", 1u, true }, { "rintf", 1u, false },
            { "fma", 3u, true }, { "fmaf", 3u, false },
            { "copysign", 2u, true }, { "copysignf", 2u, false },
        };
        if (wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC)
        {
            for (uint32_t i = 0u; i < sizeof(ops) / sizeof(ops[0]) && !ok; i += 1u)
            {
                if (wf_spmd_word(eng, id, ops[i].name))
                {
                    wf_b1_materialize_proto(eng, id);
                    const uint64_t fb = eng->binds[id];
                    const uint32_t want = wf_ty_float(ops[i].is_double);
                    if (wf_bind_sym_kind(fb) == WF_SYM_FUNC && !wf_bind_fn_is_open(eng, fb) && wf_val_type(fb) == want)
                    {
                        const uint32_t sidx = wf_bind_fn_call_sig(fb);
                        const WfFnSig* wf_sig = sidx != 0u && sidx <= eng->fn_sig_count ? &eng->fn_sigs[sidx] : NULL;
                        uint32_t plain = 0u;
                        uint32_t nparams = 0u;
                        bool sig_ok = false;
                        if (wf_sig != NULL)
                        {
                            nparams = wf_sig->nparams;
                            sig_ok = !wf_fn_sig_is_variadic(wf_sig) && !wf_fn_sig_is_old_style(wf_sig) && nparams == ops[i].arity;
                        }
                        else if (wf_bind_fn_has_plain_sig(fb))
                        {
                            plain = wf_bind_fn_plain_off(fb) + 1u;
                            nparams = wf_bind_fn_plain_nparams(fb);
                            sig_ok = nparams == ops[i].arity;
                        }
                        for (uint32_t pi = 0u; sig_ok && pi < nparams; pi += 1u)
                        {
                            const uint32_t pty = wf_sig != NULL
                                                     ? wf_fn_sig_param_type(eng, wf_sig, pi)
                                                     : wf_param_word_type(eng, eng->fn_sig_ext_words[plain - 1u + pi]);
                            sig_ok = pty == want;
                        }
                        ok = sig_ok;
                    }
                    break;
                }
            }
        }
    }
    return ok;
}

// The same place can be written as p[i], (p)[i] or *(p + i).
// Keep the full lvalue for the update and the subscript for conflict checks.
// A dereference without an offset and a direct member have subscript zero.
// Compare the entire path to the selected subobject. Leave one subscript
// for the affine check. The others must be fixed, and their positions must
// agree. In particular a[i].x, a[i].y and a[0].x[i] are distinct.
typedef struct WfSpmdPart WfSpmdPart;
struct WfSpmdPart
{
    const WfSpmdPart* prev;
    int64_t fixed;
    uint32_t member;
    bool selected;
};

static bool wf_spmd_same_part(const WfSpmdPart* a, const WfSpmdPart* b)
{
    while (a != b && a != NULL && b != NULL && a->member == b->member && a->fixed == b->fixed && a->selected == b->selected)
    {
        a = a->prev;
        b = b->prev;
    }
    return a == b;
}

typedef struct WfSpmdPlace WfSpmdPlace;
struct WfSpmdPlace
{
    WfSpmdUse use;
    const WfSpmdPart* part;
    uint32_t first;
    uint32_t end;
    bool memory;
    bool unknown;
};

// Append a field or an array dimension. Store fixed indices in the
// path and keep the one varying index separate for the affine check.
static void wf_spmd_part(WfEngine* eng, const WfSpmdLoop* loop, WfSpmdPlace* place,
                         uint32_t member, uint32_t first, uint32_t end, int64_t add)
{
    WfSpmdPart* const part = wf_grow_alloc_cold(eng, sizeof(*part));
    if (part == NULL)
    {
        wf_spmd_error(eng, loop, 0u, "no room for subobjects");
        place->unknown = true;
    }
    else
    {
        *part = (WfSpmdPart){ .prev = place->part, .member = member };
        if (member == 0u)
        {
            int64_t index = 0;
            if (first == end || wf_try_const_expr_cold(eng, first, end, &index))
            {
                part->fixed = (int64_t)((uint64_t)add + (uint64_t)index);
            }
            else
            {
                // Swap in a varying inner index only if the outer one is fixed.
                part->selected = true;
                if (place->first != place->end && !wf_try_const_expr_cold(eng, place->first, place->end, &part->fixed))
                {
                    place->unknown = true;
                }
                place->first = first;
                place->end = end;
            }
        }
        place->part = part;
    }
}

// A null loop asks only whether the parameter itself is assigned.
static WfSpmdPlace wf_spmd_place(WfEngine* eng, const WfSpmdLoop* loop, uint32_t i, uint32_t end)
{
    const uint8_t* const k = eng->tok_kind;
    const WfSpmdUse name = wf_spmd_use(k, i, i + 1u);
    const uint32_t a = name.first;
    const uint32_t b = name.after;
    const uint32_t ty = wf_val_type(eng->binds[eng->tok_data[i]]);
    const bool pointer = (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u;
    WfSpmdPlace place = { .use = name, .memory = true };
    if (b < end && k[b] == WF_TOK_LBRACKET)
    {
        const uint32_t after = wf_group_end(k, b, end);
        place.use = wf_spmd_use(k, a, after);
        place.first = b + 1u;
        place.end = after - 1u;
    }
    else if (pointer && a > 2u && k[a - 2u] == WF_TOK_STAR && k[a - 1u] == WF_TOK_LPAREN && b < end && k[b] == WF_TOK_PLUS)
    {
        const uint32_t after = wf_group_end(k, a - 1u, end);
        place.use = wf_spmd_use(k, a - 2u, after);
        place.first = b + 1u;
        place.end = after - 1u;
    }
    else if (pointer && a > 1u && k[a - 1u] == WF_TOK_PLUS && b < end && k[b] == WF_TOK_RPAREN)
    {
        const uint32_t open = wf_group_start(k, b);
        place.memory = open > 1u && k[open - 1u] == WF_TOK_STAR;
        if (place.memory)
        {
            place.use = wf_spmd_use(k, open - 1u, b + 1u);
            place.first = open + 1u;
            place.end = a - 1u;
        }
    }
    else if (a > 1u && k[a - 1u] == WF_TOK_STAR && !name.suffix &&
             (pointer || wf_bind_sym_kind(eng->binds[eng->tok_data[i]]) == WF_SYM_FUNC))
    {
        place.use = wf_spmd_use(k, a - 1u, b);
    }
    else
    {
        place.memory = b < end && (k[b] == WF_TOK_DOT || k[b] == WF_TOK_ARROW);
    }
    while (place.memory && loop != NULL && place.use.after < end)
    {
        const uint32_t p = place.use.after;
        const bool member = (k[p] == WF_TOK_DOT || k[p] == WF_TOK_ARROW) && p + 1u < end && k[p + 1u] == WF_TOK_IDENT;
        if (!member && k[p] != WF_TOK_LBRACKET)
        {
            break;
        }
        const uint32_t after = member ? p + 2u : wf_group_end(k, p, end);
        wf_spmd_part(eng, loop, &place, member ? eng->tok_data[p + 1u] : 0u, p + 1u, after - 1u, 0);
        place.use = wf_spmd_use(k, place.use.first, after);
    }
    return place;
}

static void wf_spmd_header(WfB1FnCtx* fc, WfSpmdLoop* loop, uint32_t init, uint32_t cond, uint32_t close)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    const uint32_t start = loop->start + 2u;
    uint32_t eq = init;
    for (uint32_t p = start; p < init; p = wf_group_end(k, p, init))
    {
        if (k[p] == WF_TOK_COMMA)
        {
            wf_spmd_error(eng, loop, 0u, "expected one index");
        }
        if (k[p] == WF_TOK_ASSIGN && eq == init)
        {
            eq = p;
        }
    }
    uint32_t lhs = start;
    uint32_t end = eq;
    wf_spmd_peel(k, &lhs, &end);
    const uint32_t id = end > lhs && eq + 1u < init && k[end - 1u] == WF_TOK_IDENT ? d[end - 1u] : 0u;
    const WfB1LocFast loc = fc->mc->loc_fast[id];
    const uint8_t ty = wf_b1_ir_ty_from_wfty(eng, loc.wf_ty);
    if (id == 0u || (loc.aux & (BUSTER_WF_B1_LOC_HAS_VAR | BUSTER_WF_B1_LOC_HAS_MFL)) != BUSTER_WF_B1_LOC_HAS_VAR ||
        ty < WF_IR_TY_I8 || ty > WF_IR_TY_I128 || (end != lhs + 1u && !wf_b1d_is_decl_stmt_start(fc, k, d, start, init)))
    {
        wf_spmd_error(eng, loop, id, "expected the initialization of one local integer index");
    }
    loop->index = id;
    loop->unsigned_index = wf_b1_wfty_is_unsigned(loc.wf_ty);
    loop->var = loc.var_id;
    loop->iv = UINT32_MAX;
    uint32_t first = init + 1u;
    end = cond;
    wf_spmd_peel(k, &first, &end);
    uint32_t cmp = end;
    for (uint32_t p = first; p < end; p = wf_group_end(k, p, end))
    {
        // A lower-precedence operator here makes the comparison a subexpression.
        if (k[p] == WF_TOK_COMMA || k[p] == WF_TOK_QUESTION || (k[p] >= WF_TOK_ASSIGN && k[p] <= WF_TOK_NE))
        {
            wf_spmd_error(eng, loop, id, "expected one comparison with the bound");
        }
        if (k[p] >= WF_TOK_LT && k[p] <= WF_TOK_GE)
        {
            if (cmp != end)
            {
                wf_spmd_error(eng, loop, id, "expected one comparison with the bound");
            }
            cmp = p;
        }
    }
    const bool left = wf_spmd_name(eng, first, cmp, id);
    const bool right = wf_spmd_name(eng, cmp + 1u, end, id);
    if (left == right || cmp == first || cmp + 1u >= end)
    {
        wf_spmd_error(eng, loop, id, "expected <, <=, > or >= against a bound");
    }
    const bool up = (k[cmp] <= WF_TOK_LE) == left;
    for (uint32_t i = left ? cmp + 1u : first; i < (left ? end : cmp) && !eng->failed; i += 1u)
    {
        const uint32_t uend = wf_spmd_unevaluated_end(eng, fc->mc, k, d, loop->bindings, loop->storage, NULL, 0u, i, left ? end : cmp);
        if (uend > i)
        {
            i = uend - 1u;
            continue;
        }
        if (wf_spmd_assign(k[i]) || (wf_spmd_ident(k, i) && d[i] == id))
        {
            wf_spmd_error(eng, loop, id, "the bound must be invariant");
        }
        if (wf_spmd_ident(k, i))
        {
            if (k[wf_spmd_use(k, i, i + 1u).after] == WF_TOK_LPAREN &&
                wf_bind_sym_kind(eng->binds[d[i]]) == WF_SYM_FUNC && !wf_spmd_known_call(fc->mc, d[i]))
            {
                wf_spmd_error(eng, loop, d[i], "call in the bound must be invariant");
            }
        }
    }
    first = cond + 1u;
    end = close;
    wf_spmd_peel(k, &first, &end);
    int64_t step = 0;
    if (end > first + 1u)
    {
        const bool prefix = k[first] == WF_TOK_INC || k[first] == WF_TOK_DEC;
        const uint32_t op = prefix ? first : wf_group_end(k, first, end);
        if (op < end && wf_spmd_name(eng, prefix ? first + 1u : first, prefix ? end : op, id))
        {
            if (prefix || op + 1u == end)
            {
                step = k[op] == WF_TOK_INC ? 1 : k[op] == WF_TOK_DEC ? -1 : 0;
            }
            else if (k[op] == WF_TOK_ADD_ASSIGN || k[op] == WF_TOK_SUB_ASSIGN)
            {
                int64_t amount = 0;
                if (wf_try_const_expr_cold(eng, op + 1u, end, &amount))
                {
                    step = k[op] == WF_TOK_SUB_ASSIGN ? (int64_t)(0u - (uint64_t)amount) : amount;
                }
            }
        }
    }
    if (step == 0 || (step > 0) != up)
    {
        wf_spmd_error(eng, loop, id, "expected a nonzero constant step towards the bound");
    }
    loop->step = step;
}

// A helper's base can be a global or a parameter, its subscript a
// constant or another parameter plus a constant. Parameter numbers
// are one-based. Arguments are substituted as we return up the path.
typedef struct WfSpmdAccess WfSpmdAccess;
struct WfSpmdAccess
{
    WfSpmdAccess* next;
    uint32_t id;
    uint32_t base;
    const WfSpmdPart* part;
    uint32_t sub;
    int64_t offset;
    bool write;
    bool guarded;
};

struct WfSpmdSummaries
{
    uint16_t* calls;
    uint32_t line;
    WfSpmdAccess* uses[];
};

typedef struct WfSpmdBody WfSpmdBody;
struct WfSpmdBody
{
    WfB1FnCtx* fc;
    WfSpmdLoop* loop;
    WfSpmdAccess* accesses;
    const uint32_t* params;
    uint32_t count;
    uint32_t cond_first;
    uint32_t cond_end;
    bool helper;
    bool unknown_write;
};

static uint32_t wf_spmd_param(const WfSpmdBody* body, uint32_t id)
{
    uint32_t number = 0u;
    for (uint32_t j = 0u; j < body->count; j += 1u)
    {
        if (body->params[j] == id)
        {
            number = j + 1u;
        }
    }
    // A parameter may have become a different pointer or subscript.
    // Substituting its original argument in that case is unsound.
    if (number != 0u)
    {
        WfEngine* const eng = body->fc->eng;
        const uint8_t* const k = eng->tok_kind;
        for (uint32_t i = 1u; i < body->loop->end; i += 1u)
        {
            if (wf_spmd_ident(k, i) && eng->tok_data[i] == id && body->loop->bindings[i] == 0u)
            {
                const WfSpmdPlace at = wf_spmd_place(eng, NULL, i, body->loop->end);
                if (!at.memory && (at.use.op != 0u || wf_spmd_address(body->fc, at.use.first)))
                {
                    number = UINT32_MAX;
                    break;
                }
            }
        }
    }
    return number;
}

static void wf_spmd_note(WfSpmdBody* body, WfSpmdAccess access)
{
    WfSpmdAccess* const a = wf_grow_alloc_cold(body->fc->eng, sizeof(*a));
    if (a == NULL)
    {
        wf_spmd_error(body->fc->eng, body->loop, access.id, "no room for array accesses");
    }
    else
    {
        *a = access;
        a->next = body->accesses;
        body->accesses = a;
    }
}

// A changed parameter or two varying offsets can hide a write. Carry
// one report per helper, without inventing a base for a hard error.
// UINT32_MAX is never a parameter number to substitute at a call.
static void wf_spmd_possible(WfSpmdBody* body, uint32_t id, bool suspect)
{
    WfEngine* const eng = body->fc->eng;
    if (suspect && eng->opt->cfg.spmd_report && !eng->failed)
    {
        if (!body->helper)
        {
            fprintf(stderr, "buster-opt: _Foreach at line %u, %.*s: possible overlap between iterations\n",
                    body->loop->line, (int)eng->ident_str_len[id], (const char*)wf_ident_ptr(eng, id));
        }
        else if (!body->unknown_write)
        {
            body->unknown_write = true;
            wf_spmd_note(body, (WfSpmdAccess){ .id = id, .base = UINT32_MAX, .write = true });
        }
    }
}

// Global names stay global on the way out of a callee. A parameter
// or an outer local of the caller can have the same spelling.
static uint32_t wf_spmd_base(const WfSpmdBody* body, uint32_t id)
{
    const WfB1LocFast loc = body->fc->mc->loc_fast[id];
    return body->helper ? wf_spmd_param(body, id) : (loc.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u;
}

// An assignment to the bound is an error even in a conditional arm.
// Check the same object and constant element after substituting arguments
// as for a write in the region. Merely storing through a pointer does
// not change the value of that pointer.
static void wf_spmd_bound(WfSpmdBody* body, const WfSpmdAccess* dst, int64_t element, bool direct)
{
    WfEngine* const eng = body->fc->eng;
    const uint8_t* const k = eng->tok_kind;
    for (uint32_t i = body->cond_first; i < body->cond_end && !eng->failed; i += 1u)
    {
        const uint32_t uend = wf_spmd_unevaluated_end(eng, body->fc->mc, k, eng->tok_data, body->loop->bindings, body->loop->storage, NULL, 0u, i, body->cond_end);
        if (uend > i)
        {
            i = uend - 1u;
        }
        else if (wf_spmd_ident(k, i) && eng->tok_data[i] == dst->id && wf_spmd_base(body, dst->id) == dst->base)
        {
            const WfSpmdPlace src = wf_spmd_place(eng, body->loop, i, body->cond_end);
            const uint32_t ty = wf_val_type(eng->binds[dst->id]);
            int64_t offset = 0;
            const bool fixed = src.first == src.end || wf_try_const_expr_cold(eng, src.first, src.end, &offset);
            if (direct || (!src.unknown && wf_spmd_same_part(src.part, dst->part) && fixed && offset == element &&
                           (src.memory || (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == 0u)))
            {
                wf_spmd_error(eng, body->loop, dst->id, "the body assigns an object used by the bound");
            }
        }
    }
}

static bool wf_spmd_subscript(const WfSpmdBody* body, uint32_t s, uint32_t e, uint32_t id)
{
    const WfEngine* const eng = body->fc->eng;
    wf_spmd_peel(eng->tok_kind, &s, &e);
    return e == s + 1u && eng->tok_kind[s] == WF_TOK_IDENT && eng->tok_data[s] == id &&
           body->loop->bindings[s] < body->loop->body;
}

// Only the two unconditional conflicts of the contract are errors. No alias analysis here.
static void wf_spmd_access(WfSpmdBody* body, WfSpmdAccess access, uint32_t s, uint32_t e)
{
    const uint32_t id = access.id;
    const uint32_t base = access.base;
    const int64_t add = access.offset;
    const bool write = access.write;
    const bool guarded = access.guarded;
    WfB1FnCtx* const fc = body->fc;
    WfSpmdLoop* const loop = body->loop;
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    wf_spmd_peel(k, &s, &e);
    uint32_t index = loop->index;
    if (body->helper)
    {
        for (uint32_t j = s; j < e; j += 1u)
        {
            if (wf_spmd_ident(k, j) && loop->bindings[j] == 0u && wf_spmd_param(body, d[j]) != 0u)
            {
                index = d[j];
                break;
            }
        }
    }
    int64_t off = 0;
    bool affine = wf_spmd_subscript(body, s, e, index);
    for (uint32_t j = s; j < e && !affine; j = wf_group_end(k, j, e))
    {
        if (j > s && (k[j] == WF_TOK_PLUS || k[j] == WF_TOK_MINUS) && j + 1u < e)
        {
            if (wf_spmd_subscript(body, s, j, index))
            {
                affine = wf_try_const_expr_cold(eng, j, e, &off);
                for (uint32_t p = j + 1u; affine && p < e; p = wf_group_end(k, p, e))
                {
                    if ((k[p] >= WF_TOK_ASSIGN && k[p] < WF_TOK_PLUS) || k[p] == WF_TOK_COMMA)
                    {
                        affine = false;
                    }
                }
            }
            else if (k[j] == WF_TOK_PLUS && wf_spmd_subscript(body, j + 1u, e, index))
            {
                affine = wf_try_const_expr_cold(eng, s, j, &off);
            }
        }
    }
    if (!affine || loop->access == 0u)
    {
        loop->access = id;
    }
    off = (int64_t)((uint64_t)off + (uint64_t)add);
    bool suspect = false;
    if (body->helper)
    {
        int64_t constant = 0;
        if (affine || s == e || wf_try_const_expr_cold(eng, s, e, &constant))
        {
            const uint32_t sub = affine ? wf_spmd_param(body, index) : 0u;
            const int64_t offset = affine ? off : (int64_t)((uint64_t)constant + (uint64_t)add);
            bool seen = false;
            for (const WfSpmdAccess* a = body->accesses; a != NULL && !seen; a = a->next)
            {
                seen = a->id == id && a->base == base && wf_spmd_same_part(a->part, access.part) && a->sub == sub &&
                       a->offset == offset && a->write == write && a->guarded == guarded;
            }
            if (base == UINT32_MAX || sub == UINT32_MAX)
            {
                suspect = write;
            }
            else if (!seen)
            {
                access.sub = sub;
                access.offset = offset;
                wf_spmd_note(body, access);
            }
        }
        else
        {
            suspect = write;
        }
    }
    else if (affine)
    {
        const uint64_t stride = loop->step > 0 ? (uint64_t)loop->step : 0u - (uint64_t)loop->step;
        for (const WfSpmdAccess* a = body->accesses; a != NULL; a = a->next)
        {
            const uint64_t dist = off >= a->offset ? (uint64_t)off - (uint64_t)a->offset : (uint64_t)a->offset - (uint64_t)off;
            if (id == a->id && base == a->base && (write || a->write) && dist != 0u && stride != 0u &&
                wf_spmd_same_part(a->part, access.part) && dist % stride == 0u)
            {
                if (!guarded && !a->guarded)
                {
                    wf_spmd_error(eng, loop, id, "overlapping accesses in different iterations");
                }
                suspect = true;
            }
        }
        access.offset = off;
        wf_spmd_note(body, access);
    }
    else if (write)
    {
        int64_t value = 0;
        const bool constant = s == e || wf_try_const_expr_cold(eng, s, e, &value);
        if (constant)
        {
            wf_spmd_bound(body, &access, (int64_t)((uint64_t)add + (uint64_t)value), false);
        }
        bool shared = s < e;
        for (uint32_t j = s; j < e; j += 1u)
        {
            if ((wf_spmd_ident(k, j) && (loop->bindings[j] >= loop->body || d[j] == loop->index ||
                                          (fc->mc->loc_fast[d[j]].aux & BUSTER_WF_B1_LOC_HAS_VAR) == 0u)) ||
                k[j] == WF_TOK_LBRACKET || wf_spmd_assign(k[j]))
            {
                shared = false;
            }
        }
        if (!guarded && (constant || shared))
        {
            wf_spmd_error(eng, loop, id, "every iteration writes the same address");
        }
        suspect = true;
    }
    wf_spmd_possible(body, id, suspect);
}

// Skip nested groups when finding an actual argument.
static void wf_spmd_actual(const WfSpmdBody* body, uint32_t open, uint32_t number, uint32_t* first, uint32_t* after)
{
    const uint8_t* const k = body->fc->eng->tok_kind;
    const uint32_t end = wf_group_end(k, open, body->loop->end) - 1u;
    uint32_t start = open + 1u;
    uint32_t p = start;
    for (; p < end; p = wf_group_end(k, p, end))
    {
        if (k[p] == WF_TOK_COMMA)
        {
            if (number == 1u)
            {
                break;
            }
            number -= 1u;
            start = p + 1u;
        }
    }
    *first = number == 1u ? start : p;
    *after = p;
    wf_spmd_peel(k, first, after);
}

// For p[j + c], add the argument's displacement to j + c. Keep at
// most one nonconstant term. Two varying terms cannot prove a conflict.
static bool wf_spmd_shift(WfEngine* eng, uint32_t i, uint32_t e, uint32_t* sub, uint32_t* end, int64_t* add)
{
    int64_t d = 0;
    bool ok = i < e;
    if (ok && wf_try_const_expr_cold(eng, i, e, &d))
    {
        *add = (int64_t)((uint64_t)*add + (uint64_t)d);
    }
    else if (ok)
    {
        if (*sub != *end)
        {
            ok = wf_try_const_expr_cold(eng, *sub, *end, &d);
            if (ok)
            {
                *add = (int64_t)((uint64_t)*add + (uint64_t)d);
            }
        }
        *sub = i;
        *end = e;
    }
    return ok;
}

// In i + p only p can be the pointer. The region's own declarations
// belong to each iteration, and cannot name a shared base.
static uint32_t wf_spmd_pointer_name(const WfSpmdBody* body, uint32_t p, uint32_t e, bool address)
{
    const WfEngine* const eng = body->fc->eng;
    wf_spmd_peel(eng->tok_kind, &p, &e);
    uint32_t id = 0u;
    if (p + 1u == e && eng->tok_kind[p] == WF_TOK_IDENT && body->loop->bindings[p] < body->loop->body)
    {
        const uint32_t name = eng->tok_data[p];
        const uint32_t ty = wf_val_type(eng->binds[name]);
        if (address || (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u)
        {
            id = name;
        }
    }
    return id;
}

static uint32_t wf_spmd_pointer(const WfSpmdBody* body, uint32_t open, uint32_t number,
                                uint32_t* sub, uint32_t* end, WfSpmdAccess* access)
{
    int64_t* const add = &access->offset;
    WfEngine* const eng = body->fc->eng;
    const uint8_t* const k = eng->tok_kind;
    uint32_t p, e;
    wf_spmd_actual(body, open, number, &p, &e);
    bool address = p < e && k[p] == WF_TOK_AMP;
    if (address)
    {
        p += 1u;
        wf_spmd_peel(k, &p, &e);
        if (p < e && k[p] == WF_TOK_STAR)
        {
            address = false;
            p += 1u;
            wf_spmd_peel(k, &p, &e);
        }
    }
    uint32_t after = p < e ? wf_group_end(k, p, e) : e;
    uint32_t id = wf_spmd_pointer_name(body, p, after, address || (after < e && k[after] == WF_TOK_DOT));
    WfSpmdPlace array = { 0 };
    if (!address && id != 0u && after < e && access->part == NULL &&
        (k[after] == WF_TOK_DOT || k[after] == WF_TOK_ARROW || k[after] == WF_TOK_LBRACKET))
    {
        uint32_t name = p;
        uint32_t to = after;
        wf_spmd_peel(k, &name, &to);
        array = wf_spmd_place(eng, body->loop, name, e);
        after = array.use.after;
    }
    // Passing the address of a field to a helper that dereferences
    // its argument transfers the entire selection to the caller.
    if (address && id != 0u && after < e && access->part == NULL && *sub == *end && *add == 0)
    {
        uint32_t name = p;
        uint32_t to = after;
        wf_spmd_peel(k, &name, &to);
        const WfSpmdPlace place = wf_spmd_place(eng, body->loop, name, e);
        if (place.part != NULL && !place.unknown && place.use.after >= e)
        {
            access->part = place.part;
            *sub = place.first;
            *end = place.end;
            after = e;
        }
    }
    if (address && after < e && k[after] == WF_TOK_LBRACKET)
    {
        const uint32_t close = wf_group_end(k, after, e);
        if (id != 0u && !wf_spmd_shift(eng, after + 1u, close - 1u, sub, end, add))
        {
            id = 0u;
        }
        after = close;
    }
    if (after < e)
    {
        // p + i ? x : y does not have p as its base.
        bool ok = k[after] == WF_TOK_PLUS || k[after] == WF_TOK_MINUS;
        for (uint32_t j = after + 1u; ok && j < e; j = wf_group_end(k, j, e))
        {
            ok = k[j] != WF_TOK_QUESTION && !(k[j] >= WF_TOK_ASSIGN && k[j] < WF_TOK_PLUS);
        }
        if (ok && id != 0u)
        {
            const uint32_t i = k[after] == WF_TOK_MINUS ? after : after + 1u;
            ok = wf_spmd_shift(eng, i, e, sub, end, add);
        }
        else if (ok && !address && k[after] == WF_TOK_PLUS)
        {
            id = wf_spmd_pointer_name(body, after + 1u, e, false);
            ok = id != 0u && wf_spmd_shift(eng, p, after, sub, end, add);
        }
        id = ok ? id : 0u;
    }
    if (array.memory && id != 0u)
    {
        // The helper indexes the array or pointer held in this field.
        wf_spmd_part(eng, body->loop, &array, 0u, *sub, *end, *add);
        if (array.unknown)
        {
            id = 0u;
        }
        else
        {
            access->part = array.part;
            if (!array.part->selected)
            {
                *add = 0;
            }
            *sub = array.first;
            *end = array.end;
        }
    }
    return id;
}

// Substituting a constant for the helper's inner index can leave
// the outer one varying. Copy just the affected part of the summary.
// Its next use may pass a different argument.
static void wf_spmd_reselect(WfSpmdBody* body, WfSpmdAccess* access, const WfSpmdPart* at, bool selected, int64_t fixed)
{
    const WfSpmdPart** dst = &access->part;
    for (const WfSpmdPart* p = access->part; p != NULL; p = p->prev)
    {
        WfSpmdPart* const copy = wf_grow_alloc_cold(body->fc->eng, sizeof(*copy));
        if (copy == NULL)
        {
            wf_spmd_error(body->fc->eng, body->loop, access->id, "no room for subobjects");
            break;
        }
        *copy = *p;
        *dst = copy;
        dst = &copy->prev;
        if (p == at)
        {
            copy->selected = selected;
            copy->fixed = fixed;
            break;
        }
    }
}

static void wf_spmd_apply(WfSpmdBody* body, uint32_t fi, uint32_t open, bool guarded)
{
    WfB1ModuleCtx* const mc = body->fc->mc;
    for (const WfSpmdAccess* a = mc->spmd == NULL ? NULL : mc->spmd->uses[fi]; a != NULL; a = a->next)
    {
        if (a->base == UINT32_MAX)
        {
            wf_spmd_possible(body, a->id, true);
            continue;
        }
        WfSpmdAccess access = { .id = a->id, .part = a->part, .offset = a->offset,
                                 .write = a->write, .guarded = guarded || a->guarded };
        uint32_t s = 0u;
        uint32_t e = 0u;
        if (a->sub != 0u)
        {
            wf_spmd_actual(body, open, a->sub, &s, &e);
            if (s == e)
            {
                wf_spmd_possible(body, a->id, a->write);
                continue;
            }
        }
        // In p[k].a[j], moving p shifts k, never j.
        const WfSpmdPart* inner = a->part;
        while (inner != NULL && !inner->selected)
        {
            inner = inner->prev;
        }
        uint32_t outer = 0u;
        uint32_t last = 0u;
        if (inner != NULL)
        {
            access.offset = inner->fixed;
        }
        if (a->base != 0u)
        {
            access.id = wf_spmd_pointer(body, open, a->base, inner != NULL ? &outer : &s, inner != NULL ? &last : &e, &access);
            if (access.id == 0u)
            {
                wf_spmd_possible(body, a->id, a->write);
                continue;
            }
            access.base = wf_spmd_base(body, access.id);
        }
        if (inner != NULL)
        {
            int64_t index = 0;
            if (s == e || wf_try_const_expr_cold(mc->eng, s, e, &index))
            {
                wf_spmd_reselect(body, &access, inner, false, (int64_t)((uint64_t)index + (uint64_t)a->offset));
                s = outer;
                e = last;
            }
            else if (outer != last)
            {
                wf_spmd_possible(body, a->id, a->write);
                continue;
            }
            else
            {
                if (inner->fixed != access.offset)
                {
                    wf_spmd_reselect(body, &access, inner, true, access.offset);
                }
                access.offset = a->offset;
            }
        }
        wf_spmd_access(body, access, s, e);
    }
}

static uint32_t wf_spmd_comma_decl_head(const WfB1FnCtx* fc, const uint8_t* k, const uint32_t* d, const uint32_t* bindings,
                                        const WfSpmdLoop* loop, uint32_t comma)
{
    uint32_t head = 0u;
    uint32_t p = comma;
    uint32_t qdepth = 0u;
    bool in_ternary = false;
    while (p > 0u)
    {
        p -= 1u;
        const uint8_t t = k[p];
        if (t == WF_TOK_RPAREN || t == WF_TOK_RBRACKET || t == WF_TOK_RBRACE)
        {
            const uint32_t start = wf_group_start(k, p);
            if (start >= p)
            {
                break;
            }
            if (t == WF_TOK_RBRACE)
            {
                bool stmt_block = start == 0u;
                if (!stmt_block)
                {
                    const uint8_t prev = k[start - 1u];
                    if (prev == WF_TOK_SEMI || prev == WF_TOK_LBRACE || prev == WF_TOK_RBRACE ||
                        prev == WF_TOK_KW_ELSE || prev == WF_TOK_KW_DO || prev == WF_TOK_COLON)
                    {
                        stmt_block = true;
                    }
                    else if (prev == WF_TOK_RPAREN)
                    {
                        const uint32_t lp = wf_group_start(k, start - 1u);
                        const uint8_t before = lp > 0u ? k[lp - 1u] : 0u;
                        stmt_block = before == WF_TOK_KW_IF || before == WF_TOK_KW_WHILE ||
                                     before == WF_TOK_KW_FOR || before == WF_TOK_KW_SWITCH;
                    }
                }
                if (stmt_block)
                {
                    head = p + 1u;
                    break;
                }
            }
            p = start;
        }
        else if (t == WF_TOK_COLON)
        {
            if (p > 0u && (k[p - 1u] == WF_TOK_KW_DEFAULT || (p > 1u && wf_spmd_label(k, p - 1u))))
            {
                head = p + 1u;
                break;
            }
            qdepth += 1u;
        }
        else if (t == WF_TOK_QUESTION)
        {
            if (qdepth == 0u)
            {
                in_ternary = true;
                break;
            }
            qdepth -= 1u;
        }
        else if (t == WF_TOK_SEMI || t == WF_TOK_LBRACE || t == WF_TOK_LPAREN)
        {
            if (t == WF_TOK_LPAREN && (p == 0u || k[p - 1u] != WF_TOK_KW_FOR))
            {
                break;
            }
            head = p + 1u;
            break;
        }
    }
    if (in_ternary || head == 0u || head >= comma)
    {
        head = 0u;
    }
    else
    {
        while (head < comma && (k[head] == WF_TOK_KW_EXTENSION || k[head] == WF_TOK_KW_ATTRIBUTE))
        {
            head = k[head] == WF_TOK_KW_ATTRIBUTE && head + 1u < comma && k[head + 1u] == WF_TOK_LPAREN
                       ? wf_group_end(k, head + 1u, comma)
                       : head + 1u;
        }
        const bool is_decl = head < comma &&
                             (k[head] == WF_TOK_IDENT && bindings[head] != 0u
                                  ? loop->storage[bindings[head]] == WF_TOK_KW_TYPEDEF
                                  : wf_b1d_is_decl_stmt_start(fc, k, d, head, comma));
        if (!is_decl)
        {
            head = 0u;
        }
    }
    return head;
}

static bool wf_spmd_is_decl_prefix(const WfB1FnCtx* fc, const uint8_t* k, const uint32_t* d, const uint32_t* bindings,
                                   const WfSpmdLoop* loop, uint32_t pos, uint32_t limit)
{
    uint32_t before = pos;
    while (before > 0u)
    {
        if (k[before] == WF_TOK_STAR || k[before] == WF_TOK_LPAREN)
        {
            before -= 1u;
        }
        else if ((k[before] == WF_TOK_KW_CONST || k[before] == WF_TOK_KW_VOLATILE ||
                  k[before] == WF_TOK_KW_RESTRICT) &&
                 before > 1u &&
                 (k[before - 1u] == WF_TOK_STAR || k[before - 1u] == WF_TOK_KW_CONST ||
                  k[before - 1u] == WF_TOK_KW_VOLATILE || k[before - 1u] == WF_TOK_KW_RESTRICT))
        {
            before -= 1u;
        }
        else
        {
            break;
        }
    }
    bool decl = false;
    if (k[before] == WF_TOK_RBRACE)
    {
        const uint32_t open = wf_group_start(k, before);
        const uint32_t kw = open > 1u && k[open - 1u] == WF_TOK_IDENT ? open - 2u : (open > 0u ? open - 1u : 0u);
        decl = open > 0u && (k[kw] == WF_TOK_KW_STRUCT || k[kw] == WF_TOK_KW_UNION || k[kw] == WF_TOK_KW_ENUM);
    }
    else
    {
        const bool tag_type = k[before] == WF_TOK_IDENT && before > 0u &&
                              (k[before - 1u] == WF_TOK_KW_STRUCT || k[before - 1u] == WF_TOK_KW_UNION ||
                               k[before - 1u] == WF_TOK_KW_ENUM);
        decl = tag_type ||
               (k[before] == WF_TOK_IDENT && bindings[before] != 0u
                    ? loop->storage[bindings[before]] == WF_TOK_KW_TYPEDEF
                    : wf_b1d_is_decl_stmt_start(fc, k, d, before, limit));
    }
    if (!decl && k[before] == WF_TOK_COMMA)
    {
        decl = wf_spmd_comma_decl_head(fc, k, d, bindings, loop, before) != 0u;
    }
    return decl;
}

static bool wf_spmd_is_param_list_open(const WfB1FnCtx* fc, const uint8_t* k, const uint32_t* d, const uint32_t* bindings,
                                       const WfSpmdLoop* loop, uint32_t lp)
{
    bool is_param = false;
    uint32_t cur = lp - 1u;
    if (k[cur] == WF_TOK_RPAREN)
    {
        while (cur > 1u && (k[cur] == WF_TOK_RPAREN || k[cur] == WF_TOK_RBRACKET))
        {
            const uint32_t start = wf_group_start(k, cur);
            if (start >= cur)
            {
                break;
            }
            cur = start - 1u;
        }
        is_param = cur > 0u && wf_spmd_is_decl_prefix(fc, k, d, bindings, loop, cur, lp);
    }
    else if (k[cur] == WF_TOK_IDENT && cur > 1u)
    {
        is_param = wf_spmd_is_decl_prefix(fc, k, d, bindings, loop, cur - 1u, lp);
    }
    return is_param;
}

static uint32_t wf_spmd_param_list_end(const WfB1FnCtx* fc, const WfEngine* eng, const uint32_t* bindings,
                                       const WfSpmdLoop* loop, uint32_t pos, uint32_t end)
{
    const uint8_t* const k = eng->tok_kind;
    uint32_t limit = end;
    if (eng->tile->paren_depth[pos] > 0u)
    {
        uint32_t lp = pos;
        while (lp > 1u)
        {
            lp -= 1u;
            if (k[lp] == WF_TOK_RPAREN || k[lp] == WF_TOK_RBRACE || k[lp] == WF_TOK_RBRACKET)
            {
                const uint32_t start = wf_group_start(k, lp);
                if (start >= lp)
                {
                    break;
                }
                lp = start;
            }
            else if (k[lp] == WF_TOK_LBRACE)
            {
                break;
            }
            else if (k[lp] == WF_TOK_LPAREN)
            {
                const bool is_for = k[lp - 1u] == WF_TOK_KW_FOR;
                const bool is_stmt_expr = lp + 1u < end && k[lp + 1u] == WF_TOK_LBRACE;
                if (is_for || is_stmt_expr)
                {
                    break;
                }
                if (wf_spmd_is_param_list_open(fc, k, eng->tok_data, bindings, loop, lp))
                {
                    const uint32_t param_end = wf_group_end(k, lp, end);
                    if (param_end < limit && (param_end >= end || k[param_end] != WF_TOK_LBRACE))
                    {
                        limit = param_end;
                    }
                    break;
                }
            }
        }
    }
    return limit;
}

static void wf_spmd_bind_name(const WfEngine* eng, uint32_t* bindings, uint32_t decl_tok, uint32_t scope_tok, uint32_t limit)
{
    const uint32_t* const d = eng->tok_data;
    const __m128i depth = _mm_set1_epi8((char)eng->tile->brace_depth[scope_tok]);
    const __m512i name = _mm512_set1_epi32((int)d[decl_tok]);
    for (uint32_t j = decl_tok; j < limit; j += 16u)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, limit - j < 16u ? limit - j : 16u);
        const __m128i levels = _mm_maskz_loadu_epi8(live, eng->tile->brace_depth + j);
        const uint32_t ends = (uint32_t)live & (uint32_t)_mm_cmplt_epu8_mask(levels, depth);
        const __mmask16 scope = ends == 0u ? live : (__mmask16)((ends & (0u - ends)) - 1u);
        const __mmask16 same = _mm512_mask_cmpeq_epi32_mask(scope, _mm512_maskz_loadu_epi32(scope, d + j), name);
        _mm512_mask_storeu_epi32(bindings + j, same, _mm512_set1_epi32((int)decl_tok));
        if (ends != 0u)
        {
            break;
        }
    }
}

// Mark each use with its declaration, including uses in the initializer.
// The scope of the declaration hides the outer name, even for an address
// taken outside the region. All the function's loops use the same map.
static uint32_t* wf_spmd_locals(WfB1FnCtx* fc, WfSpmdLoop* loop, uint32_t end)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    const size_t slots = (size_t)end + 1u;
    uint32_t* const bindings = wf_grow_alloc_cold(eng, slots * (sizeof(*bindings) + sizeof(*loop->storage)));
    if (bindings == NULL)
    {
        wf_spmd_error(eng, loop, 0u, "no room for the region's bindings");
    }
    else
    {
        memset(bindings, 0, slots * (sizeof(*bindings) + sizeof(*loop->storage)));
        loop->storage = (uint8_t*)(void*)(bindings + slots);
        uint32_t header_end = 0u;
        uint32_t scope_end = 0u;
        uint32_t stmt_end_stk[64];
        uint32_t stmt_sp = 0u;
        uint32_t sub_start_stk[64];
        uint32_t sub_sp = 0u;
        uint32_t overflow_until = 0u;
        for (uint32_t i = 1u; i < end; i += 1u)
        {
            while (stmt_sp > 0u && i >= stmt_end_stk[stmt_sp - 1u])
            {
                stmt_sp -= 1u;
            }
            while (sub_sp > 0u && i > sub_start_stk[sub_sp - 1u])
            {
                sub_sp -= 1u;
            }
            if (overflow_until != 0u && i >= overflow_until)
            {
                overflow_until = 0u;
            }
            if (sub_sp > 0u && i == sub_start_stk[sub_sp - 1u])
            {
                sub_sp -= 1u;
                if (k[i] != WF_TOK_LBRACE)
                {
                    const uint32_t sub_end = wf_whole_stmt_end_cold(eng, i, end);
                    const uint32_t lim = stmt_sp > 0u && stmt_end_stk[stmt_sp - 1u] < sub_end ? stmt_end_stk[stmt_sp - 1u] : sub_end;
                    if (stmt_sp < 64u)
                    {
                        stmt_end_stk[stmt_sp++] = lim;
                    }
                    else if (lim > overflow_until)
                    {
                        overflow_until = lim;
                    }
                }
            }
            const bool is_cond_stmt = (k[i] == WF_TOK_KW_IF || k[i] == WF_TOK_KW_SWITCH ||
                                       k[i] == WF_TOK_KW_WHILE || k[i] == WF_TOK_KW_FOR) &&
                                      i + 1u < end && k[i + 1u] == WF_TOK_LPAREN;
            if (is_cond_stmt)
            {
                const uint32_t whole = wf_whole_stmt_end_cold(eng, i, end);
                const uint32_t h_end = wf_group_end(k, i + 1u, end);
                if (k[i] == WF_TOK_KW_FOR)
                {
                    header_end = h_end;
                    scope_end = whole;
                }
                const uint32_t lim = stmt_sp > 0u && stmt_end_stk[stmt_sp - 1u] < whole ? stmt_end_stk[stmt_sp - 1u] : whole;
                if (stmt_sp < 64u)
                {
                    stmt_end_stk[stmt_sp++] = lim;
                }
                else if (lim > overflow_until)
                {
                    overflow_until = lim;
                }
                if (h_end < lim)
                {
                    if (sub_sp < 64u)
                    {
                        sub_start_stk[sub_sp++] = h_end;
                    }
                    else if (lim > overflow_until)
                    {
                        overflow_until = lim;
                    }
                }
            }
            else if (k[i] == WF_TOK_KW_DO || (k[i] == WF_TOK_KW_ELSE && i + 1u < end))
            {
                const uint32_t whole = wf_whole_stmt_end_cold(eng, k[i] == WF_TOK_KW_DO ? i : i + 1u, end);
                const uint32_t lim = stmt_sp > 0u && stmt_end_stk[stmt_sp - 1u] < whole ? stmt_end_stk[stmt_sp - 1u] : whole;
                if (stmt_sp < 64u)
                {
                    stmt_end_stk[stmt_sp++] = lim;
                }
                else if (lim > overflow_until)
                {
                    overflow_until = lim;
                }
                if (k[i] == WF_TOK_KW_DO && i + 1u < lim)
                {
                    if (sub_sp < 64u)
                    {
                        sub_start_stk[sub_sp++] = i + 1u;
                    }
                    else if (lim > overflow_until)
                    {
                        overflow_until = lim;
                    }
                }
            }
            if (k[i] == WF_TOK_KW_ENUM && overflow_until == 0u)
            {
                uint32_t ep = i + 1u;
                if (ep < end && k[ep] == WF_TOK_IDENT)
                {
                    ep += 1u;
                }
                if (ep < end && k[ep] == WF_TOK_LBRACE)
                {
                    const uint32_t eend = wf_group_end(k, ep, end);
                    const uint8_t edepth = ep + 1u < eend ? eng->tile->brace_depth[ep + 1u] : 0u;
                    const uint32_t stmt_limit = stmt_sp > 0u && stmt_end_stk[stmt_sp - 1u] < end ? stmt_end_stk[stmt_sp - 1u] : end;
                    const uint32_t enum_limit = wf_spmd_param_list_end(fc, eng, bindings, loop, i, stmt_limit);
                    for (uint32_t ei = ep + 1u; ei < eend; ei += 1u)
                    {
                        if (k[ei] == WF_TOK_IDENT && eng->tile->brace_depth[ei] == edepth &&
                            (ei == ep + 1u || k[ei - 1u] == WF_TOK_COMMA))
                        {
                            loop->storage[ei] = WF_TOK_KW_ENUM;
                            wf_spmd_bind_name(eng, bindings, ei, i, enum_limit);
                        }
                    }
                }
            }
            if (k[i] != WF_TOK_IDENT || bindings[i] == i)
            {
                continue;
            }
            uint32_t before = i - 1u;
            while (before > 0u)
            {
                if (k[before] == WF_TOK_STAR || k[before] == WF_TOK_LPAREN)
                {
                    before -= 1u;
                }
                else if ((k[before] == WF_TOK_KW_CONST || k[before] == WF_TOK_KW_VOLATILE ||
                          k[before] == WF_TOK_KW_RESTRICT) &&
                         before > 1u &&
                         (k[before - 1u] == WF_TOK_STAR || k[before - 1u] == WF_TOK_KW_CONST ||
                          k[before - 1u] == WF_TOK_KW_VOLATILE || k[before - 1u] == WF_TOK_KW_RESTRICT))
                {
                    before -= 1u;
                }
                else
                {
                    break;
                }
            }
            if (k[before] == WF_TOK_KW_STRUCT || k[before] == WF_TOK_KW_UNION || k[before] == WF_TOK_KW_ENUM)
            {
                continue; // a tag name, not a variable declarator
            }
            // The source walk runs before the helper's local typedefs reach B1.
            // Resolve a nearer declaration before consulting the file's bindings.
            const bool tag_type = k[before] == WF_TOK_IDENT && before > 0u &&
                                  (k[before - 1u] == WF_TOK_KW_STRUCT || k[before - 1u] == WF_TOK_KW_UNION ||
                                   k[before - 1u] == WF_TOK_KW_ENUM);
            bool decl = tag_type ||
                        (k[before] == WF_TOK_IDENT && bindings[before] != 0u
                             ? loop->storage[bindings[before]] == WF_TOK_KW_TYPEDEF
                             : wf_b1d_is_decl_stmt_start(fc, k, d, before, i));
            if (decl && i + 1u < end && (k[i + 1u] == WF_TOK_IDENT || k[i + 1u] == WF_TOK_STAR))
            {
                continue; // a type name in the specifiers, as in extern T *p
            }
            if (decl)
            {
                for (uint32_t p = before; p > 0u; p -= 1u)
                {
                    if (k[p] == WF_TOK_KW_TYPEDEF || k[p] == WF_TOK_KW_EXTERN)
                    {
                        loop->storage[i] = k[p];
                        break;
                    }
                    if (k[p] != WF_TOK_IDENT && !wf_b1d_is_decl_spec_kw(k[p]) &&
                        k[p] != WF_TOK_STAR && k[p] != WF_TOK_LPAREN)
                    {
                        break;
                    }
                }
            }
            if (!decl && k[before] == WF_TOK_COMMA)
            {
                const uint32_t head = wf_spmd_comma_decl_head(fc, k, d, bindings, loop, before);
                if (head != 0u)
                {
                    decl = true;
                    for (uint32_t p = head; p < before; p += 1u)
                    {
                        if (k[p] == WF_TOK_KW_TYPEDEF || k[p] == WF_TOK_KW_EXTERN)
                        {
                            loop->storage[i] = k[p];
                            break;
                        }
                        if (k[p] != WF_TOK_IDENT && !wf_b1d_is_decl_spec_kw(k[p]))
                        {
                            break;
                        }
                    }
                }
            }
            if (decl)
            {
                // A for initializer's name expires with the statement, even if its enclosing block continues.
                // A prototype parameter name expires at the end of its enclosing parameter list (C17 6.2.1p4).
                const uint32_t stmt_limit = i < header_end && scope_end < end ? scope_end : end;
                const uint32_t limit = wf_spmd_param_list_end(fc, eng, bindings, loop, before, stmt_limit);
                wf_spmd_bind_name(eng, bindings, i, i, limit);
            }
        }
    }
    return bindings;
}

static uint32_t wf_spmd_guard_end(const uint8_t* k, uint32_t p, uint32_t end, bool from_question)
{
    uint32_t qdepth = from_question ? 1u : 0u;
    while (p < end && k[p] != WF_TOK_SEMI && k[p] != WF_TOK_RPAREN &&
           k[p] != WF_TOK_RBRACKET && k[p] != WF_TOK_RBRACE)
    {
        if (k[p] == WF_TOK_COMMA && qdepth == 0u)
        {
            break;
        }
        if (k[p] == WF_TOK_QUESTION)
        {
            qdepth += 1u;
            p += 1u;
        }
        else if (k[p] == WF_TOK_COLON)
        {
            if (qdepth == 0u)
            {
                break;
            }
            qdepth -= 1u;
            p += 1u;
        }
        else
        {
            p = wf_group_end(k, p, end);
        }
    }
    return p;
}

static void wf_spmd_body(WfSpmdBody* body, uint32_t body_end)
{
    WfB1FnCtx* const fc = body->fc;
    WfSpmdLoop* const loop = body->loop;
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    uint32_t conditional = 0u;
    uint32_t arm = 0u;
    uint32_t arm_end = 0u;
    uint32_t breakable = 0u;
    for (uint32_t i = loop->body; i < loop->end && !eng->failed; i += 1u)
    {
        if (i == arm && conditional < arm_end)
        {
            conditional = arm_end;
        }
        const uint8_t t = k[i];
        const uint32_t uend = wf_spmd_unevaluated_end(eng, fc->mc, k, d, loop->bindings, loop->storage, NULL, 0u, i, loop->end);
        if (uend > i)
        {
            i = uend - 1u;
        }
        else if (t == WF_TOK_KW_SWITCH || t == WF_TOK_KW_FOR || t == WF_TOK_KW_DO || t == WF_TOK_KW_WHILE || t == WF_TOK_KW_IF)
        {
            const uint32_t end = wf_whole_stmt_end_cold(eng, i, loop->end);
            // A write in the first test is unconditional. Only the arms
            // are guarded. Short-circuiting inside the test is handled below.
            if (t == WF_TOK_KW_IF || t == WF_TOK_KW_SWITCH)
            {
                arm = wf_group_end(k, i + 1u, loop->end);
                arm_end = end;
            }
            else
            {
                conditional = end > conditional ? end : conditional;
            }
            if (t != WF_TOK_KW_IF)
            {
                breakable = end > breakable ? end : breakable;
            }
        }
        else if ((t == WF_TOK_QUESTION || t == WF_TOK_LAND || t == WF_TOK_LOR) && i >= conditional)
        {
            conditional = wf_spmd_guard_end(k, i + 1u, loop->end, t == WF_TOK_QUESTION);
        }
        else if (t == WF_TOK_KW_GOTO && i + 1u < loop->end && k[i + 1u] == WF_TOK_IDENT)
        {
            // Accesses skipped by a forward jump are conditional up
            // to its label. Check jumps across the boundary below.
            for (uint32_t j = i + 2u; j + 1u < loop->end; j += 1u)
            {
                if (wf_spmd_label(k, j) && d[j] == d[i + 1u])
                {
                    conditional = j > conditional ? j : conditional;
                    break;
                }
            }
        }
        else if (t == WF_TOK_KW_CONTINUE && i >= breakable)
        {
            conditional = loop->end;
        }
        else if (t == WF_TOK_KW_RETURN && body->helper)
        {
            if (i < conditional)
            {
                conditional = loop->end;
            }
        }
        else if ((t == WF_TOK_KW_BREAK && i >= breakable) || t == WF_TOK_KW_RETURN)
        {
            wf_spmd_error(eng, loop, 0u, t == WF_TOK_KW_BREAK ? "break leaves the loop" : "return leaves the loop");
        }
        else if (wf_spmd_forbidden(t, d[i]))
        {
            wf_spmd_error(eng, loop, body->helper ? fc->fn_desc->name_id : 0u, "asm, volatile, atomic or static in the body");
        }
        else if (wf_spmd_ident(k, i))
        {
            const uint32_t id = d[i];
            const WfB1LocFast loc = fc->mc->loc_fast[id];
            const bool external = loop->storage[loop->bindings[i]] == WF_TOK_KW_EXTERN;
            const bool local = !external && (loc.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u;
            const WfSpmdPlace place = wf_spmd_place(eng, loop, i, loop->end);
            const WfSpmdUse use = place.use;
            const uint8_t op = use.op;
            if (!external && loop->bindings[i] >= loop->body)
            {
                continue;
            }
            const uint32_t kind = wf_bind_sym_kind(eng->binds[id]);
            const bool global = !local && (external || (loc.aux & BUSTER_WF_B1_LOC_HAS_SYM) != 0u ||
                                           kind == WF_SYM_GLOBAL_DATA || kind == WF_SYM_GLOBAL_RODATA ||
                                           kind == WF_SYM_GLOBAL_BSS || kind == WF_SYM_TLS);
            if (!body->helper && id != loop->index && !place.memory && op != 0u)
            {
                const WfSpmdAccess dst = { .id = id, .base = wf_spmd_base(body, id) };
                wf_spmd_bound(body, &dst, 0, true);
            }
            if (wf_spmd_word(eng, id, "__builtin_alloca") || wf_spmd_word(eng, id, "alloca") ||
                (loc.aux & BUSTER_WF_B1_LOC_HAS_MFL) != 0u)
            {
                wf_spmd_error(eng, loop, id, "atomic, volatile or alloca in the body");
            }
            else if (id == loop->index && ((!place.memory && op != 0u) || wf_spmd_address(fc, use.first)))
            {
                wf_spmd_error(eng, loop, id, "cannot assign the index or take its address");
            }
            else if (kind == WF_SYM_FUNC && k[use.after] == WF_TOK_LPAREN && !wf_spmd_known_call(fc->mc, id))
            {
                const uint32_t raw = id < fc->mc->ident_cap ? fc->mc->ident_to_fn_desc[id] : 0u;
                if (raw != 0u)
                {
                    wf_spmd_apply(body, raw - 1u, use.after, i < conditional);
                }
                else
                {
                    wf_spmd_error(eng, loop, id, "call without a definition, const or pure outside _Ordered");
                }
            }
            else if (place.memory)
            {
                // &a[i] forms a pointer. Any access by a called function
                // comes from its summary, including whether it writes.
                bool address = wf_spmd_address(fc, use.first);
                bool write = op != 0u;
                if (address)
                {
                    const WfSpmdUse ptr = wf_spmd_use(k, use.first - 1u, use.after);
                    if (ptr.first > 1u && k[ptr.first - 1u] == WF_TOK_STAR)
                    {
                        address = false;
                        write = wf_spmd_use(k, ptr.first - 1u, ptr.after).op != 0u;
                    }
                }
                if ((local || global) && !address && !place.unknown)
                {
                    const WfSpmdAccess access = { .id = id, .base = external ? 0u : wf_spmd_base(body, id), .part = place.part,
                                                  .write = write, .guarded = i < conditional };
                    wf_spmd_access(body, access, place.first, place.end);
                }
            }
            else if (op != 0u && global)
            {
                wf_spmd_access(body, (WfSpmdAccess){ .id = id, .write = true, .guarded = i < conditional }, 0u, 0u);
            }
            else if (local && op != 0u && !body->helper)
            {
                WfSpmdCarry* const c = wf_spmd_carry(eng, loop, id);
                const uint8_t ty = wf_b1_ir_ty_from_wfty(eng, loc.wf_ty);
                const bool fp = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
                const bool integer = ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I128;
                const bool arithmetic = op == WF_TOK_ADD_ASSIGN || op == WF_TOK_MUL_ASSIGN;
                const bool bits = op == WF_TOK_AND_ASSIGN || op == WF_TOK_OR_ASSIGN || op == WF_TOK_XOR_ASSIGN;
                if (c != NULL)
                {
                    if (c->op != 0u && c->op != op)
                    {
                        wf_spmd_error(eng, loop, id, "different operators for one carried variable");
                    }
                    else if (c->reduce && !fp)
                    {
                        wf_spmd_error(eng, loop, id, "_Reduce needs float or double");
                    }
                    else if (fp && (use.prefix || use.suffix))
                    {
                        wf_spmd_error(eng, loop, id, "floating reduction needs +=, -= or *=");
                    }
                    else if (op != WF_TOK_ASSIGN && wf_spmd_reads_update(k, use, loop->body))
                    {
                        wf_spmd_error(eng, loop, id, "read of a carried update");
                    }
                    else if (fp && arithmetic && !c->reduce)
                    {
                        wf_spmd_error(eng, loop, id, "floating sum or product needs _Reduce");
                    }
                    else if (op != WF_TOK_ASSIGN && !(integer && (arithmetic || bits)) && !(fp && arithmetic))
                    {
                        wf_spmd_error(eng, loop, id, "unsupported carried update");
                    }
                    c->var = loc.var_id;
                    c->binding = loop->bindings[i];
                    c->written = true;
                    c->op = op;
                }
            }
        }
    }
    for (WfSpmdCarry* c = loop->carries; c != NULL && !eng->failed; c = c->next)
    {
        if (!c->written)
        {
            wf_spmd_error(eng, loop, c->name, "_Reduce needs a matching update of an outer local");
        }
        for (uint32_t i = 1u; i < body_end && !eng->failed; i += 1u)
        {
            const uint32_t uend = wf_spmd_unevaluated_end(eng, fc->mc, k, d, loop->bindings, loop->storage, NULL, 0u, i, body_end);
            if (uend > i)
            {
                i = uend - 1u;
            }
            else if (wf_spmd_ident(k, i) && d[i] == c->name)
            {
                if (loop->bindings[i] != c->binding)
                {
                    continue;
                }
                const WfSpmdUse use = wf_spmd_use(k, i, i + 1u);
                if (wf_spmd_address(fc, use.first))
                {
                    wf_spmd_error(eng, loop, c->name, "address taken of a carried variable");
                }
                else if (i >= loop->body && i < loop->end && use.op == 0u)
                {
                    wf_spmd_error(eng, loop, c->name, "read of a carried variable");
                }
            }
        }
    }
    for (uint32_t i = 1u; i + 1u < body_end && !eng->failed; i += 1u)
    {
        if (k[i] == WF_TOK_KW_GOTO && k[i + 1u] == WF_TOK_IDENT)
        {
            for (uint32_t j = 1u; j + 1u < body_end; j += 1u)
            {
                if (wf_spmd_label(k, j) && d[j] == d[i + 1u] &&
                    (i >= loop->body && i < loop->end) != (j >= loop->body && j < loop->end))
                {
                    wf_spmd_error(eng, loop, d[j], "goto crosses the region boundary");
                }
            }
        }
    }
}

// The same source walk checks the helper with its parameters bound.
// A return ends the call and the helper's own variables are per lane.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_spmd_summary(WfB1FnCtx* fc, const uint32_t* params, uint32_t count)
{
    WfSpmdSummaries* const summaries = fc->mc->spmd;
    WfSpmdLoop region = { .line = summaries->line, .body = 1u, .end = fc->fn_desc->tok_count - 1u };
    region.bindings = wf_spmd_locals(fc, &region, region.end);
    if (region.bindings != NULL)
    {
        WfSpmdBody body = { .fc = fc, .loop = &region, .params = params, .count = count, .helper = true };
        wf_spmd_body(&body, region.end);
        summaries->uses[fc->fn_desc->fn_index] = body.accesses;
    }
}

static void wf_spmd_home(WfB1FnCtx* fc, WfSpmdLoop* loop, uint32_t var, uint32_t* result)
{
    WfOptHomeRequest* const r = wf_grow_alloc_cold(fc->eng, sizeof(*r));
    if (r == NULL)
    {
        wf_spmd_error(fc->eng, loop, 0u, "no room for the region's homes");
    }
    else
    {
        *result = UINT32_MAX;
        *r = (WfOptHomeRequest){ fc->ssa->home_requests, result, var };
        fc->ssa->home_requests = r;
    }
}

static WfSpmdLoop* wf_spmd_check(WfB1FnCtx* fc, uint32_t start, uint32_t init, uint32_t cond, uint32_t close, uint32_t end)
{
    WfSpmdLoop* loop = fc->fn_desc->spmd;
    while (loop != NULL && loop->start != start)
    {
        loop = loop->next;
    }
    if (loop != NULL && !fc->eng->failed)
    {
        loop->draft = fc->ssa->draft_count;
        loop->end = wf_whole_stmt_end_cold(fc->eng, loop->body, end);
        WfSpmdLoop* const head = fc->fn_desc->spmd;
        if (head->bindings == NULL)
        {
            head->bindings = wf_spmd_locals(fc, loop, end);
            head->storage = loop->storage;
        }
        loop->bindings = head->bindings;
        loop->storage = head->storage;
        if (loop->bindings != NULL)
        {
            wf_spmd_header(fc, loop, init, cond, close);
            WfSpmdBody body = { .fc = fc, .loop = loop, .cond_first = init + 1u, .cond_end = cond };
            wf_spmd_body(&body, end);
            if (!fc->eng->failed)
            {
                wf_spmd_home(fc, loop, loop->var, &loop->iv);
                for (WfSpmdCarry* c = loop->carries; c != NULL; c = c->next)
                {
                    wf_spmd_home(fc, loop, c->var, &c->home);
                }
            }
        }
        wf_b1_error_holds(fc->eng, false);
        loop->checked = !fc->eng->failed;
    }
    return loop;
}
