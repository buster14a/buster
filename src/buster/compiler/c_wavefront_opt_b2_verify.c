// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 checker (#5520, #5523 Opt-2.3, #5834), run by wf_opt_b2_test --verify only:
//   1. wf_b2_verify_live_dce: the block order, the exact least-fixed-point live set and the live-in sets.
//   2. wf_b2_verify_match: every selected operation computes the IR row it names, from that row's operands (or from what
//      the row's absorbed operands are made of), in the IR's order, and no live row is missing.
//   3. wf_b2_verify_ra: every allocated operation is the selected operation its certificate names, reads all three
//      operands where they are, writes a register the ABI or the instruction allows, and no selected operation is lost;
//      across every CFG edge each location holds the value its successor expects.
// The checker shares formats with the producer (c_wavefront_opt_b2_layout.h) and the IR's own reader, and nothing else:
// it finds the reachable blocks, the frame layout, the condition of a predicate and the ABI's registers by itself.
// wf_gates' build gate compiles this file alone and checks what it includes. The certificate is a hint: a wrong one makes
// a right output fail, never a wrong output pass.
//
// What an opcode does is not checked here, only that it is the one the row asks for (#5833 executes them). K-RA leaves
// four moves to the encoder, and the checker assumes that it makes them and that every inserted move keeps the flags (one
// may stand between a comparison and the operation that reads it, so xor cannot make a zero there):
//   - RET's value from src0 to rax or xmm0: K-RA only prefers those registers.
//   - A call's arguments: each ARG_MOV reads its register where it stands in the list, and its ABI register takes the
//     value at the call. Run in the order listed, one can overwrite the source of a later one or of CALL_IND.
//   - The parameters: the entry's PARAM_INs read their ABI registers together. The physical operation has no field for
//     the parameter's number, nor for the slot of a spilled one.
//   - ATOMIC_CAS's expected value from src1 into rax, and its result from there to dst.
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2_layout.h>
#include <buster/compiler/c_wavefront_opt_ir.c>
#include <stdio.h>

static void wf_b2v_fail(WfOptB2VerifyErr* err, uint32_t fi, uint32_t bb, uint32_t item, const char* stage,
                        const char* msg)
{
    if (err->ok)
    {
        err->ok = false;
        err->func_idx = fi;
        err->bb_idx = bb;
        err->item_idx = item;
        (void)snprintf(err->stage, sizeof(err->stage), "%s", stage);
        (void)snprintf(err->msg, sizeof(err->msg), "%s", msg);
    }
}

// ---------------------------------------------------------------------------
// 1. The IR as the checker reads it
// ---------------------------------------------------------------------------

typedef struct WfB2vCtx WfB2vCtx;
struct WfB2vCtx
{
    const WfOptFunc* fn;
    const WfOptB2FuncOut* out;
    WfOptB2VerifyErr* err;
    const char* stage;
    uint32_t fi;
    uint32_t reach_count;
    uint8_t* reach;       // 1 iff block b is reachable from block 0
    uint32_t* inst_bb;    // the block of row i
    uint32_t* alloca_off; // live static alloca i's distance below rbp
    uint32_t static_bytes;
    uint32_t* use_cnt;    // K-Match: live uses of row i
    uint32_t* mem_epoch;  // K-Match: memory barriers before row i in its block
};

static void wf_b2v_error(const WfB2vCtx* c, uint32_t bb, uint32_t item, const char* msg)
{
    wf_b2v_fail(c->err, c->fi, bb, item, c->stage, msg);
}

static bool wf_b2v_bit(const uint64_t* bits, uint32_t i)
{
    return ((bits[i >> 6] >> (i & 63u)) & UINT64_C(1)) != 0u;
}

static bool wf_b2v_is_phi(uint8_t op)
{
    return op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI;
}

static bool wf_b2v_is_call(uint8_t op)
{
    return op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER;
}

static bool wf_b2v_is_volatile_load(const WfOptInst* ins)
{
    return (ins->op == WF_IR_OP_LOAD || ins->op == WF_IR_OP_AGG_LOAD) &&
           (ins->flags & BUSTER_WF_IR_F_VOLATILE) != 0u;
}

static bool wf_b2v_is_barrier(const WfOptInst* ins)
{
    const uint8_t op = ins->op;
    return op == WF_IR_OP_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET ||
           op == WF_IR_OP_AGG_STORE || (op >= WF_IR_OP_ATOMIC_LOAD && op <= WF_IR_OP_FENCE) ||
           (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END) || wf_b2v_is_volatile_load(ins);
}

// A row that runs whether or not its value is used.
static bool wf_b2v_is_root(const WfOptInst* ins)
{
    const uint8_t op = ins->op;
    return wf_b2v_is_barrier(ins) || (op >= WF_IR_OP_BR && op <= WF_IR_OP_UNREACHABLE) ||
           (op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM) ||
           (op == WF_IR_OP_ALLOCA && ins->op0 != BUSTER_WF_IR_VAL_NONE);
}

// A value any block can make again from its row alone: a constant, an address or undef.
static bool wf_b2v_is_remat(const WfOptFunc* fn, uint32_t v)
{
    bool remat = false;
    if (v < fn->inst_count)
    {
        const WfOptInst* const ins = &fn->insts[v];
        const uint8_t op = ins->op;
        remat = op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST || op == WF_IR_OP_SYMADDR ||
                op == WF_IR_OP_BLOCKADDR || op == WF_IR_OP_UNDEF ||
                (op == WF_IR_OP_ALLOCA && ins->op0 == BUSTER_WF_IR_VAL_NONE);
    }
    return remat;
}

static bool wf_b2v_fits_i32(uint64_t u)
{
    return u + UINT64_C(0x80000000) < UINT64_C(0x100000000);
}

static bool wf_b2v_fits_i8(int32_t v)
{
    return v >= -128 && v <= 127;
}

// Operand K of row I into *V, or false past the last one. A phi's operand K comes in from its block's predecessor K.
static bool wf_b2v_operand(const WfOptFunc* fn, uint32_t i, uint32_t k, uint32_t* v)
{
    const WfOptInst* const ins = &fn->insts[i];
    const uint8_t op = ins->op;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
    const uint32_t ops[3] = { ins->op0, ins->op1, ins->op2 };
    bool has = false;
    *v = BUSTER_WF_IR_VAL_NONE;
    if (op == WF_IR_OP_PHI)
    {
        has = k < cnt;
        *v = has ? fn->phi_args[off + k] : BUSTER_WF_IR_VAL_NONE;
    }
    else if (wf_b2v_is_call(op))
    {
        const uint32_t target = op == WF_IR_OP_CALL_IND ? 1u : 0u;
        has = k < cnt + target;
        if (has)
        {
            *v = k < target ? ins->op0 : fn->call_args[off + k - target];
        }
    }
    else
    {
        const uint32_t fixed = op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
        const uint32_t n = op == WF_IR_OP_PHI2 ? 2u : ((op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA) ? 1u : fixed);
        has = k < n;
        *v = has ? ops[k] : BUSTER_WF_IR_VAL_NONE;
    }
    return has;
}

// Whether operand K of row I in block B is a use: a phi's is one only on an edge that can be taken.
static bool wf_b2v_operand_used(const WfB2vCtx* c, uint32_t b, uint32_t i, uint32_t k)
{
    const WfOptFunc* const fn = c->fn;
    return !wf_b2v_is_phi(fn->insts[i].op) || c->reach[fn->preds[fn->blocks[b].pred_off + k]] != 0u;
}

static uint32_t wf_b2v_phi_arg_at(const WfOptFunc* fn, uint32_t phi_id, uint32_t edge_ord)
{
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    (void)wf_b2v_operand(fn, phi_id, edge_ord, &v);
    return v;
}

// The rows' blocks, the reachable blocks (a worklist over the terminators, not the producer's order) and the frame:
// each live static alloca in row order, at least 8 bytes and 8-byte aligned, below the ones before it.
static bool wf_b2v_ctx_init(WfB2vCtx* c, WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi,
                            const WfOptB2FuncOut* out, WfOptB2VerifyErr* err, const char* stage)
{
    const size_t rows = (size_t)fn->inst_count + 1u;
    const size_t nb = (size_t)fn->block_count + 1u;
    memset(c, 0, sizeof(*c));
    c->fn = fn;
    c->out = out;
    c->err = err;
    c->stage = stage;
    c->fi = fi;
    c->reach = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, nb, 64u);
    c->inst_bb = (uint32_t*)wf_opt_ir_arena_alloc(scratch, rows * sizeof(uint32_t), 64u);
    c->alloca_off = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, rows * sizeof(uint32_t), 64u);
    c->use_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, rows * sizeof(uint32_t), 64u);
    c->mem_epoch = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, rows * sizeof(uint32_t), 64u);
    uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(scratch, nb * sizeof(uint32_t), 64u);
    const bool ok = c->reach != NULL && c->inst_bb != NULL && c->alloca_off != NULL && c->use_cnt != NULL &&
                    c->mem_epoch != NULL && wl != NULL && fn->block_count != 0u;
    if (!ok)
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM or a function without blocks");
    }
    else
    {
        memset(c->inst_bb, 0xFF, rows * sizeof(uint32_t));
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
            {
                c->inst_bb[i] = b;
            }
        }
        uint32_t top = 1u;
        wl[0] = 0u;
        c->reach[0] = 1u;
        while (top > 0u)
        {
            top -= 1u;
            const uint32_t b = wl[top];
            c->reach_count += 1u;
            for (uint32_t s = 0u; s < fn->blocks[b].succ_count; s += 1u)
            {
                const uint32_t succ = wf_opt_term_succ_at(fn, b, s, NULL);
                if (succ < fn->block_count && c->reach[succ] == 0u)
                {
                    c->reach[succ] = 1u;
                    wl[top] = succ;
                    top += 1u;
                }
            }
        }
        uint64_t frame = 0u;
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_ALLOCA && wf_b2v_is_remat(fn, i) && wf_b2v_bit(out->live_bits, i))
            {
                const uint64_t size = wf_ir_aux_lo(fn->aux[i].imm_u64);
                const uint64_t align = wf_ir_aux_hi(fn->aux[i].imm_u64);
                const uint64_t a = align < 8u ? 8u : align;
                frame = (frame + (size == 0u ? 8u : size) + a - 1u) & ~(a - 1u);
                c->alloca_off[i] = (uint32_t)frame;
            }
        }
        if (frame > (uint64_t)INT32_MAX)
        {
            wf_b2v_error(c, 0u, 0u, "static allocas exceed a 32-bit frame offset");
        }
        c->static_bytes = (uint32_t)frame;
    }
    return ok && err->ok;
}

