// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Self tail calls (#6538). B1 has resolved the symbols and made the CFG, but the inliner hasn't seen the body yet.
// wf_tail_exits distributes a return over its ?: arms. wf_tail_build splits the entry after the parameters and
// feeds the loop's phis in predecessor order. Only the copy changes, so a failed allocation leaves the calls intact.
#pragma once

typedef struct WfTailBlock WfTailBlock;
struct WfTailBlock
{
    uint32_t ret;   // original return instruction, possibly from a join
    uint32_t value; // value on this path
    uint32_t call;  // the call to replace, if any
    uint32_t block; // new block number, zero for a folded join
};

static bool wf_tail_safe(const WfB1FnCtx* fc, const WfOptFunc* fn)
{
    const uint32_t skip = BUSTER_WF_OPT_FN_C99_INLINE | BUSTER_WF_OPT_FN_WEAK | BUSTER_WF_OPT_FN_OLD_STYLE;
    const uint32_t frame = BUSTER_WF_IR_FN_VARIADIC | BUSTER_WF_IR_FN_RETURNS_AGG |
                           BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB | BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
    bool ok = fn->call_site_count != 0u && (fc->fn_desc->flags & skip) == 0u && (fn->flags & frame) == 0u &&
              (fc->mc->mod->syms[fn->sym_id].flags & (BUSTER_WF_IR_SYM_WEAK | BUSTER_WF_IR_SYM_RETURNS_TWICE)) == 0u &&
              !wf_inl_returns_twice(fc->mc, fn);
    for (uint32_t p = 0u; p < fn->param_count && ok; p += 1u)
    {
        ok = fn->insts[p].op == WF_IR_OP_PARAM && wf_ir_aux_lo(fn->aux[p].imm_u64) == p && fn->insts[p].ty != WF_IR_TY_I128;
    }

    // Reject even fixed objects: a pointer to one can reach the next invocation through memory. No wide
    // arguments or aggregates that may realign the frame, opaque calls, assembly or label addresses.
    for (uint32_t i = 0u; i < fn->inst_count && ok; i += 16u)
    {
        __m512i heads;
        const __m128i answers = wf_inl_ask(fn, i, &heads);
        const __m128i ops = _mm512_cvtepi32_epi8(heads);
        const __m512i types = _mm512_and_si512(heads, _mm512_set1_epi32(0xff00));
        ok = _mm_test_epi8_mask(answers, _mm_set1_epi8(WF_INL_OP_OBJECT | WF_INL_OP_STAYS)) == 0u &&
             _mm_cmpeq_epi8_mask(ops, _mm_set1_epi8(WF_IR_OP_CALL_IND)) == 0u &&
             _mm_cmpeq_epi8_mask(ops, _mm_set1_epi8(WF_IR_OP_INLINE_ASM)) == 0u &&
             _mm512_cmpgt_epi32_mask(types, _mm512_set1_epi32(WF_IR_TY_F64 << 8)) == 0u;
    }
    return ok;
}

static uint32_t wf_tail_last(const WfOptBlock* bb)
{
    return bb->inst_off + bb->inst_count - 1u;
}

