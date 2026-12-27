// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// _Foreach checks at the for reader, after binding the index, before lowering its condition.
// They concern the source. In particular a use that folds to a constant is still a use.
#pragma once

static bool wf_spmd_assign(uint8_t k)
{
    return (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) || k == WF_TOK_INC || k == WF_TOK_DEC;
}

// Qualifiers on a pointer's target, including ones hidden behind typedefs,
// are known on the draft accesses. Check before B1's refusal can send a
// region down the serial path, even at -O0.
static void wf_spmd_memory(WfB1FnCtx* fc, uint32_t body)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    for (const WfSpmdLoop* loop = fc->fn_desc->spmd; loop != NULL; loop = loop->next)
    {
        if (loop->body == body)
        {
            for (uint32_t i = loop->draft; i < ssa->draft_count && !fc->eng->failed; i += 1u)
            {
                const WfOptInst ins = ssa->draft_inst[i];
                if ((ins.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || ins.op == WF_IR_OP_ATOMIC_LOAD ||
                    ins.op == WF_IR_OP_ATOMIC_STORE || ins.op == WF_IR_OP_ATOMIC_RMW || ins.op == WF_IR_OP_ATOMIC_CAS ||
                    ins.op == WF_IR_OP_FENCE)
                {
                    wf_spmd_error(fc->eng, loop, loop->access, "volatile or atomic access");
                    wf_b1_error_holds(fc->eng, false);
                }
            }
        }
    }
}

static uint8_t wf_spmd_update(const uint8_t* k, uint32_t i)
{
    uint8_t op = k[i + 1u];
    if (k[i - 1u] == WF_TOK_INC || k[i - 1u] == WF_TOK_DEC)
    {
        op = k[i - 1u];
    }
    return !wf_spmd_assign(op) ? 0u : (op == WF_TOK_INC || op == WF_TOK_DEC || op == WF_TOK_SUB_ASSIGN) ? WF_TOK_ADD_ASSIGN : op;
}

static bool wf_spmd_address(const uint8_t* k, uint32_t i)
{
    const uint8_t prev = i > 1u ? k[i - 2u] : 0u;
    return k[i - 1u] == WF_TOK_AMP && prev != WF_TOK_IDENT && prev != WF_TOK_RPAREN &&
           prev != WF_TOK_RBRACKET && prev != WF_TOK_INT && prev != WF_TOK_INT64;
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
    const uint32_t id = eq > start && eq + 1u < init && k[eq - 1u] == WF_TOK_IDENT ? d[eq - 1u] : 0u;
    const WfB1LocFast loc = fc->mc->loc_fast[id];
    const uint8_t ty = wf_b1_ir_ty_from_wfty(eng, loc.wf_ty);
    if (id == 0u || (loc.aux & (BUSTER_WF_B1_LOC_HAS_VAR | BUSTER_WF_B1_LOC_HAS_MFL)) != BUSTER_WF_B1_LOC_HAS_VAR ||
        ty < WF_IR_TY_I8 || ty > WF_IR_TY_I128)
    {
        wf_spmd_error(eng, loop, id, "expected the initialization of one local integer index");
    }
    loop->index = id;
    loop->unsigned_index = wf_b1_wfty_is_unsigned(loc.wf_ty);
    loop->var = loc.var_id;
    loop->iv = UINT32_MAX;
    uint32_t cmp = cond;
    for (uint32_t p = init + 1u; p < cond; p = wf_group_end(k, p, cond))
    {
        if (k[p] >= WF_TOK_LT && k[p] <= WF_TOK_GE)
        {
            cmp = p;
        }
    }
    const bool left = cmp == init + 2u && k[init + 1u] == WF_TOK_IDENT && d[init + 1u] == id;
    const bool right = cmp + 2u == cond && k[cmp + 1u] == WF_TOK_IDENT && d[cmp + 1u] == id;
    if (left == right || cmp == cond || cmp + 1u == cond)
    {
        wf_spmd_error(eng, loop, id, "expected <, <=, > or >= against a bound");
    }
    const bool up = (k[cmp] <= WF_TOK_LE) == left;
    for (uint32_t i = left ? cmp + 1u : init + 1u; i < (left ? cond : cmp) && !eng->failed; i += 1u)
    {
        if (wf_spmd_assign(k[i]) || (k[i] == WF_TOK_IDENT && d[i] == id))
        {
            wf_spmd_error(eng, loop, id, "the bound must be invariant");
        }
        if (k[i] == WF_TOK_IDENT)
        {
            for (uint32_t j = loop->body; j < loop->end; j += 1u)
            {
                if (k[j] == WF_TOK_IDENT && d[j] == d[i] && wf_spmd_update(k, j) != 0u)
                {
                    wf_spmd_error(eng, loop, d[i], "the body assigns an object used by the bound");
                }
            }
        }
    }
    const uint32_t s = cond + 1u;
    int64_t step = 0;
    if (close == s + 2u)
    {
        const bool prefix = k[s] != WF_TOK_IDENT;
        const uint8_t op = k[prefix ? s : s + 1u];
        const uint32_t name = prefix ? s + 1u : s;
        if (k[name] == WF_TOK_IDENT && d[name] == id)
        {
            step = op == WF_TOK_INC ? 1 : op == WF_TOK_DEC ? -1 : 0;
        }
    }
    else if (close > s + 2u && k[s] == WF_TOK_IDENT && d[s] == id &&
             (k[s + 1u] == WF_TOK_ADD_ASSIGN || k[s + 1u] == WF_TOK_SUB_ASSIGN) &&
             wf_try_const_expr_cold(eng, s + 2u, close, &step) && k[s + 1u] == WF_TOK_SUB_ASSIGN)
    {
        step = (int64_t)(0u - (uint64_t)step);
    }
    if (step == 0 || (step > 0) != up)
    {
        wf_spmd_error(eng, loop, id, "expected a nonzero constant step towards the bound");
    }
    loop->step = step;
}