// The next value live into block B from cursor *POS (0 first), or VAL_NONE after the last. A bad table entry reads as
// inst_count, a value no caller accepts.
static uint32_t wf_b2v_next_live_in(const WfB2vCtx* c, uint32_t b, uint32_t* pos)
{
    const WfOptB2FuncOut* const out = c->out;
    const WfOptBlock* const blk = &c->fn->blocks[b];
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    if (!out->live_in_use_bitset)
    {
        if (*pos < out->live_in_cnt[b])
        {
            v = out->live_in_vals[out->live_in_off[b] + *pos];
            *pos += 1u;
        }
    }
    else
    {
        while (v == BUSTER_WF_IR_VAL_NONE && *pos < blk->phi_count)
        {
            const uint32_t i = blk->inst_off + *pos;
            v = wf_b2v_bit(out->live_bits, i) ? i : v;
            *pos += 1u;
        }
        const uint32_t bit_end = out->live_in_bits != NULL ? out->live_in_stride_u64 * 64u : 0u;
        while (v == BUSTER_WF_IR_VAL_NONE && *pos >= blk->phi_count && *pos - blk->phi_count < bit_end)
        {
            const uint32_t x = *pos - blk->phi_count;
            const uint64_t word = out->live_in_bits[(size_t)b * out->live_in_stride_u64 + (x >> 6)] >> (x & 63u);
            if (word == 0u)
            {
                *pos += 64u - (x & 63u);
            }
            else
            {
                const uint32_t hit = x + (uint32_t)__builtin_ctzll(word);
                v = hit < out->live_in_xbb_count ? out->live_in_xbb_val[hit] : c->fn->inst_count;
                *pos = blk->phi_count + hit + 1u;
            }
        }
    }
    return v;
}

// ---------------------------------------------------------------------------
// 2. K-LiveDCE
// ---------------------------------------------------------------------------

// The order must list each reachable block once, start at the entry and put some predecessor of every other block
// before it, as every reverse post-order does. The checker walks blocks by index; the producer's later kernels walk
// this order.
static void wf_b2v_check_order(const WfB2vCtx* c)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptB2FuncOut* const out = c->out;
    if (out->rpo_count != c->reach_count)
    {
        wf_b2v_error(c, 0u, out->rpo_count, "rpo_count disagrees with reachable CFG");
    }
    for (uint32_t ri = 0u; ri < c->reach_count && c->err->ok; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        if (b >= fn->block_count || c->reach[b] == 0u || out->rpo_num[b] != ri)
        {
            wf_b2v_error(c, b, ri, "rpo_order lists an unreachable or repeated block, or rpo_num is not its inverse");
        }
        else
        {
            bool entered = ri == 0u && b == 0u;
            for (uint32_t p = 0u; p < fn->blocks[b].pred_count && !entered; p += 1u)
            {
                entered = out->rpo_num[fn->preds[fn->blocks[b].pred_off + p]] < ri;
            }
            if (!entered)
            {
                wf_b2v_error(c, b, ri, "a block comes before all of its predecessors in rpo_order");
            }
        }
    }
    for (uint32_t b = 0u; b < fn->block_count && c->err->ok; b += 1u)
    {
        if (c->reach[b] == 0u && out->rpo_num[b] != UINT32_MAX)
        {
            wf_b2v_error(c, b, out->rpo_num[b], "an unreachable block has an rpo_num");
        }
    }
}