// A two-way phi that is itself returned can return each incoming value on its own edge. Require both
// edges to be unconditional and both values to be rows: homes can change on the way into the join.
// B1 numbers a conditional expression's joins after its arms, including nested expressions.
static void wf_tail_exits(const WfOptFunc* fn, WfTailBlock* plan)
{
    const uint32_t nb = fn->block_count;
    const WfOptBlock* const blocks = fn->blocks;
    const WfOptInst* const rows = fn->insts;
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        const uint32_t last = wf_tail_last(&blocks[b]);
        plan[b].block = b + 1u;
        plan[b].call = BUSTER_WF_IR_VAL_NONE;
        plan[b].ret = rows[last].op == WF_IR_OP_RET ? last : BUSTER_WF_IR_VAL_NONE;
        plan[b].value = rows[last].op0;
        if (fn->ret_ty == WF_IR_TY_VOID && rows[last].op == WF_IR_OP_BR)
        {
            const WfOptBlock* const to = &blocks[wf_ir_aux_lo(fn->aux[last].imm_u64)];
            if (to->inst_count == 1u && rows[to->inst_off].op == WF_IR_OP_RET)
            {
                plan[b].ret = to->inst_off;
            }
        }
    }
    for (uint32_t left = nb; left != 0u; left -= 1u)
    {
        const uint32_t b = left - 1u;
        const WfOptBlock* const bb = &blocks[b];
        const WfOptInst phi = rows[bb->inst_off];
        if (plan[b].ret != BUSTER_WF_IR_VAL_NONE && bb->inst_count == 2u && plan[b].value == bb->inst_off &&
            phi.op == WF_IR_OP_PHI2 && phi.op0 < fn->inst_count && phi.op1 < fn->inst_count)
        {
            const uint32_t x = fn->preds[bb->pred_off];
            const uint32_t y = fn->preds[bb->pred_off + 1u];
            if (x < b && y < b && rows[wf_tail_last(&blocks[x])].op == WF_IR_OP_BR && rows[wf_tail_last(&blocks[y])].op == WF_IR_OP_BR)
            {
                plan[x].ret = plan[b].ret;
                plan[x].value = phi.op0;
                plan[y].ret = plan[b].ret;
                plan[y].value = phi.op1;
                plan[b].block = 0u;
            }
        }
    }
}

static bool wf_tail_self(const WfOptFunc* fn, uint32_t i)
{
    const WfOptInstAux aux = fn->aux[i];
    bool ok = fn->insts[i].op == WF_IR_OP_CALL && aux.alias_id == fn->sym_id && fn->insts[i].ty == fn->ret_ty &&
              wf_ir_aux_hi(aux.imm_u64) == fn->param_count && (aux.meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) == 0u;
    for (uint32_t p = 0u; p < fn->param_count && ok; p += 1u)
    {
        const uint32_t arg = fn->call_args[wf_ir_aux_lo(aux.imm_u64) + p];
        const uint8_t ty = arg < fn->inst_count ? fn->insts[arg].ty : fn->home_tys[arg - fn->inst_count];
        ok = ty == fn->insts[p].ty;
    }
    return ok;
}

// Only the last call can go. In fib(n-1) + fib(n-2) the first stays, and its result is added before
// jumping back. No load or other effect can move across the call. A literal on the right can follow it.
static uint32_t wf_tail_sites(const WfOptFunc* fn, WfTailBlock* plan, uint8_t* combine)
{
    uint32_t sites = 0u;
    bool same = true;
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        const WfOptBlock* const bb = &fn->blocks[b];
        WfTailBlock* const exit = &plan[b];
        const uint32_t last = wf_tail_last(bb);
        if (exit->block == 0u || exit->ret == BUSTER_WF_IR_VAL_NONE || bb->inst_count < 2u ||
            (fn->ret_ty != WF_IR_TY_VOID && exit->value != last - 1u))
        {
            continue;
        }
        uint32_t call = last - 1u;
        const WfOptInst op = fn->insts[call];
        const bool acc = op.op == WF_IR_OP_ADD || op.op == WF_IR_OP_MUL || op.op == WF_IR_OP_AND || op.op == WF_IR_OP_OR || op.op == WF_IR_OP_XOR;
        if (acc && bb->inst_count >= 3u && wf_ir_type_is_int(fn->ret_ty) && fn->ret_ty <= WF_IR_TY_I64)
        {
            call -= 1u;
            if (call > bb->inst_off && fn->insts[call].op == WF_IR_OP_ICONST)
            {
                call -= 1u;
            }
            // The other operand must be independent of the call, including when both operands are identical.
            if ((op.op0 == call) == (op.op1 == call))
            {
                continue;
            }
        }
        if (wf_tail_self(fn, call))
        {
            if (acc)
            {
                same &= *combine == WF_IR_OP_INVALID || *combine == op.op;
                *combine = op.op;
            }
            exit->call = call;
            sites += 1u;
        }
    }
    if (!same)
    {
        // Different reductions can't share an accumulator. Plain tail calls are still independent.
        *combine = WF_IR_OP_INVALID;
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            if (plan[b].call != BUSTER_WF_IR_VAL_NONE && plan[b].call != plan[b].value)
            {
                plan[b].call = BUSTER_WF_IR_VAL_NONE;
                sites -= 1u;
            }
        }
    }
    return sites;
}