typedef struct WfSpmdAccess WfSpmdAccess;
struct WfSpmdAccess
{
    WfSpmdAccess* next;
    uint32_t id;
    int64_t offset;
    bool write;
    bool guarded;
};

// Only the two unconditional conflicts of the contract are errors. No alias analysis here.
static void wf_spmd_access(WfB1FnCtx* fc, WfSpmdLoop* loop, WfSpmdAccess** accesses, uint32_t i, bool guarded)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    const uint32_t after = wf_group_end(k, i + 1u, loop->end);
    const bool write = wf_spmd_assign(k[after]) || k[i - 1u] == WF_TOK_INC || k[i - 1u] == WF_TOK_DEC;
    const uint32_t id = d[i];
    const uint32_t s = i + 2u;
    const uint32_t e = after - 1u;
    int64_t off = 0;
    const bool index = s < e && k[s] == WF_TOK_IDENT && d[s] == loop->index;
    const bool affine = index && (s + 1u == e || ((k[s + 1u] == WF_TOK_PLUS || k[s + 1u] == WF_TOK_MINUS) &&
                                                wf_try_const_expr_cold(eng, s + 1u, e, &off)));
    if (!affine || loop->access == 0u)
    {
        loop->access = id;
    }
    bool suspect = false;
    if (affine)
    {
        const uint64_t stride = loop->step > 0 ? (uint64_t)loop->step : 0u - (uint64_t)loop->step;
        for (const WfSpmdAccess* a = *accesses; a != NULL; a = a->next)
        {
            const uint64_t dist = off >= a->offset ? (uint64_t)off - (uint64_t)a->offset : (uint64_t)a->offset - (uint64_t)off;
            if (id == a->id && (write || a->write) && dist != 0u && stride != 0u && dist % stride == 0u)
            {
                if (!guarded && !a->guarded)
                {
                    wf_spmd_error(eng, loop, id, "overlapping accesses in different iterations");
                }
                suspect = true;
            }
        }
        WfSpmdAccess* const a = wf_grow_alloc_cold(eng, sizeof(*a));
        if (a != NULL)
        {
            *a = (WfSpmdAccess){ *accesses, id, off, write, guarded };
            *accesses = a;
        }
        else
        {
            wf_spmd_error(eng, loop, id, "no room for array accesses");
        }
    }
    else if (write)
    {
        const bool constant = wf_try_const_expr_cold(eng, s, e, &off);
        bool shared = s < e;
        for (uint32_t j = s; j < e; j += 1u)
        {
            if ((k[j] == WF_TOK_IDENT && (d[j] == loop->index || (fc->mc->loc_fast[d[j]].aux & BUSTER_WF_B1_LOC_HAS_VAR) == 0u)) ||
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
    if (suspect && !eng->failed && eng->opt->cfg.spmd_report)
    {
        fprintf(stderr, "buster-opt: _Foreach at line %u, %.*s: possible overlap between iterations\n",
                loop->line, (int)eng->ident_str_len[id], (const char*)wf_ident_ptr(eng, id));
    }
}

static void wf_spmd_body(WfB1FnCtx* fc, WfSpmdLoop* loop, uint32_t body_end)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const k = eng->tok_kind;
    const uint32_t* const d = eng->tok_data;
    uint32_t conditional = 0u;
    uint32_t breakable = 0u;
    WfSpmdAccess* accesses = NULL;
    // At the header, B1 still sees the outer bindings. Hide a declaration
    // and its uses up to the end of its block, including in the read check.
    uint8_t* const inner = wf_grow_alloc_cold(eng, loop->end - loop->body + 1u);
    if (inner != NULL)
    {
        memset(inner, 0, loop->end - loop->body + 1u);
    }
    else
    {
        wf_spmd_error(eng, loop, 0u, "no room for the region's bindings");
    }
    for (uint32_t i = loop->body; i < loop->end && !eng->failed; i += 1u)
    {
        const uint8_t t = k[i];
        if (t == WF_TOK_KW_SWITCH || t == WF_TOK_KW_FOR || t == WF_TOK_KW_DO || t == WF_TOK_KW_WHILE || t == WF_TOK_KW_IF)
        {
            const uint32_t end = wf_whole_stmt_end_cold(eng, i, loop->end);
            conditional = end > conditional ? end : conditional;
            if (t != WF_TOK_KW_IF)
            {
                breakable = end > breakable ? end : breakable;
            }
        }
        else if (t == WF_TOK_KW_CONTINUE && i >= breakable)
        {
            conditional = loop->end;
        }
        else if ((t == WF_TOK_KW_BREAK && i >= breakable) || t == WF_TOK_KW_RETURN)
        {
            wf_spmd_error(eng, loop, 0u, t == WF_TOK_KW_BREAK ? "break leaves the loop" : "return leaves the loop");
        }
        else if (wf_opt_is_atomic_tok(eng, t, d[i]) || t == WF_TOK_KW_ASM || t == WF_TOK_KW_VOLATILE || t == WF_TOK_KW_STATIC ||
                 (t >= WF_TOK_KW_ATOMIC_LOAD_N && t <= WF_TOK_KW_SYNC_SYNCHRONIZE) ||
                 (t >= WF_TOK_KW_ATOMIC_EXCHANGE_N && t <= WF_TOK_KW_ATOMIC_FETCH_XOR))
        {
            wf_spmd_error(eng, loop, 0u, "asm, volatile, atomic or static in the body");
        }
        else if (t == WF_TOK_IDENT && k[i - 1u] != WF_TOK_DOT && k[i - 1u] != WF_TOK_ARROW)
        {
            const uint32_t id = d[i];
            const WfB1LocFast loc = fc->mc->loc_fast[id];
            const bool local = (loc.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u;
            const uint8_t op = wf_spmd_update(k, i);
            uint32_t before = i - 1u;
            while (before > loop->body && k[before] == WF_TOK_STAR)
            {
                before -= 1u;
            }
            if (wf_b1d_is_type_start_tok(fc, k, d, before, i))
            {
                const uint8_t depth = eng->tile->brace_depth[i];
                for (uint32_t j = i; j < loop->end && eng->tile->brace_depth[j] >= depth; j += 1u)
                {
                    if (k[j] == WF_TOK_IDENT && d[j] == id)
                    {
                        inner[j - loop->body] = 1u;
                    }
                }
            }
            if (inner[i - loop->body] != 0u)
            {
                continue;
            }
            const uint32_t kind = wf_bind_sym_kind(eng->binds[id]);
            const bool global = !local && (kind == WF_SYM_GLOBAL_DATA || kind == WF_SYM_GLOBAL_RODATA ||
                                           kind == WF_SYM_GLOBAL_BSS || kind == WF_SYM_TLS);
            if (id == eng->opt->id_atomic || wf_spmd_word(eng, id, "__builtin_alloca") || wf_spmd_word(eng, id, "alloca") ||
                (loc.aux & BUSTER_WF_B1_LOC_HAS_MFL) != 0u)
            {
                wf_spmd_error(eng, loop, id, "atomic, volatile or alloca in the body");
            }
            else if (id == loop->index && (op != 0u || wf_spmd_address(k, i)))
            {
                wf_spmd_error(eng, loop, id, "cannot assign the index or take its address");
            }
            else if (k[i + 1u] == WF_TOK_LBRACKET)
            {
                if (local || global || (loc.aux & BUSTER_WF_B1_LOC_HAS_SYM) != 0u)
                {
                    wf_spmd_access(fc, loop, &accesses, i, i < conditional);
                }
            }
            else if (op != 0u && (global || (local && k[i - 1u] == WF_TOK_STAR)))
            {
                if (i >= conditional)
                {
                    wf_spmd_error(eng, loop, id, "every iteration writes the same address");
                }
            }
            else if (local && op != 0u)
            {
                WfSpmdCarry* const c = wf_spmd_carry(eng, loop, id);
                const uint8_t ty = wf_b1_ir_ty_from_wfty(eng, loc.wf_ty);
                const bool fp = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
                const bool integer = ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I128;
                const bool arithmetic = op == WF_TOK_ADD_ASSIGN || op == WF_TOK_MUL_ASSIGN;
                const bool bits = op == WF_TOK_AND_ASSIGN || op == WF_TOK_OR_ASSIGN || op == WF_TOK_XOR_ASSIGN;
                const bool prefix = k[i - 1u] == WF_TOK_INC || k[i - 1u] == WF_TOK_DEC;
                const bool suffix = k[i + 1u] == WF_TOK_INC || k[i + 1u] == WF_TOK_DEC;
                const uint8_t prev = k[i - 1u - prefix];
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
                    else if (fp && (prefix || suffix))
                    {
                        wf_spmd_error(eng, loop, id, "floating reduction needs +=, -= or *=");
                    }
                    else if (op != WF_TOK_ASSIGN && (wf_spmd_assign(prev) || ((prefix || suffix) &&
                             k[i + 1u + suffix] != WF_TOK_SEMI && k[i + 1u + suffix] != WF_TOK_COMMA)))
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
            if (k[i] == WF_TOK_IDENT && d[i] == c->name && k[i - 1u] != WF_TOK_DOT && k[i - 1u] != WF_TOK_ARROW)
            {
                if (i >= loop->body && i < loop->end && inner[i - loop->body] != 0u)
                {
                    continue;
                }
                if (wf_spmd_address(k, i))
                {
                    wf_spmd_error(eng, loop, c->name, "address taken of a carried variable");
                }
                else if (i >= loop->body && i < loop->end && !wf_spmd_update(k, i))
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
                if (k[j] == WF_TOK_IDENT && d[j] == d[i + 1u] && k[j + 1u] == WF_TOK_COLON &&
                    (i >= loop->body && i < loop->end) != (j >= loop->body && j < loop->end))
                {
                    wf_spmd_error(eng, loop, d[j], "goto crosses the region boundary");
                }
            }
        }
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
        wf_spmd_header(fc, loop, init, cond, close);
        wf_spmd_body(fc, loop, end);
        wf_b1_error_holds(fc->eng, false);
        loop->checked = !fc->eng->failed;
    }
    return loop;
}