// Independent least-fixed-point live set reference + live_in verification for K-LiveDCE.
static bool wf_b2_verify_live_dce(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                                  WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t ni = fn->inst_count;
    const size_t rows = (size_t)ni + 1u;
    WfB2vCtx ctx;
    const WfB2vCtx* const c = &ctx;
    const bool ctx_ok = wf_b2v_ctx_init(&ctx, scratch, fn, fi, out, err, "K-LiveDCE");
    uint8_t* const live = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, rows, 64u);
    uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(scratch, rows * sizeof(uint32_t), 64u);
    uint32_t* const in_mark = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, rows * sizeof(uint32_t), 64u);
    if (!ctx_ok || live == NULL || wl == NULL || in_mark == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
    }
    else
    {
        wf_b2v_check_order(c);
        uint32_t top = 0u;
        for (uint32_t i = 0u; i < ni; i += 1u)
        {
            const uint32_t b = c->inst_bb[i];
            if (b < fn->block_count && c->reach[b] != 0u && wf_b2v_is_root(&fn->insts[i]))
            {
                live[i] = 1u;
                wl[top] = i;
                top += 1u;
            }
        }
        while (top > 0u)
        {
            top -= 1u;
            const uint32_t i = wl[top];
            uint32_t v = BUSTER_WF_IR_VAL_NONE;
            for (uint32_t k = 0u; wf_b2v_operand(fn, i, k, &v); k += 1u)
            {
                if (v < ni && live[v] == 0u && wf_b2v_operand_used(c, c->inst_bb[i], i, k))
                {
                    live[v] = 1u;
                    wl[top] = v;
                    top += 1u;
                }
            }
        }
        for (uint32_t i = 0u; i < ni && err->ok; i += 1u)
        {
            if (wf_b2v_bit(out->live_bits, i) != (live[i] != 0u))
            {
                wf_b2v_error(c, 0u, i, "live_bits differs from exact least-fixed-point DCE");
            }
        }

        // Block live_in fixpoint soundness across every reachable block & edge.
        for (uint32_t b = 0u; b < fn->block_count && err->ok; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t stamp = b + 1u;
            uint32_t pos = 0u;
            uint32_t v = c->reach[b] != 0u ? wf_b2v_next_live_in(c, b, &pos) : BUSTER_WF_IR_VAL_NONE;
            while (v != BUSTER_WF_IR_VAL_NONE && err->ok)
            {
                if (v >= ni || live[v] == 0u)
                {
                    wf_b2v_error(c, b, v, "dead or out-of-range value in live_in");
                }
                else
                {
                    in_mark[v] = stamp;
                    v = wf_b2v_next_live_in(c, b, &pos);
                }
            }
            // Every operand of a live row that another block defines is live in, and so is every live phi.
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && c->reach[b] != 0u && err->ok; i += 1u)
            {
                const bool phi = wf_b2v_is_phi(fn->insts[i].op);
                if (live[i] != 0u && phi && in_mark[i] != stamp)
                {
                    wf_b2v_error(c, b, i, "live phi missing from block live_in");
                }
                for (uint32_t k = 0u; live[i] != 0u && !phi && err->ok && wf_b2v_operand(fn, i, k, &v); k += 1u)
                {
                    if (v < ni && c->inst_bb[v] != b && in_mark[v] != stamp)
                    {
                        wf_b2v_error(c, b, i, "cross-BB operand missing from live_in");
                    }
                }
            }
            // What a successor has live in (a phi's operand for this edge) is defined here or live in here.
            for (uint32_t s = 0u; s < blk->succ_count && c->reach[b] != 0u && err->ok; s += 1u)
            {
                uint32_t ord = UINT32_MAX;
                const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
                pos = 0u;
                v = wf_b2v_next_live_in(c, succ, &pos);
                while (v < ni && err->ok)
                {
                    const bool phi = c->inst_bb[v] == succ && wf_b2v_is_phi(fn->insts[v].op);
                    const uint32_t need = phi ? wf_b2v_phi_arg_at(fn, v, ord) : v;
                    if (need < ni && c->inst_bb[need] != b && in_mark[need] != stamp)
                    {
                        wf_b2v_error(c, b, need, "edge-required live value missing from predecessor live_in");
                    }
                    v = wf_b2v_next_live_in(c, succ, &pos);
                }
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

// ---------------------------------------------------------------------------
// 3. K-Match: each selected operation against its IR row
// ---------------------------------------------------------------------------

// The operation a row's direct form selects, its operands in row order.
typedef struct WfB2vForm WfB2vForm;
struct WfB2vForm
{
    uint8_t mop;
    uint8_t operands;
    uint8_t takes_aux; // the row's low aux word is the operation's: a size, an order, a lane
};

static const WfB2vForm wf_b2v_direct[WF_IR_OP_COUNT] = {
    [WF_IR_OP_SDIV] = { WF_MOP2_IDIV, 2u, 0u },
    [WF_IR_OP_UDIV] = { WF_MOP2_UDIV, 2u, 0u },
    [WF_IR_OP_SREM] = { WF_MOP2_IREM, 2u, 0u },
    [WF_IR_OP_UREM] = { WF_MOP2_UREM, 2u, 0u },
    [WF_IR_OP_SHL] = { WF_MOP2_SHLX, 2u, 0u },
    [WF_IR_OP_LSHR] = { WF_MOP2_SHRX, 2u, 0u },
    [WF_IR_OP_ASHR] = { WF_MOP2_SARX, 2u, 0u },
    [WF_IR_OP_NEG] = { WF_MOP2_NEG, 1u, 0u },
    [WF_IR_OP_NOT] = { WF_MOP2_NOT, 1u, 0u },
    [WF_IR_OP_I128_MAKE] = { WF_MOP2_I128_MAKE, 2u, 0u },
    [WF_IR_OP_I128_LO] = { WF_MOP2_I128_LO, 1u, 0u },
    [WF_IR_OP_I128_HI] = { WF_MOP2_I128_HI, 1u, 0u },
    [WF_IR_OP_FNEG] = { WF_MOP2_FNEG, 1u, 0u },
    [WF_IR_OP_FMA] = { WF_MOP2_FMA, 3u, 0u },
    [WF_IR_OP_TRUNC] = { WF_MOP2_TRUNC, 1u, 0u },
    [WF_IR_OP_PTRTOINT] = { WF_MOP2_BITCAST, 1u, 0u },
    [WF_IR_OP_INTTOPTR] = { WF_MOP2_BITCAST, 1u, 0u },
    [WF_IR_OP_BITCAST] = { WF_MOP2_BITCAST, 1u, 0u },
    [WF_IR_OP_FPTRUNC] = { WF_MOP2_FPTRUNC, 1u, 0u },
    [WF_IR_OP_UITOFP] = { WF_MOP2_UITOFP, 1u, 0u },
    [WF_IR_OP_FPTOSI] = { WF_MOP2_FPTOSI, 1u, 0u },
    [WF_IR_OP_FPTOUI] = { WF_MOP2_FPTOUI, 1u, 0u },
    [WF_IR_OP_MEMCPY] = { WF_MOP2_MEMCPY, 3u, 0u },
    [WF_IR_OP_MEMMOVE] = { WF_MOP2_MEMMOVE, 3u, 0u },
    [WF_IR_OP_MEMSET] = { WF_MOP2_MEMSET, 3u, 0u },
    [WF_IR_OP_AGG_LOAD] = { WF_MOP2_AGG_LOAD, 1u, 1u },
    [WF_IR_OP_AGG_STORE] = { WF_MOP2_AGG_STORE, 2u, 1u },
    [WF_IR_OP_ATOMIC_LOAD] = { WF_MOP2_ATOMIC_LOAD, 1u, 1u },
    [WF_IR_OP_ATOMIC_STORE] = { WF_MOP2_ATOMIC_STORE, 2u, 1u },
    [WF_IR_OP_ATOMIC_RMW] = { WF_MOP2_ATOMIC_RMW, 2u, 1u },
    [WF_IR_OP_ATOMIC_CAS] = { WF_MOP2_ATOMIC_CAS, 3u, 1u },
    [WF_IR_OP_FENCE] = { WF_MOP2_FENCE, 0u, 0u },
    [WF_IR_OP_LOAD_ALIGNED_PAGE] = { WF_MOP2_VLOAD_PAGE, 3u, 0u },
    [WF_IR_OP_VBROADCAST] = { WF_MOP2_VBROADCAST, 1u, 1u },
    [WF_IR_OP_VEXTRACT_LANE] = { WF_MOP2_VEXTRACT, 1u, 1u },
    [WF_IR_OP_VINSERT_LANE] = { WF_MOP2_VINSERT, 2u, 1u },
    [WF_IR_OP_INLINE_ASM] = { WF_MOP2_INLINE_ASM, 0u, 0u },
    [WF_IR_OP_VA_START] = { WF_MOP2_VA_START, 1u, 0u },
    [WF_IR_OP_VA_ARG] = { WF_MOP2_VA_ARG, 1u, 0u },
    [WF_IR_OP_VA_COPY] = { WF_MOP2_VA_COPY, 2u, 0u },
    [WF_IR_OP_VA_END] = { WF_MOP2_VA_END, 1u, 0u },
    [WF_IR_OP_RET] = { WF_MOP2_RET, 1u, 0u },
    [WF_IR_OP_UNREACHABLE] = { WF_MOP2_UD2, 0u, 0u },
};

// A two-operand arithmetic row's forms: both operands in registers, the second an immediate, one of them a folded load,
// and the whole row folded with the load and the store of one address.
typedef struct WfB2vArith WfB2vArith;
struct WfB2vArith
{
    uint8_t rr;
    uint8_t ri;
    uint8_t rm;
    uint8_t rmw;
    uint8_t commutes;
};

static const WfB2vArith wf_b2v_arith[WF_IR_OP_COUNT] = {
    [WF_IR_OP_ADD] = { WF_MOP2_ADD_RR, WF_MOP2_ADD_RI, WF_MOP2_ADD_RM, WF_MOP2_RMW_ADD, 1u },
    [WF_IR_OP_SUB] = { WF_MOP2_SUB_RR, WF_MOP2_SUB_RI, WF_MOP2_SUB_RM, WF_MOP2_RMW_SUB, 0u },
    [WF_IR_OP_MUL] = { WF_MOP2_MUL_RR, WF_MOP2_MUL_RI, WF_MOP2_MUL_RM, WF_MOP2_NOP, 1u },
    [WF_IR_OP_AND] = { WF_MOP2_AND_RR, WF_MOP2_AND_RI, WF_MOP2_AND_RM, WF_MOP2_RMW_AND, 1u },
    [WF_IR_OP_OR] = { WF_MOP2_OR_RR, WF_MOP2_OR_RI, WF_MOP2_OR_RM, WF_MOP2_RMW_OR, 1u },
    [WF_IR_OP_XOR] = { WF_MOP2_XOR_RR, WF_MOP2_XOR_RI, WF_MOP2_XOR_RM, WF_MOP2_RMW_XOR, 1u },
    [WF_IR_OP_FADD] = { WF_MOP2_FADD_RR, WF_MOP2_NOP, WF_MOP2_FADD_RM, WF_MOP2_NOP, 1u },
    [WF_IR_OP_FSUB] = { WF_MOP2_FSUB_RR, WF_MOP2_NOP, WF_MOP2_FSUB_RM, WF_MOP2_NOP, 0u },
    [WF_IR_OP_FMUL] = { WF_MOP2_FMUL_RR, WF_MOP2_NOP, WF_MOP2_FMUL_RM, WF_MOP2_NOP, 1u },
    [WF_IR_OP_FDIV] = { WF_MOP2_FDIV_RR, WF_MOP2_NOP, WF_MOP2_FDIV_RM, WF_MOP2_NOP, 0u },
};

// An extension or conversion from a register or from a folded load; cc_scale's low half carries the source's width.
static const uint8_t wf_b2v_extend[WF_IR_OP_COUNT][2] = {
    [WF_IR_OP_ZEXT] = { WF_MOP2_ZEXT_RR, WF_MOP2_ZEXT_RM },
    [WF_IR_OP_SEXT] = { WF_MOP2_SEXT_RR, WF_MOP2_SEXT_RM },
    [WF_IR_OP_FPEXT] = { WF_MOP2_FPEXT_RR, WF_MOP2_FPEXT_RM },
    [WF_IR_OP_SITOFP] = { WF_MOP2_SITOFP_RR, WF_MOP2_SITOFP_RM },
};

// Intel SDM vol. 1 appendix B: B/AE/E/NE/BE/A are 2..7, P/NP 10/11 and L/GE/LE/G 12..15.
#define BUSTER_WF_B2V_CC_NE 5u

static uint8_t wf_b2v_int_cc(uint32_t pred, bool swapped)
{
    static const uint8_t cc[WF_IR_ICMP_COUNT][2] = {
        [WF_IR_ICMP_EQ] = { 4u, 4u },    [WF_IR_ICMP_NE] = { 5u, 5u },    [WF_IR_ICMP_SLT] = { 12u, 15u },
        [WF_IR_ICMP_SLE] = { 14u, 13u }, [WF_IR_ICMP_SGT] = { 15u, 12u }, [WF_IR_ICMP_SGE] = { 13u, 14u },
        [WF_IR_ICMP_ULT] = { 2u, 7u },   [WF_IR_ICMP_ULE] = { 6u, 3u },   [WF_IR_ICMP_UGT] = { 7u, 2u },
        [WF_IR_ICMP_UGE] = { 3u, 6u },
    };
    return pred < WF_IR_ICMP_COUNT ? cc[pred][swapped ? 1u : 0u] : 0u;
}

// The condition for ordered operands. OEQ and UNE want a parity test beside it, and OLT, OLE, UGT and UGE want their
// operands swapped, before the answer for a NaN is right as well; that is #5832's to add, here and in K-Match.
static uint8_t wf_b2v_float_cc(uint32_t pred, bool swapped)
{
    static const uint8_t cc[WF_IR_FCMP_COUNT][2] = {
        [WF_IR_FCMP_OEQ] = { 4u, 4u },   [WF_IR_FCMP_ONE] = { 5u, 5u },   [WF_IR_FCMP_OLT] = { 2u, 7u },
        [WF_IR_FCMP_OLE] = { 6u, 3u },   [WF_IR_FCMP_OGT] = { 7u, 2u },   [WF_IR_FCMP_OGE] = { 3u, 6u },
        [WF_IR_FCMP_ORD] = { 11u, 11u }, [WF_IR_FCMP_UNO] = { 10u, 10u }, [WF_IR_FCMP_UEQ] = { 4u, 4u },
        [WF_IR_FCMP_UNE] = { 5u, 5u },   [WF_IR_FCMP_ULT] = { 2u, 7u },   [WF_IR_FCMP_ULE] = { 6u, 3u },
        [WF_IR_FCMP_UGT] = { 7u, 2u },   [WF_IR_FCMP_UGE] = { 3u, 6u },
    };
    return pred < WF_IR_FCMP_COUNT ? cc[pred][swapped ? 1u : 0u] : 0u;
}

// Whether B2 passes and returns type TY in the class System V x86-64 psABI 3.2.3 gives it: one INTEGER register for an
// integer or a pointer, one SSE register for float, double and vectors. B2 also passes an aggregate as one INTEGER
// value, its address, and has no classification of its members yet. It keeps __int128, long double and masks in SSE and
// mask registers, where the ABI has a pair of INTEGER registers, memory and an INTEGER register.
static bool wf_b2v_abi_type(uint8_t ty)
{
    return ty != WF_IR_TY_I128 && ty != WF_IR_TY_F80 && !(ty >= WF_IR_TY_K8 && ty <= WF_IR_TY_K64);
}

// The next argument's register, REG_NONE once its class's are used up: rdi, rsi, rdx, rcx, r8 and r9, or xmm0..7.
static uint8_t wf_b2v_next_arg_reg(uint8_t rclass, uint32_t* gprs, uint32_t* xmms)
{
    static const uint8_t regs[6] = { BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
                                     BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9 };
    uint8_t reg = BUSTER_WF_B2_REG_NONE;
    if (rclass == WF_B2_RC_XMM)
    {
        reg = *xmms < 8u ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + *xmms) : reg;
        *xmms += 1u;
    }
    else
    {
        reg = *gprs < 6u ? regs[*gprs] : reg;
        *gprs += 1u;
    }
    return reg;
}

static WfOptMop wf_b2v_want(uint8_t op, uint8_t width, uint32_t dst, uint32_t s0, uint32_t s1, uint32_t s2)
{
    WfOptMop m;
    memset(&m, 0, sizeof(m));
    m.op = op;
    m.width = width;
    m.v_dst = dst;
    m.v_src0 = s0;
    m.v_src1 = s1;
    m.v_src2 = s2;
    return m;
}

// Operand slots without a value hold inst_count in the stream.
static uint32_t wf_b2v_val(const WfB2vCtx* c, uint32_t v)
{
    return v == c->fn->inst_count ? BUSTER_WF_IR_VAL_NONE : v;
}

// Every field the encoder reads. cc_scale's bit 6 lets it use a one-byte immediate, so it may be set only when the
// immediate fits one; clear costs bytes and nothing else.
static bool wf_b2v_same(const WfB2vCtx* c, const WfOptMop* m, WfOptMop want)
{
    const bool has_short = (want.flags & BUSTER_WF_VMOP_F_HAS_MEM) == 0u && wf_b2v_fits_i8(m->disp) &&
                           ((want.flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u || want.op == WF_MOP2_LEA_SIB);
    const uint8_t cc_mask = has_short ? 0xBFu : 0xFFu;
    return m->op == want.op && m->width == want.width && (m->cc_scale & cc_mask) == want.cc_scale &&
           (m->flags & BUSTER_WF_PMOP_F_COPY_MASK) == want.flags && wf_b2v_val(c, m->v_dst) == want.v_dst &&
           wf_b2v_val(c, m->v_src0) == want.v_src0 && wf_b2v_val(c, m->v_src1) == want.v_src1 &&
           wf_b2v_val(c, m->v_src2) == want.v_src2 && m->disp == want.disp && m->aux == want.aux;
}

static bool wf_b2v_const_i32(const WfB2vCtx* c, uint32_t v, int32_t* imm)
{
    const WfOptFunc* const fn = c->fn;
    const bool is = v < fn->inst_count && fn->insts[v].op == WF_IR_OP_ICONST && wf_b2v_fits_i32(fn->aux[v].imm_u64);
    *imm = is ? (int32_t)(uint32_t)fn->aux[v].imm_u64 : 0;
    return is;
}

// The operation that makes a rematerializable row's value, for K-Match's own and for the ones K-RA inserts.
static WfOptMop wf_b2v_materialize(const WfB2vCtx* c, uint32_t v)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const ins = &c->fn->insts[v];
    const uint64_t imm = c->fn->aux[v].imm_u64;
    WfOptMop m = wf_b2v_want(WF_MOP2_MOV_UNDEF, wf_b2_type_width(ins->ty), v, none, none, none);
    if (ins->op == WF_IR_OP_ICONST && wf_b2v_fits_i32(imm))
    {
        m.op = WF_MOP2_MOV_RI32;
        m.flags = BUSTER_WF_VMOP_F_HAS_IMM;
        m.disp = (int32_t)(uint32_t)imm;
    }
    else if (ins->op == WF_IR_OP_ICONST || ins->op == WF_IR_OP_FCONST)
    {
        m.op = ins->op == WF_IR_OP_ICONST ? WF_MOP2_MOV_RI64 : WF_MOP2_MOV_FCONST;
        m.flags = BUSTER_WF_VMOP_F_HAS_IMM;
        m.disp = (int32_t)wf_ir_aux_lo(imm);
        m.aux = wf_ir_aux_hi(imm);
    }
    else if (ins->op == WF_IR_OP_SYMADDR || ins->op == WF_IR_OP_BLOCKADDR)
    {
        m.op = WF_MOP2_LEA_RIP;
        m.flags = BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_RIP;
        m.aux = wf_ir_aux_lo(imm);
    }
    else if (ins->op == WF_IR_OP_ALLOCA)
    {
        m.op = WF_MOP2_LEA_FRAME;
        m.flags = BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME;
        m.disp = -(int32_t)c->alloca_off[v];
    }
    return m;
}

// Whether the row's materialization is M. MOV_RI32 in the virtual stream holds its immediate in disp.
static bool wf_b2v_materializes(const WfB2vCtx* c, const WfOptMop* m, uint32_t v)
{
    return wf_b2v_same(c, m, wf_b2v_materialize(c, v));
}

#define BUSTER_WF_B2V_TERMS 6u

// An address or an integer sum as terms value << shift, a constant and at most one symbol or frame object.
typedef struct WfB2vSum WfB2vSum;
struct WfB2vSum
{
    uint32_t val[BUSTER_WF_B2V_TERMS];
    uint32_t shift[BUSTER_WF_B2V_TERMS];
    uint32_t terms;
    uint32_t symaddr; // a SYMADDR row, or VAL_NONE
    uint32_t alloca;  // a static ALLOCA row, or VAL_NONE
    uint64_t constant;
    bool ok;
};

// Expand V through the rows that make it until only STOP0 and STOP1, the values the operation holds in registers, are
// left. WIDTH bytes of the result are used, so a row at least that wide may be split; a narrower index would need its
// extension, which no address form has. WHOLE splits V itself even where the operation also reads V.
static WfB2vSum wf_b2v_sum(const WfB2vCtx* c, uint32_t v, bool whole, uint32_t stop0, uint32_t stop1, uint32_t width)
{
    const WfOptFunc* const fn = c->fn;
    WfB2vSum s;
    uint32_t todo[BUSTER_WF_B2V_TERMS + 2u];
    uint32_t todo_shift[BUSTER_WF_B2V_TERMS + 2u];
    uint32_t top = 1u;
    memset(&s, 0, sizeof(s));
    s.symaddr = BUSTER_WF_IR_VAL_NONE;
    s.alloca = BUSTER_WF_IR_VAL_NONE;
    s.ok = true;
    todo[0] = v;
    todo_shift[0] = 0u;
    for (uint32_t step = 0u; top > 0u && s.ok; step += 1u)
    {
        top -= 1u;
        const uint32_t x = todo[top];
        const uint32_t sh = todo_shift[top];
        const bool held = (x == stop0 || x == stop1) && !(whole && step == 0u);
        const bool known = x < fn->inst_count && step < 4u * BUSTER_WF_B2V_TERMS;
        const WfOptInst* const ins = known ? &fn->insts[x] : NULL;
        const bool wide = known && wf_b2_type_width(ins->ty) >= width;
        int32_t by = 0;
        if (!known)
        {
            s.ok = false;
        }
        else if (held)
        {
            s.ok = wide && s.terms < BUSTER_WF_B2V_TERMS;
            if (s.ok)
            {
                s.val[s.terms] = x;
                s.shift[s.terms] = sh;
                s.terms += 1u;
            }
        }
        else if (ins->op == WF_IR_OP_ICONST)
        {
            const uint32_t bits = 64u - 8u * wf_b2_type_width(ins->ty);
            const uint64_t imm = fn->aux[x].imm_u64;
            s.constant += (uint64_t)((int64_t)(imm << (bits & 63u)) >> (bits & 63u)) << sh;
        }
        else if ((ins->op == WF_IR_OP_PTRADD || ins->op == WF_IR_OP_ADD) && wide && top + 2u <= BUSTER_WF_B2V_TERMS)
        {
            todo[top] = ins->op1;
            todo_shift[top] = sh;
            todo[top + 1u] = ins->op0;
            todo_shift[top + 1u] = sh;
            top += 2u;
        }
        else if (ins->op == WF_IR_OP_SHL && wide && wf_b2v_const_i32(c, ins->op1, &by) && by >= 0 && sh + (uint32_t)by <= 3u)
        {
            todo[top] = ins->op0;
            todo_shift[top] = sh + (uint32_t)by;
            top += 1u;
        }
        else if (ins->op == WF_IR_OP_SYMADDR && sh == 0u && s.symaddr == BUSTER_WF_IR_VAL_NONE)
        {
            s.symaddr = x;
        }
        else if (ins->op == WF_IR_OP_ALLOCA && wf_b2v_is_remat(fn, x) && sh == 0u && s.alloca == BUSTER_WF_IR_VAL_NONE)
        {
            s.alloca = x;
        }
        else
        {
            s.ok = false;
        }
    }
    return s;
}

// Whether SUM is exactly BASE + (INDEX << SHIFT) in WIDTH bytes plus its constant and object.
static bool wf_b2v_sum_is(const WfB2vSum* s, uint32_t base, uint32_t index, uint32_t shift)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t want = (base != none ? 1u : 0u) + (index != none ? 1u : 0u);
    bool ok = s->ok && s->terms == want && (index != none || shift == 0u);
    if (ok && want == 1u)
    {
        ok = s->val[0] == (base != none ? base : index) && s->shift[0] == (base != none ? 0u : shift);
    }
    else if (ok && want == 2u)
    {
        const uint32_t b = (s->val[0] == base && s->shift[0] == 0u && s->val[1] == index && s->shift[1] == shift) ? 0u : 1u;
        ok = s->val[b] == base && s->shift[b] == 0u && s->val[1u - b] == index && s->shift[1u - b] == shift;
    }
    return ok;
}