// Assign row numbers before copying: an old phi may refer forward, and homes start just after the last row.
// A use of the removed call by the combining operation now reads the running accumulator.
static void wf_tail_layout(const WfOptFunc* fn, WfTailBlock* plan, uint32_t* map, WfOptFunc* dst, bool acc)
{
    const uint32_t np = fn->param_count;
    const uint32_t header = np + acc + 1u;
    uint32_t n = header + np + acc;
    uint32_t blocks = 1u;
    for (uint32_t p = 0u; p < np; p += 1u)
    {
        map[p] = header + p;
    }
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        WfTailBlock* const exit = &plan[b];
        if (exit->block != 0u)
        {
            exit->block = blocks;
            blocks += 1u;
            const WfOptBlock* const bb = &fn->blocks[b];
            for (uint32_t i = b == 0u ? np : bb->inst_off; i <= wf_tail_last(bb); i += 1u)
            {
                map[i] = i == exit->call ? header + np : n;
                n += i != exit->call;
            }
            n += acc && exit->ret != BUSTER_WF_IR_VAL_NONE && exit->call == BUSTER_WF_IR_VAL_NONE;
        }
    }
    for (uint32_t h = 0u; h < fn->home_count; h += 1u)
    {
        map[fn->inst_count + h] = n + h;
    }
    dst->inst_count = n;
    dst->inst_cap = n;
    dst->block_count = blocks;
    dst->block_cap = blocks;
}

static bool wf_tail_room(WfOptIrArena* arena, WfOptFunc* dst, uint32_t phis, uint32_t edges)
{
    dst->blocks = wf_opt_ir_arena_alloc(arena, (size_t)dst->block_count * sizeof(*dst->blocks), 64u);
    dst->insts = wf_opt_ir_arena_alloc(arena, (size_t)dst->inst_count * sizeof(*dst->insts), 64u);
    dst->aux = wf_opt_ir_arena_alloc(arena, (size_t)dst->inst_count * sizeof(*dst->aux), 64u);
    dst->phi_arg_count = phis * edges;
    dst->phi_arg_cap = dst->phi_arg_count;
    dst->phi_args = wf_opt_ir_arena_alloc(arena, (size_t)dst->phi_arg_count * sizeof(*dst->phi_args), 64u);
    dst->call_arg_cap = dst->call_arg_count;
    dst->call_arg_count = 0u;
    dst->call_args = wf_opt_ir_arena_alloc(arena, (size_t)dst->call_arg_cap * sizeof(*dst->call_args), 64u);
    dst->home_write_cap = dst->home_write_count;
    dst->home_write_count = 0u;
    dst->home_writes = wf_opt_ir_arena_alloc(arena, (size_t)dst->home_write_cap * sizeof(*dst->home_writes), 64u);
    dst->switch_case_cap = dst->switch_case_count;
    dst->switch_cases = wf_opt_ir_arena_alloc(arena, (size_t)dst->switch_case_count * sizeof(*dst->switch_cases), 64u);
    return dst->blocks != NULL && dst->insts != NULL && dst->aux != NULL && dst->phi_args != NULL &&
           dst->call_args != NULL && dst->home_writes != NULL && dst->switch_cases != NULL;
}

// Reassociation preserves the result modulo the width. Intermediate signed sums or products in the
// new order can overflow even when every operation in the original order was representable.
static uint16_t wf_tail_flags(uint8_t op)
{
    return op == WF_IR_OP_ADD || op == WF_IR_OP_MUL ? BUSTER_WF_IR_F_WRAP : 0u;
}

static WfOptInst wf_tail_inst(uint8_t op, uint8_t ty, uint32_t a, uint32_t b)
{
    return (WfOptInst){
        .op = op,
        .ty = ty,
        .flags = wf_tail_flags(op),
        .op0 = a,
        .op1 = b,
        .op2 = BUSTER_WF_IR_VAL_NONE,
    };
}

