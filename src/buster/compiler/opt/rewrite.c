// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Row, home and block writers shared by the IR-to-IR loop passes.
#pragma once

typedef struct WfRewrite WfRewrite;
struct WfRewrite
{
    WfOptFunc fn;
    bool full;
};

static uint32_t wf_rewrite_emit(WfRewrite* w, WfOptInst inst, WfOptInstAux aux)
{
    WfOptFunc* const fn = &w->fn;
    uint32_t id = 0u;
    if (fn->inst_count < fn->inst_cap)
    {
        id = fn->inst_count;
        fn->insts[id] = inst;
        fn->aux[id] = aux;
        fn->inst_count += 1u;
    }
    else
    {
        w->full = true;
    }
    return id;
}

static uint32_t wf_rewrite_op(WfRewrite* w, uint8_t op, uint8_t ty, uint32_t a, uint32_t b, uint64_t imm)
{
    const WfOptInst inst = {
        .op = op,
        .ty = ty,
        .flags = (wf_ir_op_traits[op] & WF_IR_TR_INT_WRAP) != 0u ? BUSTER_WF_IR_F_WRAP : 0u,
        .op0 = a,
        .op1 = b,
        .op2 = BUSTER_WF_IR_VAL_NONE,
    };
    return wf_rewrite_emit(w, inst, (WfOptInstAux){ .imm_u64 = imm });
}

static uint32_t wf_rewrite_literal(WfRewrite* w, uint8_t ty, uint64_t n)
{
    return wf_rewrite_op(w, WF_IR_OP_ICONST, ty, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, n);
}

static void wf_rewrite_write(WfRewrite* w, uint32_t home, uint32_t val)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->home_write_count < fn->home_write_cap)
    {
        fn->home_writes[fn->home_write_count] = (WfOptHomeWrite){ .home = home, .val = val };
        fn->home_write_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_rewrite_begin(WfRewrite* w)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->block_count < fn->block_cap)
    {
        fn->blocks[fn->block_count] = (WfOptBlock){
            .inst_off = fn->inst_count,
            .hw_off = fn->home_write_count,
        };
        fn->block_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_rewrite_branch(WfRewrite* w, uint32_t test, uint32_t yes, uint32_t no)
{
    WfOptFunc* const fn = &w->fn;
    WfOptBlock* const bb = &fn->blocks[fn->block_count - 1u];
    if (yes == no)
    {
        wf_rewrite_op(w, WF_IR_OP_BR, WF_IR_TY_VOID, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, yes);
    }
    else
    {
        const WfOptInst term = {
            .op = WF_IR_OP_COND_BR,
            .ty = WF_IR_TY_VOID,
            .op0 = test,
            .op1 = yes,
            .op2 = no,
        };
        wf_rewrite_emit(w, term, (WfOptInstAux){ 0 });
    }
    bb->inst_count = fn->inst_count - bb->inst_off;
    bb->hw_count = fn->home_write_count - bb->hw_off;
}