// Whether M's memory operand, BASE + (INDEX << scale) + disp, is the address PTR. A symbol is compared with aux where
// SYM_IN_AUX says the operation carries it there; one with a folded load names that load's row there, which has it.
static bool wf_b2v_address(const WfB2vCtx* c, const WfOptMop* m, uint32_t ptr, uint32_t base, uint32_t index,
                           bool sym_in_aux)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t where = m->flags & (BUSTER_WF_VMOP_F_MEM_RIP | BUSTER_WF_VMOP_F_MEM_FRAME);
    const uint32_t b = wf_b2v_val(c, base);
    const uint32_t x = wf_b2v_val(c, index);
    const WfB2vSum s = wf_b2v_sum(c, ptr, false, b, x, 8u);
    bool ok = wf_b2v_sum_is(&s, b, x, wf_b2_unpack_scale(m->cc_scale)) && (m->flags & BUSTER_WF_VMOP_F_HAS_MEM) != 0u;
    uint64_t disp = s.constant;
    if (s.symaddr != none)
    {
        const uint32_t sym = wf_ir_aux_lo(c->fn->aux[s.symaddr].imm_u64);
        ok = ok && s.alloca == none && s.terms == 0u && where == BUSTER_WF_VMOP_F_MEM_RIP;
        ok = ok && (!sym_in_aux || m->aux == sym);
    }
    else if (s.alloca != none)
    {
        ok = ok && s.terms == 0u && where == BUSTER_WF_VMOP_F_MEM_FRAME;
        disp -= c->alloca_off[s.alloca];
    }
    else
    {
        ok = ok && where == 0u;
    }
    return ok && disp == (uint64_t)(int64_t)m->disp;
}

// A load may move into row I of block B only if nothing else reads it and memory cannot change in between.
static bool wf_b2v_absorbs_load(const WfB2vCtx* c, uint32_t b, uint32_t i, uint32_t load)
{
    const WfOptFunc* const fn = c->fn;
    return load < fn->inst_count && fn->insts[load].op == WF_IR_OP_LOAD && !wf_b2v_is_volatile_load(&fn->insts[load]) &&
           c->inst_bb[load] == b && load < i && c->use_cnt[load] == 1u && c->mem_epoch[load] == c->mem_epoch[i];
}

static uint8_t wf_b2v_mem_flags(const WfOptMop* m)
{
    return (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | (m->flags & (BUSTER_WF_VMOP_F_MEM_RIP | BUSTER_WF_VMOP_F_MEM_FRAME)));
}

// OP with REG in a register and the other operand, LOAD, folded into a memory operand at src1 + (src2 << scale).
static bool wf_b2v_is_reg_mem(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint8_t op, uint8_t width,
                              uint32_t dst, uint32_t reg, uint32_t load)
{
    bool ok = m->aux == load && wf_b2v_absorbs_load(c, b, i, load);
    if (ok)
    {
        WfOptMop want = wf_b2v_want(op, width, dst, reg, wf_b2v_val(c, m->v_src1), wf_b2v_val(c, m->v_src2));
        want.cc_scale = wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(m->cc_scale), false);
        want.flags = wf_b2v_mem_flags(m);
        want.disp = m->disp;
        want.aux = load;
        ok = wf_b2v_same(c, m, want) && wf_b2v_address(c, m, c->fn->insts[load].op0, m->v_src1, m->v_src2, false);
    }
    return ok;
}

// OP with REG in a register and IMM as its immediate.
static bool wf_b2v_is_reg_imm(const WfB2vCtx* c, const WfOptMop* m, uint8_t op, uint8_t width, uint32_t dst,
                              uint32_t reg, int32_t imm)
{
    WfOptMop want = wf_b2v_want(op, width, dst, reg, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE);
    want.flags = BUSTER_WF_VMOP_F_HAS_IMM;
    want.disp = imm;
    return wf_b2v_same(c, m, want);
}

static bool wf_b2v_is_lea(const WfB2vCtx* c, uint32_t i, const WfOptMop* m, uint8_t width)
{
    const uint32_t b = wf_b2v_val(c, m->v_src0);
    const uint32_t x = wf_b2v_val(c, m->v_src1);
    const uint32_t scale = wf_b2_unpack_scale(m->cc_scale);
    const WfB2vSum s = wf_b2v_sum(c, i, true, b, x, width);
    WfOptMop want = wf_b2v_want(WF_MOP2_LEA_SIB, width, i, b, x, BUSTER_WF_IR_VAL_NONE);
    want.cc_scale = wf_b2_pack_cc_scale(0u, (uint8_t)scale, false);
    want.disp = m->disp;
    const uint64_t wrong = s.constant ^ (uint64_t)(int64_t)m->disp;
    return wf_b2v_same(c, m, want) && wf_b2v_sum_is(&s, b, x, scale) && s.symaddr == BUSTER_WF_IR_VAL_NONE &&
           s.alloca == BUSTER_WF_IR_VAL_NONE && (wrong << (64u - 8u * width)) == 0u;
}