// Keep the order among old blocks, hence among old phi operands. Remap calls in private argument
// storage. Only the two-way phis that B1 makes for expressions can occur in the input.
static void wf_tail_copy(const WfOptFunc* fn, const WfTailBlock* plan, const uint32_t* map, WfOptFunc* dst, uint32_t i)
{
    const uint32_t out = map[i];
    WfOptInst* const r = &dst->insts[out];
    *r = fn->insts[i];
    WfOptInstAux* const aux = &dst->aux[out];
    *aux = fn->aux[i];
    if (r->op == WF_IR_OP_PHI2)
    {
        r->op0 = map[r->op0];
        r->op1 = map[r->op1];
    }
    else
    {
        if (r->op == WF_IR_OP_BR)
        {
            aux->imm_u64 = plan[wf_ir_aux_lo(aux->imm_u64)].block;
        }
        else if (r->op == WF_IR_OP_COND_BR || r->op == WF_IR_OP_BR_TABLE)
        {
            r->op1 = plan[r->op1].block;
            if (r->op == WF_IR_OP_COND_BR)
            {
                r->op2 = plan[r->op2].block;
            }
        }
        else if (r->op == WF_IR_OP_CALL || r->op == WF_IR_OP_SYSCALL)
        {
            const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
            const uint32_t count = wf_ir_aux_hi(aux->imm_u64);
            if (count != 0u)
            {
                memcpy(dst->call_args + dst->call_arg_count, fn->call_args + off, (size_t)count * sizeof(uint32_t));
            }
            aux->imm_u64 = wf_ir_aux_pack(dst->call_arg_count, count);
            dst->call_arg_count += count;
        }
        wf_hts_remap_inst(dst, out, fn->inst_count + fn->home_count, 0u, map, NULL);
    }
}