// ANDN, BLSI and BLSR: an AND row whose other operand is ~x, -a or a - 1.
static bool wf_b2v_is_bit_form(const WfB2vCtx* c, uint32_t i, const WfOptMop* m, uint32_t a, uint32_t other, uint8_t width)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const o = &fn->insts[other];
    int32_t one = 0;
    bool ok = false;
    if (o->op == WF_IR_OP_NOT)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_ANDN, width, i, o->op0, a, none));
    }
    else if (o->op == WF_IR_OP_NEG && o->op0 == a)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_BLSI, width, i, a, none, none));
    }
    else if (o->op == WF_IR_OP_SUB && o->op0 == a && wf_b2v_const_i32(c, o->op1, &one) && one == 1)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_BLSR, width, i, a, none, none));
    }
    return ok;
}

static bool wf_b2v_arith_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const WfB2vArith f = wf_b2v_arith[ins->op];
    const uint8_t w = wf_b2_type_width(ins->ty);
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = false;
    for (uint32_t swap = 0u; swap <= f.commutes && !ok; swap += 1u)
    {
        const uint32_t x = swap == 0u ? ins->op0 : ins->op1;
        const uint32_t y = swap == 0u ? ins->op1 : ins->op0;
        int32_t imm = 0;
        if (m->op == f.rr)
        {
            ok = wf_b2v_same(c, m, wf_b2v_want(f.rr, w, i, x, y, none));
        }
        else if (m->op == f.ri)
        {
            ok = f.ri != WF_MOP2_NOP && wf_b2v_const_i32(c, y, &imm) && wf_b2v_is_reg_imm(c, m, f.ri, w, i, x, imm);
        }
        else if (m->op == f.rm)
        {
            ok = wf_b2v_is_reg_mem(c, b, i, m, f.rm, w, i, x, y);
        }
        else if (ins->op == WF_IR_OP_AND)
        {
            ok = wf_b2v_is_bit_form(c, i, m, x, y, w);
        }
        else
        {
            ok = ins->op == WF_IR_OP_ADD && m->op == WF_MOP2_LEA_SIB && (w == 4u || w == 8u) && wf_b2v_is_lea(c, i, m, w);
        }
    }
    return ok;
}

// Whether M sets the flags for condition row COND, and the condition code *CC under which COND holds after it. COND in a
// register is tested against itself; an absorbed comparison is made here, either way round.
static bool wf_b2v_sets_flags(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t cond, uint8_t* cc)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const ins = &fn->insts[cond];
    bool ok = cond != i && wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_TEST_RR, 1u, none, cond, cond, none));
    *cc = BUSTER_WF_B2V_CC_NE;
    if (!ok && (ins->op == WF_IR_OP_ICMP || ins->op == WF_IR_OP_FCMP))
    {
        const uint32_t pred = wf_ir_aux_lo(fn->aux[cond].imm_u64);
        const uint8_t w = wf_b2_type_width(fn->insts[ins->op0].ty);
        const bool real = ins->op == WF_IR_OP_FCMP;
        for (uint32_t swap = 0u; swap < 2u && !ok; swap += 1u)
        {
            const uint32_t x = swap == 0u ? ins->op0 : ins->op1;
            const uint32_t y = swap == 0u ? ins->op1 : ins->op0;
            const WfOptInst* const xi = &fn->insts[x];
            int32_t imm = 0;
            if (m->op == (real ? WF_MOP2_UCOMIS_RR : WF_MOP2_CMP_RR))
            {
                ok = wf_b2v_same(c, m, wf_b2v_want(m->op, w, none, x, y, none));
            }
            else if (!real && m->op == WF_MOP2_CMP_RM)
            {
                ok = wf_b2v_is_reg_mem(c, b, i, m, WF_MOP2_CMP_RM, w, none, x, y);
            }
            else if (!real && wf_b2v_const_i32(c, y, &imm))
            {
                // x & x and p & q set the flags that comparing them with zero sets.
                const bool zero = imm == 0 && m->op == WF_MOP2_TEST_RR;
                ok = wf_b2v_is_reg_imm(c, m, WF_MOP2_CMP_RI, w, none, x, imm) ||
                     (zero && wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_TEST_RR, w, none, x, x, none))) ||
                     (zero && xi->op == WF_IR_OP_AND &&
                      wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_TEST_RR, w, none, xi->op0, xi->op1, none)));
            }
            *cc = real ? wf_b2v_float_cc(pred, swap != 0u) : wf_b2v_int_cc(pred, swap != 0u);
        }
    }
    return ok;
}

static bool wf_b2v_load_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t w = wf_b2_type_width(ins->ty);
    WfOptMop want = wf_b2v_want(WF_MOP2_LOAD, w, i, wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), none);
    want.cc_scale = wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(m->cc_scale), false);
    want.flags = wf_b2v_mem_flags(m);
    want.disp = m->disp;
    want.aux = (m->flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u ? m->aux : 0u;
    return wf_b2v_same(c, m, want) && wf_b2v_address(c, m, ins->op0, m->v_src0, m->v_src1, true);
}

// A store of a register or an immediate, or of the arithmetic row that loads the same address first.
static bool wf_b2v_store_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const WfOptInst* const val = &fn->insts[ins->op1];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfB2vArith f = wf_b2v_arith[val->op];
    const uint8_t w = wf_b2_type_width(val->ty);
    const bool rip = (m->flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u;
    uint32_t stored = ins->op1;
    bool ok = m->op == WF_MOP2_STORE || m->op == WF_MOP2_STORE_MI;
    if (!ok && f.rmw != WF_MOP2_NOP && m->op == f.rmw && (ins->flags & BUSTER_WF_IR_F_VOLATILE) == 0u)
    {
        for (uint32_t swap = 0u; swap <= f.commutes && !ok; swap += 1u)
        {
            const uint32_t load = swap == 0u ? val->op0 : val->op1;
            stored = swap == 0u ? val->op1 : val->op0;
            const bool reads_it = (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u || wf_b2v_val(c, m->v_src2) == stored;
            ok = reads_it && wf_b2v_absorbs_load(c, b, i, load) && fn->insts[load].op0 == ins->op0;
        }
    }
    if (ok)
    {
        int32_t imm = 0;
        const bool has_imm = (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u;
        WfOptMop want = wf_b2v_want(m->op, w, none, wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), stored);
        want.cc_scale = wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(m->cc_scale), false);
        want.flags = wf_b2v_mem_flags(m);
        want.disp = m->disp;
        want.aux = rip ? m->aux : 0u;
        if (has_imm)
        {
            ok = m->op != WF_MOP2_STORE && wf_b2v_const_i32(c, stored, &imm);
            want.v_src2 = none;
            want.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
            want.aux = (uint32_t)imm;
        }
        // The immediate and the symbol share aux, so no form has both.
        ok = ok && !(has_imm && rip) && (has_imm || m->op != WF_MOP2_STORE_MI) && wf_b2v_same(c, m, want) &&
             wf_b2v_address(c, m, ins->op0, m->v_src0, m->v_src1, true);
    }
    return ok;
}

// Whether every argument of call row I and its result have a type that B2 passes as the ABI does.
static bool wf_b2v_call_abi(const WfB2vCtx* c, uint32_t i)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t args = wf_ir_aux_hi(fn->aux[i].imm_u64);
    bool ok = wf_b2v_abi_type(fn->insts[i].ty);
    for (uint32_t k = 0u; k < args && ok; k += 1u)
    {
        ok = wf_b2v_abi_type(fn->insts[fn->call_args[off + k]].ty);
    }
    return ok;
}

// The N operations of a call row: one per argument, in order, each to the register or stack slot its class gives it, then
// the call.
static bool wf_b2v_call_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t args = wf_ir_aux_hi(fn->aux[i].imm_u64);
    const bool indirect = ins->op == WF_IR_OP_CALL_IND;
    bool ok = n == args + 1u;
    uint32_t gprs = 0u;
    uint32_t xmms = 0u;
    int32_t stack = 0;
    for (uint32_t k = 0u; k < args && ok; k += 1u)
    {
        const uint32_t v = fn->call_args[off + k];
        const uint8_t ty = fn->insts[v].ty;
        const uint8_t reg = wf_b2v_next_arg_reg(wf_b2_type_rclass(ty), &gprs, &xmms);
        WfOptMop want = wf_b2v_want(WF_MOP2_ARG_MOV, wf_b2_type_width(ty), none, v, none, none);
        if (reg == BUSTER_WF_B2_REG_NONE)
        {
            want.op = WF_MOP2_STK_ARG;
            want.disp = stack;
            stack += 8;
        }
        else
        {
            want.aux = reg;
        }
        ok = wf_b2v_same(c, &m[k], want);
    }
    if (ok)
    {
        const uint32_t dst = ins->ty != WF_IR_TY_VOID ? i : none;
        WfOptMop want = wf_b2v_want(indirect ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL, wf_b2_type_width(ins->ty), dst,
                                    indirect ? ins->op0 : none, none, none);
        want.aux = fn->aux[i].alias_id;
        ok = wf_b2v_same(c, &m[args], want);
    }
    return ok;
}

// A row whose operands map one to one onto its operation's.
static bool wf_b2v_direct_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const WfB2vForm f = wf_b2v_direct[ins->op];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t s0 = f.operands > 0u ? ins->op0 : none;
    const uint32_t s1 = f.operands > 1u ? ins->op1 : none;
    const uint32_t s2 = f.operands > 2u ? ins->op2 : none;
    WfOptMop want = wf_b2v_want(f.mop, wf_b2_type_width(ins->ty), ins->ty != WF_IR_TY_VOID ? i : none, s0, s1, s2);
    want.aux = f.takes_aux != 0u ? wf_ir_aux_lo(c->fn->aux[i].imm_u64) : 0u;
    return f.mop != WF_MOP2_NOP && wf_b2v_same(c, m, want);
}

// Whether the N operations at M, all that name row I of block B, compute it.
static bool wf_b2v_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t op = ins->op;
    const uint8_t w = wf_b2_type_width(ins->ty);
    const uint64_t imm = fn->aux[i].imm_u64;
    const WfOptMop* const last = &m[n - 1u];
    uint8_t cc = 0u;
    int32_t by = 0;
    bool ok = false;
    if (wf_b2v_is_call(op))
    {
        ok = wf_b2v_call_row(c, i, m, n);
    }
    else if (op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP || op == WF_IR_OP_SELECT || op == WF_IR_OP_COND_BR)
    {
        // The flags, then the operation that reads them, with nothing between.
        const bool compares = op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP;
        ok = n == 2u && wf_b2v_sets_flags(c, b, i, m, compares ? i : ins->op0, &cc);
        WfOptMop want = wf_b2v_want(WF_MOP2_SETCC, 1u, i, none, none, none);
        if (op == WF_IR_OP_SELECT)
        {
            want = wf_b2v_want(WF_MOP2_CMOVCC, w, i, ins->op2, ins->op1, none);
        }
        else if (op == WF_IR_OP_COND_BR)
        {
            want = wf_b2v_want(WF_MOP2_JCC, 0u, none, none, none, none);
            want.disp = (int32_t)ins->op1;
            want.aux = ins->op2;
        }
        want.cc_scale = cc;
        ok = ok && wf_b2v_same(c, last, want);
    }
    else if (n != 1u)
    {
        ok = false;
    }
    else if (wf_b2v_is_remat(fn, i))
    {
        ok = wf_b2v_materializes(c, m, i);
    }
    else if (wf_b2v_arith[op].rr != WF_MOP2_NOP)
    {
        ok = wf_b2v_arith_row(c, b, i, m);
    }
    else if (op == WF_IR_OP_PTRADD)
    {
        ok = wf_b2v_is_lea(c, i, m, w);
    }
    else if (op == WF_IR_OP_LOAD)
    {
        ok = wf_b2v_load_row(c, i, m);
    }
    else if (op == WF_IR_OP_STORE)
    {
        ok = wf_b2v_store_row(c, b, i, m);
    }
    else if ((op == WF_IR_OP_SHL || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR) && (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u)
    {
        const uint8_t mop = op == WF_IR_OP_SHL ? WF_MOP2_SHL_RI : (op == WF_IR_OP_LSHR ? WF_MOP2_SHR_RI : WF_MOP2_SAR_RI);
        ok = wf_b2v_const_i32(c, ins->op1, &by) && wf_b2v_is_reg_imm(c, m, mop, w, i, ins->op0, by & 63);
    }
    else if (wf_b2v_extend[op][0] != WF_MOP2_NOP)
    {
        const uint8_t from = wf_b2_type_width(fn->insts[ins->op0].ty);
        WfOptMop want = wf_b2v_want(wf_b2v_extend[op][0], w, i, ins->op0, none, none);
        want.cc_scale = wf_b2_pack_cc_scale(from, 0u, false);
        ok = wf_b2v_same(c, m, want);
        if (!ok && m->aux == ins->op0 && wf_b2v_absorbs_load(c, b, i, ins->op0))
        {
            want = wf_b2v_want(wf_b2v_extend[op][1], w, i, wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), none);
            want.cc_scale = wf_b2_pack_cc_scale(from, wf_b2_unpack_scale(m->cc_scale), false);
            want.flags = wf_b2v_mem_flags(m);
            want.disp = m->disp;
            want.aux = ins->op0;
            ok = wf_b2v_same(c, m, want) &&
                 wf_b2v_address(c, m, fn->insts[ins->op0].op0, m->v_src0, m->v_src1, false);
        }
    }
    else if (op == WF_IR_OP_PARAM)
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_PARAM_IN, w, i, none, none, none);
        want.aux = wf_ir_aux_lo(imm);
        ok = wf_b2v_same(c, m, want);
    }
    else if (op == WF_IR_OP_ALLOCA)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_ALL_DYN, w, i, ins->op0, none, none));
    }
    else if (op == WF_IR_OP_BR)
    {
        // K-Match writes VAL_NONE as every unconditional jump's target today; #5801 makes it the target block, and then
        // the first of these goes.
        WfOptMop want = wf_b2v_want(WF_MOP2_JMP, 0u, none, none, none, none);
        want.disp = (int32_t)BUSTER_WF_IR_BB_NONE;
        ok = wf_b2v_same(c, m, want);
        want.disp = (int32_t)wf_ir_aux_lo(imm);
        ok = ok || wf_b2v_same(c, m, want);
    }
    else if (op == WF_IR_OP_BR_TABLE)
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_JMP_TABLE, 0u, none, ins->op0, none, none);
        want.disp = (int32_t)ins->op1;
        ok = wf_b2v_same(c, m, want);
    }
    else if (op == WF_IR_OP_INDIRECT_BR)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_JMP_IND, 8u, none, ins->op0, none, none));
    }
    else
    {
        ok = wf_b2v_direct_row(c, i, m);
    }
    return ok;
}