static void wf_tail_build(const WfOptFunc* fn, const WfTailBlock* plan, const uint32_t* map, WfOptFunc* dst, uint32_t edges, uint8_t combine)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t np = fn->param_count;
    const bool acc = combine != WF_IR_OP_INVALID;
    const uint32_t phis = np + acc;
    const uint32_t header = phis + 1u;
    const WfOptInst jump = wf_tail_inst(WF_IR_OP_BR, WF_IR_TY_VOID, none, none);
    dst->blocks[0] = (WfOptBlock){ .inst_count = header };
    for (uint32_t p = 0u; p < phis; p += 1u)
    {
        if (p < np)
        {
            dst->insts[p] = fn->insts[p];
            dst->aux[p] = fn->aux[p];
        }
        else
        {
            const uint64_t ones = UINT64_MAX >> (64u - wf_ir_type_bits(fn->ret_ty));
            const uint64_t identity = combine == WF_IR_OP_MUL ? 1u : combine == WF_IR_OP_AND ? ones : 0u;
            dst->insts[p] = wf_tail_inst(WF_IR_OP_ICONST, fn->ret_ty, none, none);
            dst->aux[p] = (WfOptInstAux){ .imm_u64 = identity };
        }
        dst->insts[header + p] = wf_tail_inst(WF_IR_OP_PHI, dst->insts[p].ty, none, none);
        dst->aux[header + p] = (WfOptInstAux){ .imm_u64 = wf_ir_aux_pack(p * edges, edges) };
        dst->phi_args[p * edges] = p;
    }
    dst->insts[phis] = jump;
    dst->aux[phis] = (WfOptInstAux){ .imm_u64 = 1u };
    for (uint32_t k = 0u; k < fn->switch_case_count; k += 1u)
    {
        dst->switch_cases[k] = fn->switch_cases[k];
        dst->switch_cases[k].target_bb = plan[fn->switch_cases[k].target_bb].block;
    }

    // Rebuilding the CFG numbers incoming edges by source block. All arguments read the old iteration
    // together, even for swaps. Writes to homes at a return are dead and must not overwrite those reads.
    uint32_t edge = 1u;
    uint32_t start = header;
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        const WfTailBlock exit = plan[b];
        if (exit.block == 0u)
        {
            continue;
        }
        const WfOptBlock* const src = &fn->blocks[b];
        WfOptBlock* const bb = &dst->blocks[exit.block];
        *bb = *src;
        bb->inst_off = start;
        bb->phi_count += b == 0u ? phis : 0u;
        bb->hw_off = dst->home_write_count;
        bb->hw_count = exit.ret == none ? src->hw_count : 0u;
        for (uint32_t k = 0u; k < bb->hw_count; k += 1u)
        {
            WfOptHomeWrite hw = fn->home_writes[src->hw_off + k];
            hw.val = map[hw.val];
            dst->home_writes[dst->home_write_count] = hw;
            dst->home_write_count += 1u;
        }
        const uint32_t last = wf_tail_last(src);
        for (uint32_t i = b == 0u ? np : src->inst_off; i < last; i += 1u)
        {
            if (i != exit.call)
            {
                wf_tail_copy(fn, plan, map, dst, i);
            }
        }
        uint32_t end = map[last];
        if (exit.call != none)
        {
            const uint32_t args = wf_ir_aux_lo(fn->aux[exit.call].imm_u64);
            for (uint32_t p = 0u; p < np; p += 1u)
            {
                dst->phi_args[p * edges + edge] = map[fn->call_args[args + p]];
            }
            if (acc)
            {
                const uint32_t value = map[exit.value];
                if (exit.value != exit.call)
                {
                    dst->insts[value].flags = wf_tail_flags(combine);
                }
                dst->phi_args[np * edges + edge] = value;
            }
            edge += 1u;
            dst->insts[end] = jump;
            dst->aux[end] = (WfOptInstAux){ .imm_u64 = 1u };
        }
        else if (exit.ret != none)
        {
            uint32_t value = exit.value == none ? none : map[exit.value];
            if (acc)
            {
                dst->insts[end] = wf_tail_inst(combine, fn->ret_ty, header + np, value);
                dst->aux[end] = (WfOptInstAux){ 0 };
                value = end;
                end += 1u;
            }
            dst->insts[end] = wf_tail_inst(WF_IR_OP_RET, WF_IR_TY_VOID, value, none);
            dst->aux[end] = fn->aux[exit.ret];
        }
        else
        {
            wf_tail_copy(fn, plan, map, dst, last);
        }
        bb->inst_count = end + 1u - start;
        start = end + 1u;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_tail_try(WfB1FnCtx* fc, WfOptFunc* fn)
{
    WfOptIrArena* const scratch = &fc->ssa->scratch;
    WfOptIrArena* const arena = &fc->mc->mod->arena;
    const size_t mark = scratch->used;
    WfTailBlock* const plan = wf_tail_safe(fc, fn) ? wf_opt_ir_arena_alloc(scratch, (size_t)fn->block_count * sizeof(*plan), 64u) : NULL;
    if (plan != NULL)
    {
        wf_tail_exits(fn, plan);
        uint8_t combine = WF_IR_OP_INVALID;
        const uint32_t sites = wf_tail_sites(fn, plan, &combine);
        const size_t values = (size_t)fn->inst_count + fn->home_count;
        uint32_t* const map = sites != 0u ? wf_opt_ir_arena_alloc(scratch, values * sizeof(*map), 64u) : NULL;
        if (map != NULL)
        {
            const size_t saved = arena->used;
            WfOptFunc dst = *fn;
            const bool acc = combine != WF_IR_OP_INVALID;
            wf_tail_layout(fn, plan, map, &dst, acc);
            bool ok = wf_tail_room(arena, &dst, fn->param_count + acc, sites + 1u);
            if (ok)
            {
                wf_tail_build(fn, plan, map, &dst, sites + 1u, combine);
                ok = wf_opt_func_rebuild_cfg(arena, &dst) && wf_opt_analyze_cfg_fastpath(scratch, &dst);
            }
            if (ok)
            {
                *fn = dst;
            }
            else
            {
                arena->used = saved;
            }
        }
    }
    scratch->used = mark;
}