// Verify that K-Match's operations compute the IR's rows, in the IR's order, with nothing missing.
static bool wf_b2_verify_match(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                               WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t ni = fn->inst_count;
    const size_t rows = (size_t)ni + 1u;
    WfB2vCtx ctx;
    const WfB2vCtx* const c = &ctx;
    const bool ctx_ok = wf_b2v_ctx_init(&ctx, scratch, fn, fi, out, err, "K-Match");
    uint32_t* const def_mark = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, rows * sizeof(uint32_t), 64u);
    uint8_t* const emitted = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, rows, 64u);
    if (!ctx_ok || def_mark == NULL || emitted == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
    }
    else
    {
        // Per-block memory epochs and live use counts.
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            uint32_t epoch = 0u;
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
            {
                const bool counts = c->reach[b] != 0u && wf_b2v_bit(out->live_bits, i);
                uint32_t v = BUSTER_WF_IR_VAL_NONE;
                ctx.mem_epoch[i] = epoch;
                epoch += counts && wf_b2v_is_barrier(&fn->insts[i]) ? 1u : 0u;
                for (uint32_t k = 0u; counts && wf_b2v_operand(fn, i, k, &v); k += 1u)
                {
                    if (v < ni && wf_b2v_operand_used(c, b, i, k))
                    {
                        ctx.use_cnt[v] += 1u;
                    }
                }
            }
        }

        for (uint32_t b = 0u; b < fn->block_count && err->ok; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t stamp = b + 1u;
            const uint32_t first = c->reach[b] != 0u ? out->bb_vmop_off[b] : 0u;
            const uint32_t count = c->reach[b] != 0u ? out->bb_vmop_cnt[b] : 0u;
            uint32_t pos = 0u;
            uint32_t v = c->reach[b] != 0u ? wf_b2v_next_live_in(c, b, &pos) : BUSTER_WF_IR_VAL_NONE;
            while (v < ni)
            {
                def_mark[v] = stamp;
                v = wf_b2v_next_live_in(c, b, &pos);
            }
            if (first > out->vmop_count || count > out->vmop_count - first)
            {
                wf_b2v_error(c, b, first, "block's operations lie outside the stream");
            }
            uint32_t next_row = blk->inst_off;
            for (uint32_t mi = 0u; mi < count && err->ok;)
            {
                const WfOptMop* const m = &out->vmops[first + mi];
                const uint32_t i = m->ir_id;
                if (i >= ni || c->inst_bb[i] != b || !wf_b2v_bit(out->live_bits, i))
                {
                    wf_b2v_error(c, b, mi, "MOP ir_id belongs to wrong block or dead op");
                }
                else if (i < next_row)
                {
                    wf_b2v_error(c, b, i, "IR rows reordered");
                }
                else
                {
                    uint32_t n = 1u;
                    while (mi + n < count && m[n].ir_id == i)
                    {
                        n += 1u;
                    }
                    for (uint32_t q = 0u; q < n && err->ok; q += 1u)
                    {
                        const uint32_t srcs[3] = { m[q].v_src0, m[q].v_src1, m[q].v_src2 };
                        for (uint32_t k = 0u; k < 3u && err->ok; k += 1u)
                        {
                            const uint32_t sv = wf_b2v_val(c, srcs[k]);
                            const bool known = sv < ni && wf_b2v_bit(out->live_bits, sv);
                            if (sv != BUSTER_WF_IR_VAL_NONE && !known)
                            {
                                wf_b2v_error(c, b, mi + q, "MOP reads dead or out-of-range IR value");
                            }
                            else if (known && def_mark[sv] != stamp && !wf_b2v_is_remat(fn, sv))
                            {
                                wf_b2v_error(c, b, mi + q, "MOP reads value not defined/live-in before use");
                            }
                        }
                    }
                    const bool root = wf_b2v_is_root(&fn->insts[i]);
                    if (err->ok && wf_b2v_is_call(fn->insts[i].op) && !wf_b2v_call_abi(c, i))
                    {
                        wf_b2v_error(c, b, i, "call passes a type that B2 does not pass as the ABI does");
                    }
                    else if (err->ok && !wf_b2v_row(c, b, i, m, n))
                    {
                        wf_b2v_error(c, b, i, "selected operations do not compute their IR row");
                    }
                    else if (err->ok && root && (m[n - 1u].flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) == 0u)
                    {
                        wf_b2v_error(c, b, i, "side-effecting IR row selected without its side-effect flag");
                    }
                    if (fn->insts[i].ty != WF_IR_TY_VOID)
                    {
                        def_mark[i] = stamp;
                    }
                    emitted[i] = 1u;
                    next_row = i + 1u;
                    mi += n;
                }
            }
            // Every live non-phi row was selected, or its value was absorbed where it is used; the uses are checked above.
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && c->reach[b] != 0u && err->ok; i += 1u)
            {
                const WfOptInst* const ins = &fn->insts[i];
                const bool absent = emitted[i] == 0u && !wf_b2v_is_phi(ins->op) && ins->op != WF_IR_OP_NOP;
                if (absent && wf_b2v_bit(out->live_bits, i))
                {
                    if (out->folded_away[i] == 0u)
                    {
                        wf_b2v_error(c, b, i, "live non-folded IR instruction missing from MOP stream");
                    }
                    else if (wf_b2v_is_root(ins) || ins->op == WF_IR_OP_PARAM)
                    {
                        wf_b2v_error(c, b, i, "side-effecting or param IR op illegally folded away");
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

// ---------------------------------------------------------------------------
// 4. K-RA: each allocated operation against the selected one, by simulation
// ---------------------------------------------------------------------------

#define BUSTER_WF_B2V_SLOT_BYTES 16u
#define BUSTER_WF_B2V_SCRATCH_SLOTS 2u // beside the values' slots: a cycle's or an operand's, and a saved register's

// System V x86-64 psABI 3.2.1: a call keeps rbx, rsp, rbp and r12..r15 (rsp and rbp are never allocated).
#define BUSTER_WF_B2V_KEPT_GPRS                                                                                  \
    ((1u << BUSTER_WF_B2_GPR_RBX) | (1u << BUSTER_WF_B2_GPR_R12) | (1u << BUSTER_WF_B2_GPR_R13) |                \
     (1u << BUSTER_WF_B2_GPR_R14) | (1u << BUSTER_WF_B2_GPR_R15))

// Which value each register and each spill slot holds, VAL_NONE where it is not known, and the registers written.
typedef struct WfB2vState WfB2vState;
struct WfB2vState
{
    uint32_t reg[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint32_t* slot;
    uint32_t slots;
    uint64_t* written;
};

static bool wf_b2v_allocatable(uint8_t r)
{
    return r < BUSTER_WF_B2_PHYS_REG_COUNT && r != BUSTER_WF_B2_GPR_RSP && r != BUSTER_WF_B2_GPR_RBP &&
           r != BUSTER_WF_B2_KMASK_BASE;
}

// Spill slot S is 16 bytes, below the static allocas and the slots before it, 16-byte aligned from rbp.
static int32_t wf_b2v_slot_disp(const WfB2vCtx* c, uint32_t s)
{
    const uint32_t allocas = (c->static_bytes + BUSTER_WF_B2V_SLOT_BYTES - 1u) & ~(BUSTER_WF_B2V_SLOT_BYTES - 1u);
    return -(int32_t)(allocas + (s + 1u) * BUSTER_WF_B2V_SLOT_BYTES);
}

// Whether register R may hold value V.
static bool wf_b2v_fits_reg(const WfB2vCtx* c, uint8_t r, uint32_t v)
{
    return wf_b2v_allocatable(r) && v < c->fn->inst_count && wf_b2_reg_rclass(r) == wf_b2_type_rclass(c->fn->insts[v].ty);
}

static void wf_b2v_write(WfB2vState* st, uint8_t r, uint32_t v)
{
    st->reg[r] = v;
    *st->written |= UINT64_C(1) << r;
}

// An operation that destroys its first operand: its result's register is src0's.
static bool wf_b2v_two_address(uint8_t op)
{
    return (op >= WF_MOP2_ADD_RR && op <= WF_MOP2_XOR_RM && op != WF_MOP2_MUL_RI) ||
           (op >= WF_MOP2_SHL_RI && op <= WF_MOP2_SAR_RI) || op == WF_MOP2_NEG || op == WF_MOP2_NOT ||
           op == WF_MOP2_CMOVCC;
}

static bool wf_b2v_mop_commutes(uint8_t op)
{
    return op == WF_MOP2_ADD_RR || op == WF_MOP2_MUL_RR || op == WF_MOP2_AND_RR || op == WF_MOP2_OR_RR ||
           op == WF_MOP2_XOR_RR || op == WF_MOP2_FADD_RR || op == WF_MOP2_FMUL_RR;
}

// An operation whose src1 may be a spill slot instead of a register.
static bool wf_b2v_folds_slot(uint8_t op)
{
    return wf_b2v_mop_commutes(op) || op == WF_MOP2_SUB_RR || op == WF_MOP2_FSUB_RR || op == WF_MOP2_FDIV_RR ||
           op == WF_MOP2_CMP_RR || op == WF_MOP2_UCOMIS_RR || op == WF_MOP2_CMOVCC;
}

static bool wf_b2v_is_div(uint8_t op)
{
    return op >= WF_MOP2_IDIV && op <= WF_MOP2_UREM;
}

// Copy a register to another, to a slot or back. A move narrower than the value would lose some of it; moving a
// location that holds nothing known is allowed for a register saved around its use as a scratch.
static const char* wf_b2v_move(const WfB2vCtx* c, const WfOptPhysMop* pm, uint16_t slot, uint8_t edge, WfB2vState* st)
{
    const uint8_t none = BUSTER_WF_B2_REG_NONE;
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const bool plain = pm->cc_scale == 0u && pm->src1_reg == none && pm->idx_reg == none && pm->imm32 == 0;
    const bool store = pm->op == WF_MOP2_SPILL_STORE;
    const char* bad = NULL;
    if (pm->op == WF_MOP2_MOV_RR || pm->op == WF_MOP2_XCHG_RR)
    {
        const bool swap = pm->op == WF_MOP2_XCHG_RR;
        const uint8_t rc = wf_b2_reg_rclass(pm->dst_reg);
        if (!plain || pm->flags != edge || pm->disp != 0 || slot != BUSTER_WF_B2_SLOT_NONE ||
            !wf_b2v_allocatable(pm->dst_reg) || !wf_b2v_allocatable(pm->src0_reg) ||
            wf_b2_reg_rclass(pm->src0_reg) != rc || (swap && (rc != WF_B2_RC_GPR || pm->width != 8u)))
        {
            bad = "malformed register copy or exchange";
        }
        else
        {
            const uint32_t v = st->reg[pm->src0_reg];
            const uint32_t old = st->reg[pm->dst_reg];
            if (v == BUSTER_WF_IR_VAL_NONE || pm->width < wf_b2_type_width(c->fn->insts[v].ty))
            {
                bad = "copy of a register that holds no value, or of part of one";
            }
            wf_b2v_write(st, pm->dst_reg, v);
            if (swap)
            {
                wf_b2v_write(st, pm->src0_reg, old);
            }
        }
    }
    else
    {
        const uint8_t r = store ? pm->src0_reg : pm->dst_reg;
        const uint8_t other = store ? pm->dst_reg : pm->src0_reg;
        const uint8_t kind = store ? BUSTER_WF_PMOP_F_SPILL_STORE : BUSTER_WF_PMOP_F_RELOAD_LOAD;
        if (!plain || pm->flags != (uint8_t)(mem | kind | edge) || other != none || !wf_b2v_allocatable(r) ||
            slot >= st->slots || pm->width == 0u || pm->width > BUSTER_WF_B2V_SLOT_BYTES)
        {
            bad = "malformed spill store or reload";
        }
        else if (pm->disp != wf_b2v_slot_disp(c, slot))
        {
            bad = "spill store or reload at another frame offset than its slot's";
        }
        else
        {
            const uint32_t v = store ? st->reg[r] : st->slot[slot];
            if (v != BUSTER_WF_IR_VAL_NONE &&
                (!wf_b2v_fits_reg(c, r, v) || pm->width < wf_b2_type_width(c->fn->insts[v].ty)))
            {
                bad = "spill store or reload of part of a value, or in another register class";
            }
            if (store)
            {
                st->slot[slot] = v;
            }
            else
            {
                wf_b2v_write(st, r, v);
            }
        }
    }
    return bad;
}

// Run an operation K-RA inserted: a move, or a constant or address made again from its IR row.
static const char* wf_b2v_step_inserted(const WfB2vCtx* c, const WfOptPhysMop* pm, const WfOptPhysCert* pc, uint8_t edge,
                                        WfB2vState* st)
{
    const uint8_t none = BUSTER_WF_B2_REG_NONE;
    const char* bad = NULL;
    if (pm->op == WF_MOP2_MOV_RR || pm->op == WF_MOP2_XCHG_RR || pm->op == WF_MOP2_SPILL_STORE ||
        pm->op == WF_MOP2_RELOAD_LOAD)
    {
        bad = wf_b2v_move(c, pm, pc->slot, edge, st);
    }
    else if (!wf_b2v_is_remat(c->fn, pc->val))
    {
        bad = "an operation that K-Match did not select and that is no move";
    }
    else
    {
        // An inserted MOV_RI32 has its immediate in imm32; a selected one keeps it in disp, as in the virtual stream.
        const bool imm32 = pm->op == WF_MOP2_MOV_RI32;
        WfOptMop m = wf_b2v_want(pm->op, pm->width, pc->val, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                 BUSTER_WF_IR_VAL_NONE);
        m.cc_scale = pm->cc_scale;
        m.flags = pm->flags ^ edge;
        m.disp = imm32 ? pm->imm32 : pm->disp;
        m.aux = (uint32_t)(imm32 ? pm->disp : pm->imm32);
        if ((m.flags & ~BUSTER_WF_PMOP_F_COPY_MASK) != 0u || pm->src0_reg != none || pm->src1_reg != none ||
            pm->idx_reg != none || !wf_b2v_fits_reg(c, pm->dst_reg, pc->val) || !wf_b2v_materializes(c, &m, pc->val))
        {
            bad = "rematerialization does not make its IR row's value";
        }
        else
        {
            wf_b2v_write(st, pm->dst_reg, pc->val);
        }
    }
    return bad;
}

// The registers the ABI or the instruction fixes. A call's result is in rax or xmm0. A division reads its dividend from
// rax, not its divisor from rax or rdx, which it overwrites, and leaves the quotient in rax and the remainder in rdx.
// A compare-exchange's expected value goes through rax in the encoder's hands, so neither its address nor its new value
// may be there. RET's register is free: the encoder moves it to rax or xmm0.
static const char* wf_b2v_fixed_regs(const WfB2vCtx* c, const WfOptMop* m, const WfOptPhysMop* pm)
{
    const uint8_t rax = BUSTER_WF_B2_GPR_RAX;
    const uint8_t rdx = BUSTER_WF_B2_GPR_RDX;
    const char* bad = NULL;
    if (m->op == WF_MOP2_CALL_REL || m->op == WF_MOP2_CALL_IND)
    {
        const uint32_t v = wf_b2v_val(c, m->v_dst);
        const bool sse = v < c->fn->inst_count && wf_b2_type_rclass(c->fn->insts[v].ty) == WF_B2_RC_XMM;
        const bool right = pm->dst_reg == (sse ? BUSTER_WF_B2_XMM_BASE : rax);
        bad = v != BUSTER_WF_IR_VAL_NONE && !right ? "call result outside rax or xmm0" : NULL;
    }
    else if (wf_b2v_is_div(m->op))
    {
        const uint8_t result = m->op == WF_MOP2_IDIV || m->op == WF_MOP2_UDIV ? rax : rdx;
        const bool right = pm->src0_reg == rax && pm->src1_reg != rax && pm->src1_reg != rdx && pm->dst_reg == result;
        bad = right ? NULL : "division outside its fixed rax and rdx";
    }
    else if (m->op == WF_MOP2_ATOMIC_CAS)
    {
        bad = pm->src0_reg == rax || pm->idx_reg == rax ? "compare-exchange operand in rax" : NULL;
    }
    else if (wf_b2v_two_address(m->op))
    {
        bad = pm->dst_reg == pm->src0_reg ? NULL : "two-address operation does not write over its first operand";
    }
    return bad;
}

// Run the allocated form of selected operation M: the same operation, each operand where the state has it, the result in
// a register its instruction allows.
static const char* wf_b2v_step_selected(const WfB2vCtx* c, const WfOptMop* m, const WfOptPhysMop* pm, uint16_t slot,
                                        WfB2vState* st)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t dst = wf_b2v_val(c, m->v_dst);
    const uint8_t fold = BUSTER_WF_PMOP_F_FOLDED_SPILL | BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const bool folded = (pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u;
    const bool param = m->op == WF_MOP2_PARAM_IN;
    const uint8_t regs[3] = { pm->src0_reg, pm->src1_reg, pm->idx_reg };
    uint32_t vals[3] = { wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), wf_b2v_val(c, m->v_src2) };
    const char* bad = NULL;
    // PARAM_IN's parameter number stays in the virtual stream: the physical one has no field for it.
    if (pm->op != m->op || pm->width != m->width || pm->cc_scale != m->cc_scale ||
        pm->imm32 != (param ? 0 : (int32_t)m->aux) ||
        pm->flags != (uint8_t)((m->flags & BUSTER_WF_PMOP_F_COPY_MASK) | (folded ? fold : 0u)))
    {
        bad = "allocated operation differs from the selected one";
    }
    else if (folded)
    {
        const uint32_t held = slot < st->slots ? st->slot[slot] : none;
        if (!wf_b2v_folds_slot(m->op) || (m->flags & BUSTER_WF_VMOP_F_HAS_MEM) != 0u || held == none ||
            pm->disp != wf_b2v_slot_disp(c, slot))
        {
            bad = "folded spill of an operation without a memory form, or at another frame offset than its slot's";
        }
        else if (held != vals[1] && wf_b2v_mop_commutes(m->op))
        {
            const uint32_t v = vals[0];
            vals[0] = vals[1];
            vals[1] = v;
        }
        if (bad == NULL && held != vals[1])
        {
            bad = "folded spill slot holds another value";
        }
        vals[1] = none;
    }
    else if (pm->disp != m->disp)
    {
        bad = "allocated operation has another displacement or immediate than the selected one";
    }
    for (uint32_t k = 0u; k < 3u && bad == NULL; k += 1u)
    {
        if (vals[k] == none)
        {
            bad = regs[k] == BUSTER_WF_B2_REG_NONE ? NULL : "register for an operand the selected operation does not have";
        }
        else if (!wf_b2v_fits_reg(c, regs[k], vals[k]) || st->reg[regs[k]] != vals[k])
        {
            bad = "operand register holds another value";
        }
    }
    if (bad == NULL)
    {
        bad = wf_b2v_fixed_regs(c, m, pm);
    }
    if (bad == NULL)
    {
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            const bool call = m->op == WF_MOP2_CALL_REL || m->op == WF_MOP2_CALL_IND;
            const bool kept = r < 16u && ((BUSTER_WF_B2V_KEPT_GPRS >> r) & 1u) != 0u;
            const bool rax = r == BUSTER_WF_B2_GPR_RAX && (wf_b2v_is_div(m->op) || m->op == WF_MOP2_ATOMIC_CAS);
            const bool rdx = r == BUSTER_WF_B2_GPR_RDX && wf_b2v_is_div(m->op);
            st->reg[r] = (call && !kept) || rax || rdx ? none : st->reg[r];
        }
        if (dst != none && pm->dst_reg != BUSTER_WF_B2_REG_NONE && wf_b2v_fits_reg(c, pm->dst_reg, dst))
        {
            wf_b2v_write(st, pm->dst_reg, dst);
        }
        else if (dst != none && param && pm->dst_reg == BUSTER_WF_B2_REG_NONE && slot < st->slots)
        {
            // A spilled parameter goes to its slot, which only the certificate names.
            st->slot[slot] = dst;
        }
        else if (dst != none || pm->dst_reg != BUSTER_WF_B2_REG_NONE)
        {
            bad = "result register missing, reserved, of another class, or without a result";
        }
    }
    return bad;
}

// Whether K-RA may leave selected operation M out: it only makes a value that each use can make again. A use that does
// not finds no register with the value.
static bool wf_b2v_droppable(const WfB2vCtx* c, const WfOptMop* m)
{
    return wf_b2v_is_remat(c->fn, wf_b2v_val(c, m->v_dst)) && (m->flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) == 0u;
}

// Run block B's allocated operations from ST: the selected ones in order, none missing, and nothing after the
// terminator.
static void wf_b2v_run_block(const WfB2vCtx* c, uint32_t b, WfB2vState* st)
{
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t first = out->bb_pmop_off[b];
    const uint32_t count = out->bb_pmop_cnt[b];
    const uint32_t v_first = out->bb_vmop_off[b];
    const uint32_t v_end = v_first + out->bb_vmop_cnt[b];
    uint32_t next = v_first;
    bool params_open = b == 0u;
    bool ended = false;
    if (first > out->pmop_count || count > out->pmop_count - first || v_end < v_first || v_end > out->vmop_count)
    {
        wf_b2v_error(c, b, first, "block's operations lie outside the stream");
    }
    for (uint32_t k = 0u; k < count && c->err->ok; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[first + k];
        const WfOptPhysCert* const pc = &out->pcerts[first + k];
        const char* bad = ended ? "operation after the block's terminator" : NULL;
        if (bad == NULL && pc->vmop == BUSTER_WF_B2_VMOP_NONE)
        {
            params_open = false;
            bad = wf_b2v_step_inserted(c, pm, pc, 0u, st);
        }
        else if (bad == NULL && (pc->vmop < next || pc->vmop >= v_end))
        {
            bad = "allocated operation repeats, reorders or leaves its block's selected operations";
        }
        else if (bad == NULL)
        {
            const WfOptMop* const m = &out->vmops[pc->vmop];
            for (; next < pc->vmop && bad == NULL; next += 1u)
            {
                bad = wf_b2v_droppable(c, &out->vmops[next]) ? NULL : "selected operation has no allocated one";
            }
            next = pc->vmop + 1u;
            // Parameters arrive together, so anything before one of them could write over its register.
            params_open = params_open && m->op == WF_MOP2_PARAM_IN;
            if (bad == NULL && m->op == WF_MOP2_PARAM_IN && !params_open)
            {
                bad = "parameter read after another operation";
            }
            bad = bad == NULL ? wf_b2v_step_selected(c, m, pm, pc->slot, st) : bad;
            ended = (m->op >= WF_MOP2_JMP && m->op <= WF_MOP2_UD2);
        }
        if (bad != NULL)
        {
            wf_b2v_error(c, b, k, bad);
        }
    }
    for (; next < v_end && c->err->ok; next += 1u)
    {
        if (!wf_b2v_droppable(c, &out->vmops[next]))
        {
            wf_b2v_error(c, b, next - v_first, "selected operation has no allocated one");
        }
    }
}

// Check the form of what the producer says holds block B's live-in values.
static void wf_b2v_check_entry(const WfB2vCtx* c, uint32_t b)
{
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t first = out->bb_entry_off[b];
    const uint32_t count = out->bb_entry_cnt[b];
    if (count != 0u && (b == 0u || first > out->bb_entry_total || count > out->bb_entry_total - first))
    {
        wf_b2v_error(c, b, count, "entry state for the entry block, or outside its table");
    }
    for (uint32_t k = 0u; k < count && c->err->ok; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[first + k];
        const bool in_reg = el->reg != BUSTER_WF_B2_REG_NONE;
        const bool in_slot = el->slot != BUSTER_WF_B2_SLOT_NONE;
        if (el->val >= c->fn->inst_count || in_reg == in_slot || (in_reg && !wf_b2v_fits_reg(c, el->reg, el->val)) ||
            (in_slot && el->slot >= out->spill_slot_count))
        {
            wf_b2v_error(c, b, el->val, "entry state places a value nowhere, twice or where it does not fit");
        }
    }
}

// Fill ST from block B's entry state. Every edge into B is checked against the same list, so the claim is inductive; the
// entry block has no edge to check, and so no claim.
static void wf_b2v_enter_block(const WfB2vCtx* c, uint32_t b, WfB2vState* st)
{
    const WfOptB2FuncOut* const out = c->out;
    memset(st->reg, 0xFF, sizeof(st->reg));
    memset(st->slot, 0xFF, (size_t)st->slots * sizeof(uint32_t));
    for (uint32_t k = 0u; k < out->bb_entry_cnt[b] && c->err->ok; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[out->bb_entry_off[b] + k];
        uint32_t* const at = el->reg != BUSTER_WF_B2_REG_NONE ? &st->reg[el->reg] : &st->slot[el->slot];
        if (*at != BUSTER_WF_IR_VAL_NONE && *at != el->val)
        {
            wf_b2v_error(c, b, el->val, "two live-in values interfere in one register or slot");
        }
        *at = el->val;
    }
}

// Run edge E's moves from ST and check that every value live into SUCC is where SUCC expects it. A phi's location must
// hold its operand for this edge: on a back edge the phi's own old value there means its move is missing.
static void wf_b2v_run_edge(const WfB2vCtx* c, uint32_t b, uint32_t succ, uint32_t e, uint32_t ord, WfB2vState* st)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t first = out->edge_mop_off[e];
    const uint32_t count = out->edge_mop_cnt[e];
    if (first > out->edge_mop_count || count > out->edge_mop_count - first)
    {
        wf_b2v_error(c, b, e, "edge's moves lie outside the stream");
    }
    for (uint32_t k = 0u; k < count && c->err->ok; k += 1u)
    {
        const WfOptPhysCert* const pc = &out->edge_certs[first + k];
        const char* const bad = pc->vmop != BUSTER_WF_B2_VMOP_NONE
                                    ? "selected operation on an edge"
                                    : wf_b2v_step_inserted(c, &out->edge_mops[first + k], pc, BUSTER_WF_PMOP_F_EDGE_MOVE, st);
        if (bad != NULL)
        {
            wf_b2v_error(c, b, k, bad);
        }
    }
    for (uint32_t k = 0u; k < out->bb_entry_cnt[succ] && c->err->ok; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[out->bb_entry_off[succ] + k];
        const bool phi = c->inst_bb[el->val] == succ && wf_b2v_is_phi(fn->insts[el->val].op);
        const uint32_t expected = phi ? wf_b2v_phi_arg_at(fn, el->val, ord) : el->val;
        const uint32_t held = el->reg != BUSTER_WF_B2_REG_NONE ? st->reg[el->reg] : st->slot[el->slot];
        const bool any = expected < fn->inst_count && fn->insts[expected].op == WF_IR_OP_UNDEF;
        if (!any && (expected >= fn->inst_count || held != expected))
        {
            char dbuf[200];
            (void)snprintf(dbuf, sizeof(dbuf), "edge %u->%u (ord=%u mcnt=%u): reg=%u slot=%u has %u expected %u (phi/val=%u)",
                           b, succ, ord, count, el->reg, el->slot, held, expected, el->val);
            wf_b2v_error(c, succ, el->val, dbuf);
        }
    }
}

// Check K-RA across 100% of reachable blocks & 100% of outgoing CFG edges.
static bool wf_b2_verify_ra(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                            WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t slots = out->spill_slot_count + BUSTER_WF_B2V_SCRATCH_SLOTS;
    uint64_t written = 0u;
    WfB2vCtx ctx;
    WfB2vCtx* const c = &ctx;
    WfB2vState st;
    WfB2vState at_end;
    const bool ctx_ok = wf_b2v_ctx_init(c, scratch, fn, fi, out, err, "K-RA");
    st.slot = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)slots * sizeof(uint32_t), 64u);
    at_end.slot = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)slots * sizeof(uint32_t), 64u);
    st.slots = slots;
    st.written = &written;
    at_end.slots = slots;
    at_end.written = &written;
    if (out->pcerts == NULL || out->edge_certs == NULL || out->bb_entries == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "certificate metadata not recorded");
    }
    else if (!ctx_ok || st.slot == NULL || at_end.slot == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "verifier RA scratch OOM");
    }
    else if (out->static_alloca_bytes != c->static_bytes || out->spill_slot_count >= BUSTER_WF_B2_SLOT_NONE ||
             (int64_t)out->frame_bytes < -(int64_t)wf_b2v_slot_disp(c, slots - 1u))
    {
        wf_b2v_error(c, 0u, out->frame_bytes, "frame does not hold the static allocas and the spill slots");
    }
    for (uint32_t b = 0u; b < fn->block_count && err->ok; b += 1u)
    {
        if (c->reach[b] != 0u)
        {
            wf_b2v_check_entry(c, b);
        }
    }
    // Each block from its claimed entry state, then each of its edges from the state at its end.
    for (uint32_t b = 0u; b < fn->block_count && err->ok; b += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        if (c->reach[b] != 0u)
        {
            c->stage = "K-RA-BB";
            wf_b2v_enter_block(c, b, &at_end);
            wf_b2v_run_block(c, b, &at_end);
            c->stage = "K-RA-Edge";
        }
        for (uint32_t s = 0u; s < blk->succ_count && c->reach[b] != 0u && err->ok; s += 1u)
        {
            uint32_t ord = UINT32_MAX;
            const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
            memcpy(st.reg, at_end.reg, sizeof(st.reg));
            memcpy(st.slot, at_end.slot, (size_t)slots * sizeof(uint32_t));
            wf_b2v_run_edge(c, b, succ, blk->succ_off + s, ord, &st);
        }
    }
    c->stage = "K-RA";
    if (err->ok && ((uint32_t)written & BUSTER_WF_B2V_KEPT_GPRS & ~(uint32_t)out->callee_saved_mask) != 0u)
    {
        wf_b2v_error(c, 0u, (uint32_t)written & BUSTER_WF_B2V_KEPT_GPRS, "callee-saved register written but not saved");
    }
    scratch->used = saved;
    return err->ok;
}
