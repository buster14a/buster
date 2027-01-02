// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 checker (#5520, #5523 Opt-2.3, #5834), run by wf_opt_b2_test --verify only:
//   1. wf_b2_verify_live_dce: the block order, the exact least-fixed-point live set and the live-in sets.
//   2. wf_b2_verify_match: every selected operation computes the IR row it names, from that row's operands (or from what
//      the row's absorbed operands are made of), in the IR's order, and no live row is missing.
//   3. wf_b2_verify_ra: every allocated operation is the selected operation its certificate names, reads all three
//      operands where they are, writes a register the ABI or the instruction allows, and no selected operation is lost;
//      across every CFG edge each location holds the value its successor expects.
// The checker shares formats with the producer (compiler/opt/x86_64/mop.h) and the IR's own reader, and nothing else:
// it finds the reachable blocks, the frame layout, the condition of a predicate and the ABI's registers by itself.
// wf_gates' build gate compiles this file alone and checks what it includes. The certificate is a hint: a wrong one makes
// a right output fail, never a wrong output pass.
//
// What an opcode does is not checked here, only that it is the one the row asks for (#5833 executes them). K-RA leaves
// these moves to K-Emit, and the checker assumes that it makes them and that every inserted move keeps the flags (one
// may stand between a comparison and the operation that reads it, so xor cannot make a zero there):
//   - RET's value from src0 to the registers its type is returned in: K-RA only prefers those registers.
//   - A call's register arguments, which only the call follows: the ARG_MOVs read their registers and slots together, and
//     each ABI register, or a part of an aggregate read through one, takes its value at the call.
//   - The parameters: the entry's PARAM_INs read where the ABI passes them together, and so do the addresses of
//     aggregates' copies among them, which K-Emit makes last.
//   - ATOMIC_CAS's expected value from src1 into rax, and its result from there to dst.
//   - A call's or divide's register RESULTs, which K-Emit copies in parallel.
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/opt/x86_64/mop.h>
#include <buster/compiler/opt/ir.c>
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
    uint32_t val_count;   // inst_count + home_count + terminator-home snapshot temps
    uint32_t reach_count;
    uint8_t* reach;       // 1 iff block b is reachable from block 0
    uint32_t* inst_bb;    // the block of row i
    uint32_t* alloca_off; // live static alloca i's distance below rbp; K-Match: also of the variable that aggregate i was stored in
    uint32_t static_bytes; // the live allocas' own
    uint8_t* frame_units;  // K-Match: 1 iff one of its objects holds the 8 bytes at rbp - static_bytes - 8 (k + 1)
    uint32_t frame_unit_count;
    uint32_t* use_cnt;    // K-Match: live uses of row i
    uint32_t* mem_epoch;  // K-Match: memory barriers before row i in its block
    uint8_t wide_bytes;   // the size of the function's widest value when that is over 16 bytes, else 0
    bool masks;           // a value of the function is a mask
    bool upper;           // its target has xmm16 to xmm31 for values of every size over 16 bytes
};

static uint8_t wf_b2v_val_ty(const WfB2vCtx* c, uint32_t v)
{
    const WfOptFunc* const fn = c->fn;
    uint8_t ty = WF_IR_TY_VOID;
    if (v < fn->inst_count)
    {
        ty = fn->insts[v].ty;
    }
    else if (v < fn->inst_count + fn->home_count)
    {
        ty = fn->home_tys[v - fn->inst_count];
    }
    else if (v < c->val_count)
    {
        ty = WF_IR_TY_I64;
    }
    return ty;
}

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
    return op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL;
}

static bool wf_b2v_is_volatile_read(const WfOptInst* ins)
{
    return (ins->op == WF_IR_OP_LOAD || ins->op == WF_IR_OP_AGG_LOAD || ins->op == WF_IR_OP_X86_NUL) &&
           (ins->flags & BUSTER_WF_IR_F_VOLATILE) != 0u;
}

static bool wf_b2v_is_barrier(const WfOptInst* ins)
{
    const uint8_t op = ins->op;
    const bool fenv_fp =
        (ins->flags & BUSTER_WF_IR_F_FP_FENV) != 0u && (wf_ir_op_traits[op] & WF_IR_TR_FP_FLAGS) != 0u;
    return op == WF_IR_OP_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET ||
           op == WF_IR_OP_AGG_STORE || (op >= WF_IR_OP_ATOMIC_LOAD && op <= WF_IR_OP_FENCE) ||
           (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END) || op == WF_IR_OP_X86_SYS || op == WF_IR_OP_VEC_STORE ||
           op == WF_IR_OP_VEC_SCATTER || wf_b2v_is_volatile_read(ins) || fenv_fp;
}

// A row that runs whether or not its value is used.
static bool wf_b2v_is_root(const WfOptInst* ins)
{
    const uint8_t op = ins->op;
    return wf_b2v_is_barrier(ins) || (op >= WF_IR_OP_BR && op <= WF_IR_OP_UNREACHABLE) ||
           (op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM) || op == WF_IR_OP_VEC_MASK ||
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

typedef struct WfB2vSpan WfB2vSpan;
struct WfB2vSpan
{
    uint64_t lo;
    uint64_t hi;
    uint32_t row;
};

static bool wf_b2v_span_less(WfB2vSpan a, WfB2vSpan b)
{
    return a.lo < b.lo || (a.lo == b.lo && a.hi < b.hi);
}

static void wf_b2v_span_sift(WfB2vSpan* spans, uint32_t root, uint32_t end)
{
    uint32_t i = root;
    while (2u * i + 1u < end)
    {
        uint32_t pick = 2u * i + 1u;
        if (pick + 1u < end && wf_b2v_span_less(spans[pick], spans[pick + 1u]))
        {
            pick += 1u;
        }
        if (!wf_b2v_span_less(spans[i], spans[pick]))
        {
            break;
        }
        const WfB2vSpan tmp = spans[i];
        spans[i] = spans[pick];
        spans[pick] = tmp;
        i = pick;
    }
}

static void wf_b2v_sort_spans(WfB2vSpan* spans, uint32_t n)
{
    for (uint32_t i = n / 2u; i > 0u; i -= 1u)
    {
        wf_b2v_span_sift(spans, i - 1u, n);
    }
    for (uint32_t end = n; end > 1u; end -= 1u)
    {
        const WfB2vSpan tmp = spans[0];
        spans[0] = spans[end - 1u];
        spans[end - 1u] = tmp;
        wf_b2v_span_sift(spans, 0u, end - 1u);
    }
}

// Independently checks the published static-alloca frame map: each live static alloca must lie inside
// [0, out->static_alloca_bytes], satisfy its alignment, fit its 8-byte rounded extent without crossing rbp,
// and not overlap any other live static alloca. Does not assume any particular ordering heuristic (#6314).
static bool wf_b2v_check_frame(WfB2vCtx* c, WfOptIrArena* scratch)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t ni = fn->inst_count;
    bool ok = true;
    if ((out->static_alloca_bytes & 7u) != 0u)
    {
        wf_b2v_error(c, 0u, out->static_alloca_bytes, "static_alloca_bytes is not 8-byte aligned");
        ok = false;
    }
    else if (out->static_alloca_bytes >= BUSTER_WF_B2_FRAME_MOST)
    {
        wf_b2v_error(c, 0u, out->static_alloca_bytes, "static allocas exceed a 32-bit frame offset");
        ok = false;
    }
    uint32_t live_count = 0u;
    for (uint32_t i = 0u; i < ni && ok; i += 1u)
    {
        if (fn->insts[i].op == WF_IR_OP_ALLOCA && wf_b2v_is_remat(fn, i) && wf_b2v_bit(out->live_bits, i))
        {
            live_count += 1u;
        }
    }
    if (ok && live_count > 0u && out->alloca_off == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "missing static alloca frame map");
        ok = false;
    }
    WfB2vSpan* const spans =
        ok && live_count > 0u ? (WfB2vSpan*)wf_opt_ir_arena_alloc(scratch, (size_t)live_count * sizeof(WfB2vSpan), 64u) : NULL;
    if (ok && live_count > 0u && spans == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
        ok = false;
    }
    uint32_t seen = 0u;
    for (uint32_t i = 0u; i < ni && ok; i += 1u)
    {
        if (fn->insts[i].op == WF_IR_OP_ALLOCA && wf_b2v_is_remat(fn, i) && wf_b2v_bit(out->live_bits, i))
        {
            const uint64_t size = wf_ir_aux_lo(fn->aux[i].imm_u64);
            const uint64_t align = wf_ir_aux_hi(fn->aux[i].imm_u64);
            const uint64_t a = align < 8u ? 8u : align;
            const uint64_t eff = size == 0u ? 8u : size;
            const uint64_t rounded = (eff + 7u) & ~UINT64_C(7);
            const uint64_t d = out->alloca_off[i];
            if ((a & (a - 1u)) != 0u)
            {
                wf_b2v_error(c, 0u, i, "static alloca alignment is not a power of two");
                ok = false;
            }
            else if (d < rounded || d > (uint64_t)out->static_alloca_bytes)
            {
                wf_b2v_error(c, 0u, i, "static alloca outside frame");
                ok = false;
            }
            else if ((d & (a - 1u)) != 0u)
            {
                wf_b2v_error(c, 0u, i, "static alloca misaligned in frame");
                ok = false;
            }
            else
            {
                c->alloca_off[i] = (uint32_t)d;
                spans[seen].lo = d - rounded;
                spans[seen].hi = d;
                spans[seen].row = i;
                seen += 1u;
            }
        }
    }
    if (ok && seen > 1u)
    {
        wf_b2v_sort_spans(spans, seen);
        for (uint32_t k = 1u; k < seen && ok; k += 1u)
        {
            if (spans[k].lo < spans[k - 1u].hi)
            {
                wf_b2v_error(c, 0u, spans[k].row, "static allocas overlap in frame");
                ok = false;
            }
        }
    }
    if (ok)
    {
        c->static_bytes = seen > 0u ? (uint32_t)spans[seen - 1u].hi : 0u;
        c->frame_unit_count = (out->static_alloca_bytes - c->static_bytes) / 8u;
        c->frame_units = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)c->frame_unit_count + 1u, 64u);
        if (c->frame_units == NULL)
        {
            wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
            ok = false;
        }
    }
    return ok && c->err->ok;
}

static bool wf_b2v_ctx_init(WfB2vCtx* c, WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi,
                            const WfOptB2FuncOut* out, WfOptB2VerifyErr* err, const char* stage, bool check_frame)
{
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const size_t rows = (size_t)ni + 1u;
    const size_t nb = (size_t)fn->block_count + 1u;
    memset(c, 0, sizeof(*c));
    c->fn = fn;
    c->out = out;
    c->err = err;
    c->stage = stage;
    c->fi = fi;
    // xmm16 to xmm31 are AVX-512's. x86-64-v4 has all that a function needs to do without the lower half there.
    const uint64_t with_upper = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512CD | BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512VL;
    c->upper = (fn->isa & with_upper) == with_upper;
    for (uint32_t v = 0u; v < ni + nh; v += 1u)
    {
        const uint8_t ty = v < ni ? fn->insts[v].ty : fn->home_tys[v - ni];
        const uint8_t bytes = wf_b2_type_width(ty);
        c->masks = c->masks || wf_ir_type_is_mask(ty);
        c->wide_bytes = bytes > 16u && bytes > c->wide_bytes ? bytes : c->wide_bytes;
    }
    uint32_t nt = 0u;
    if (nh > 0u && fn->home_write_count > 0u)
    {
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            if (blk->hw_count > 0u && blk->inst_count > 0u)
            {
                const WfOptInst* const t = &fn->insts[blk->inst_off + blk->inst_count - 1u];
                if ((t->op == WF_IR_OP_COND_BR || t->op == WF_IR_OP_BR_TABLE || t->op == WF_IR_OP_INDIRECT_BR) &&
                    t->op0 >= ni && t->op0 < ni + nh)
                {
                    nt += 1u;
                }
            }
        }
    }
    c->val_count = ni + nh + nt;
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
    else if (out->val_count != c->val_count)
    {
        wf_b2v_error(c, 0u, out->val_count, "val_count disagrees with IR insts, homes and snapshot temps");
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
        if (check_frame)
        {
            (void)wf_b2v_check_frame(c, scratch);
        }
    }
    return ok && err->ok;
}

// The next value live into block B from cursor *POS (0 first), or VAL_NONE after the last. A bad table entry reads as
// val_count, a value no caller accepts.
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
                v = hit < out->live_in_xbb_count ? out->live_in_xbb_val[hit] : c->val_count;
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

// The code's layout must have each reachable block once, the entry first: a block that it leaves out has no code.
static void wf_b2v_check_layout(const WfB2vCtx* c)
{
    const uint32_t* const layout = c->out->layout;
    if (layout[0] != 0u)
    {
        wf_b2v_error(c, layout[0], 0u, "the layout doesn't start with the entry");
    }
    uint32_t seen = 0u;
    for (uint32_t ri = 0u; ri < c->reach_count && c->err->ok; ri += 1u)
    {
        const uint32_t b = layout[ri];
        if (b >= c->fn->block_count || c->reach[b] != 1u)
        {
            wf_b2v_error(c, b, ri, "the layout lists an unreachable or repeated block");
        }
        else
        {
            c->reach[b] = 2u;
            seen += 1u;
        }
    }
    for (uint32_t ri = 0u; ri < seen; ri += 1u)
    {
        c->reach[layout[ri]] = 1u;
    }
}

// Independent least-fixed-point live set (instructions, homes, and live home_writes).
static bool wf_b2v_compute_live(const WfB2vCtx* c, WfOptIrArena* scratch, uint8_t* live, uint8_t* hw_live)
{
    const size_t saved = scratch->used;
    const WfOptFunc* const fn = c->fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const uint32_t nvals = ni + nh;
    const uint32_t hwords = nh > 0u ? ((nh + 63u) >> 6) : 0u;
    uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(scratch, ((size_t)ni + 1u) * sizeof(uint32_t), 64u);
    uint64_t* const h_gen =
        nh > 0u ? (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nb + 1u) * (size_t)hwords * sizeof(uint64_t), 64u)
                : NULL;
    uint64_t* const h_kill =
        nh > 0u ? (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nb + 1u) * (size_t)hwords * sizeof(uint64_t), 64u)
                : NULL;
    uint64_t* const h_in =
        nh > 0u ? (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nb + 1u) * (size_t)hwords * sizeof(uint64_t), 64u)
                : NULL;
    uint64_t* const h_behind =
        nh > 0u ? (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nb + 1u) * (size_t)hwords * sizeof(uint64_t), 64u)
                : NULL;
    uint64_t* const h_out =
        nh > 0u ? (uint64_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)hwords * sizeof(uint64_t), 64u) : NULL;
    const bool ok =
        wl != NULL && (nh == 0u || (h_gen != NULL && h_kill != NULL && h_in != NULL && h_behind != NULL && h_out != NULL));
    if (ok)
    {
        if (nh > 0u)
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                if (c->reach[b] != 0u)
                {
                    const WfOptBlock* const blk = &fn->blocks[b];
                    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                    {
                        const uint32_t h = fn->home_writes[blk->hw_off + k].home;
                        if (h < nh)
                        {
                            h_kill[(size_t)b * (size_t)hwords + (h >> 6)] |= (UINT64_C(1) << (h & 63u));
                        }
                    }
                }
            }
        }
        uint32_t top = 0u;
        for (uint32_t i = 0u; i < ni; i += 1u)
        {
            const uint32_t b = c->inst_bb[i];
            if (b < nb && c->reach[b] != 0u && wf_b2v_is_root(&fn->insts[i]))
            {
                live[i] = 1u;
                wl[top] = i;
                top += 1u;
            }
        }
        bool progress = true;
        while (progress)
        {
            progress = false;
            while (top > 0u)
            {
                top -= 1u;
                const uint32_t i = wl[top];
                const uint32_t ibb = c->inst_bb[i];
                const bool is_phi = wf_b2v_is_phi(fn->insts[i].op);
                uint32_t v = BUSTER_WF_IR_VAL_NONE;
                for (uint32_t k = 0u; wf_b2v_operand(fn, i, k, &v); k += 1u)
                {
                    if (wf_b2v_operand_used(c, ibb, i, k))
                    {
                        if (v < ni && live[v] == 0u)
                        {
                            live[v] = 1u;
                            wl[top] = v;
                            top += 1u;
                        }
                        else if (v >= ni && v < nvals)
                        {
                            live[v] = 1u;
                            const uint32_t ubb = is_phi ? fn->preds[fn->blocks[ibb].pred_off + k] : ibb;
                            const uint32_t h = v - ni;
                            if (ubb < nb)
                            {
                                // A phi reads the home behind its edge's block's writes, any other row before them.
                                const size_t at = (size_t)ubb * (size_t)hwords + (h >> 6);
                                const uint64_t bit = UINT64_C(1) << (h & 63u);
                                uint64_t* const read = is_phi && (h_kill[at] & bit) != 0u ? h_behind : h_gen;
                                read[at] |= bit;
                            }
                        }
                    }
                }
            }
            if (nh > 0u)
            {
                bool changed = true;
                while (changed)
                {
                    changed = false;
                    for (uint32_t br = nb; br > 0u; br -= 1u)
                    {
                        const uint32_t b = br - 1u;
                        if (c->reach[b] != 0u)
                        {
                            const WfOptBlock* const blk = &fn->blocks[b];
                            for (uint32_t w = 0u; w < hwords; w += 1u)
                            {
                                uint64_t bo = 0u;
                                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                                {
                                    const uint32_t succ = wf_opt_term_succ_at(fn, b, s, NULL);
                                    if (succ < nb)
                                    {
                                        bo |= h_in[(size_t)succ * (size_t)hwords + w];
                                    }
                                }
                                const size_t idx = (size_t)b * (size_t)hwords + w;
                                const uint64_t nm = h_gen[idx] | (bo & ~h_kill[idx]);
                                if (nm != h_in[idx])
                                {
                                    h_in[idx] = nm;
                                    changed = true;
                                }
                            }
                        }
                    }
                }
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    const WfOptBlock* const blk = &fn->blocks[b];
                    if (c->reach[b] != 0u && blk->hw_count > 0u && blk->succ_count > 0u)
                    {
                        memcpy(h_out, h_behind + (size_t)b * (size_t)hwords, (size_t)hwords * sizeof(uint64_t));
                        for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                        {
                            const uint32_t succ = wf_opt_term_succ_at(fn, b, s, NULL);
                            if (succ < nb)
                            {
                                const uint64_t* const srow = h_in + (size_t)succ * (size_t)hwords;
                                for (uint32_t w = 0u; w < hwords; w += 1u)
                                {
                                    h_out[w] |= srow[w];
                                }
                            }
                        }
                        for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                        {
                            const uint32_t hwi = blk->hw_off + k;
                            if (hw_live[hwi] == 0u)
                            {
                                const WfOptHomeWrite hw = fn->home_writes[hwi];
                                if (hw.home < nh && ((h_out[hw.home >> 6] >> (hw.home & 63u)) & UINT64_C(1)) != 0u)
                                {
                                    hw_live[hwi] = 1u;
                                    progress = true;
                                    if (hw.val < ni && live[hw.val] == 0u)
                                    {
                                        live[hw.val] = 1u;
                                        wl[top] = hw.val;
                                        top += 1u;
                                    }
                                    else if (hw.val >= ni && hw.val < nvals)
                                    {
                                        live[hw.val] = 1u;
                                        const uint32_t sh = hw.val - ni;
                                        h_gen[(size_t)b * (size_t)hwords + (sh >> 6)] |= (UINT64_C(1) << (sh & 63u));
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
    return ok;
}

// Independent least-fixed-point live set reference + live_in verification for K-LiveDCE.
static bool wf_b2_verify_live_dce(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                                  WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const uint32_t nvals = ni + nh;
    const size_t vrows = (size_t)nvals + 1u;
    WfB2vCtx ctx;
    const WfB2vCtx* const c = &ctx;
    const bool ctx_ok = wf_b2v_ctx_init(&ctx, scratch, fn, fi, out, err, "K-LiveDCE", false);
    uint8_t* const live = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, vrows, 64u);
    uint8_t* const hw_live =
        nh > 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)fn->home_write_count + 1u, 64u) : NULL;
    uint32_t* const in_mark = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, vrows * sizeof(uint32_t), 64u);
    uint32_t* const hw_blk_mark =
        nh > 0u ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nh + 1u) * sizeof(uint32_t), 64u) : NULL;
    if (!ctx_ok || live == NULL || in_mark == NULL || (nh > 0u && (hw_live == NULL || hw_blk_mark == NULL)) ||
        !wf_b2v_compute_live(c, scratch, live, hw_live))
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
    }
    else
    {
        wf_b2v_check_order(c);
        wf_b2v_check_layout(c);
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
                if (v >= nvals || live[v] == 0u)
                {
                    wf_b2v_error(c, b, v, "dead or out-of-range value in live_in");
                }
                else
                {
                    in_mark[v] = stamp;
                    v = wf_b2v_next_live_in(c, b, &pos);
                }
            }
            // Every operand of a live row that another block defines (or any home) is live in, and so is every live phi.
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && c->reach[b] != 0u && err->ok; i += 1u)
            {
                const bool phi = wf_b2v_is_phi(fn->insts[i].op);
                if (live[i] != 0u && phi && in_mark[i] != stamp)
                {
                    wf_b2v_error(c, b, i, "live phi missing from block live_in");
                }
                for (uint32_t k = 0u; live[i] != 0u && !phi && err->ok && wf_b2v_operand(fn, i, k, &v); k += 1u)
                {
                    if (((v < ni && c->inst_bb[v] != b) || (v >= ni && v < nvals)) && in_mark[v] != stamp)
                    {
                        wf_b2v_error(c, b, i, "cross-BB operand missing from live_in");
                    }
                }
            }
            // Every live home_write's source that is not defined here is live in; mark homes written here.
            for (uint32_t k = 0u; nh > 0u && k < blk->hw_count && c->reach[b] != 0u && err->ok; k += 1u)
            {
                const uint32_t hwi = blk->hw_off + k;
                if (hw_live[hwi] != 0u)
                {
                    const WfOptHomeWrite hw = fn->home_writes[hwi];
                    hw_blk_mark[hw.home] = stamp;
                    if (((hw.val < ni && c->inst_bb[hw.val] != b) || (hw.val >= ni && hw.val < nvals)) &&
                        in_mark[hw.val] != stamp)
                    {
                        wf_b2v_error(c, b, hw.val, "live home_write source missing from live_in");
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
                while (v < nvals && err->ok)
                {
                    const bool phi = v < ni && c->inst_bb[v] == succ && wf_b2v_is_phi(fn->insts[v].op);
                    const uint32_t need = phi ? wf_b2v_phi_arg_at(fn, v, ord) : v;
                    if (need < ni && c->inst_bb[need] != b && in_mark[need] != stamp)
                    {
                        wf_b2v_error(c, b, need, "edge-required live value missing from predecessor live_in");
                    }
                    else if (need >= ni && need < nvals && hw_blk_mark[need - ni] != stamp && in_mark[need] != stamp)
                    {
                        wf_b2v_error(c, b, need, "edge-required live home missing from predecessor live_in");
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
    uint8_t takes_from; // cc_scale's low half carries the source's width
};

static const WfB2vForm wf_b2v_direct[WF_IR_OP_COUNT] = {
    [WF_IR_OP_SDIV] = { WF_MOP2_IDIV, 2u, 0u, 0u },
    [WF_IR_OP_UDIV] = { WF_MOP2_UDIV, 2u, 0u, 0u },
    [WF_IR_OP_SREM] = { WF_MOP2_IREM, 2u, 0u, 0u },
    [WF_IR_OP_UREM] = { WF_MOP2_UREM, 2u, 0u, 0u },
    [WF_IR_OP_SMULH] = { WF_MOP2_IREM, 2, 0, 0 },
    [WF_IR_OP_UMULH] = { WF_MOP2_UREM, 2, 0, 0 },
    [WF_IR_OP_SHL] = { WF_MOP2_SHLX, 2u, 0u, 0u },
    [WF_IR_OP_LSHR] = { WF_MOP2_SHRX, 2u, 0u, 0u },
    [WF_IR_OP_ASHR] = { WF_MOP2_SARX, 2u, 0u, 0u },
    [WF_IR_OP_NEG] = { WF_MOP2_NEG, 1u, 0u, 0u },
    [WF_IR_OP_NOT] = { WF_MOP2_NOT, 1u, 0u, 0u },
    [WF_IR_OP_I128_MAKE] = { WF_MOP2_I128_MAKE, 2u, 0u, 0u },
    [WF_IR_OP_I128_LO] = { WF_MOP2_I128_LO, 1u, 0u, 0u },
    [WF_IR_OP_I128_HI] = { WF_MOP2_I128_HI, 1u, 0u, 0u },
    [WF_IR_OP_FNEG] = { WF_MOP2_FNEG, 1u, 0u, 0u },
    [WF_IR_OP_FMA] = { WF_MOP2_FMA, 3u, 0u, 0u },
    [WF_IR_OP_TRUNC] = { WF_MOP2_TRUNC, 1u, 0u, 0u },
    [WF_IR_OP_PTRTOINT] = { WF_MOP2_BITCAST, 1u, 0u, 0u },
    [WF_IR_OP_INTTOPTR] = { WF_MOP2_BITCAST, 1u, 0u, 0u },
    [WF_IR_OP_BITCAST] = { WF_MOP2_BITCAST, 1u, 0u, 0u },
    [WF_IR_OP_FPTRUNC] = { WF_MOP2_FPTRUNC, 1u, 0u, 1u },
    [WF_IR_OP_UITOFP] = { WF_MOP2_UITOFP, 1u, 0u, 1u },
    [WF_IR_OP_FPTOSI] = { WF_MOP2_FPTOSI, 1u, 0u, 1u },
    [WF_IR_OP_FPTOUI] = { WF_MOP2_FPTOUI, 1u, 0u, 1u },
    [WF_IR_OP_ATOMIC_LOAD] = { WF_MOP2_ATOMIC_LOAD, 1u, 1u, 0u },
    [WF_IR_OP_ATOMIC_STORE] = { WF_MOP2_ATOMIC_STORE, 2u, 1u, 0u },
    [WF_IR_OP_ATOMIC_RMW] = { WF_MOP2_ATOMIC_RMW, 2u, 1u, 0u },
    [WF_IR_OP_ATOMIC_CAS] = { WF_MOP2_ATOMIC_CAS, 3u, 1u, 0u },
    [WF_IR_OP_FENCE] = { WF_MOP2_FENCE, 0u, 0u, 0u },
    [WF_IR_OP_LOAD_ALIGNED_PAGE] = { WF_MOP2_VLOAD_PAGE, 3u, 0u, 0u },
    [WF_IR_OP_VBROADCAST] = { WF_MOP2_VBROADCAST, 1u, 1u, 0u },
    [WF_IR_OP_VEXTRACT_LANE] = { WF_MOP2_VEXTRACT, 1u, 1u, 0u },
    [WF_IR_OP_VINSERT_LANE] = { WF_MOP2_VINSERT, 2u, 1u, 0u },
    [WF_IR_OP_INLINE_ASM] = { WF_MOP2_INLINE_ASM, 0u, 1u, 0u },
    [WF_IR_OP_VA_START] = { WF_MOP2_VA_START, 1u, 0u, 0u },
    [WF_IR_OP_VA_COPY] = { WF_MOP2_VA_COPY, 2u, 0u, 0u },
    [WF_IR_OP_VA_END] = { WF_MOP2_VA_END, 1u, 0u, 0u },
    [WF_IR_OP_UNREACHABLE] = { WF_MOP2_UD2, 0u, 0u, 0u },
    [WF_IR_OP_X86_UN] = { WF_MOP2_X86, 1u, 1u, 0u },
    [WF_IR_OP_X86_BIN] = { WF_MOP2_X86, 2u, 1u, 0u },
    [WF_IR_OP_X86_SYS] = { WF_MOP2_X86_SYS, 1u, 1u, 0u },
    [WF_IR_OP_X86_NUL] = { WF_MOP2_X86, 0u, 1u, 0u },
    [WF_IR_OP_VEC_UN] = { WF_MOP2_VEC, 1u, 1u, 1u },
    [WF_IR_OP_VEC_BIN] = { WF_MOP2_VEC, 2u, 1u, 0u },
    [WF_IR_OP_VEC_CMP] = { WF_MOP2_VEC, 3u, 1u, 1u },
    [WF_IR_OP_VEC_TER] = { WF_MOP2_VEC, 3u, 1u, 1u },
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
#define BUSTER_WF_B2V_CC_B 2u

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

// ucomis sets ZF, PF and CF for a NaN, CF alone for less and ZF alone for equal (Intel SDM vol. 2, UCOMISD), so B, BE, E
// and P hold for a NaN and A, AE, NE and NP don't. A predicate that is false for a NaN needs one of the latter, and one
// that is true one of the former, which fixes the order of the operands; no single condition tells equal from both.
#define BUSTER_WF_B2V_CC_BAD 0xFFu

static uint8_t wf_b2v_float_cc(uint32_t pred, bool swapped)
{
    pred &= BUSTER_WF_IR_FCMP_PRED_MASK;
    static const uint8_t cc[WF_IR_FCMP_COUNT][2] = {
        [WF_IR_FCMP_OEQ] = { BUSTER_WF_B2_CC_OEQ, BUSTER_WF_B2_CC_OEQ },
        [WF_IR_FCMP_UNE] = { BUSTER_WF_B2_CC_UNE, BUSTER_WF_B2_CC_UNE },
        [WF_IR_FCMP_OGT] = { 7u, BUSTER_WF_B2V_CC_BAD },
        [WF_IR_FCMP_OGE] = { 3u, BUSTER_WF_B2V_CC_BAD },
        [WF_IR_FCMP_OLT] = { BUSTER_WF_B2V_CC_BAD, 7u },
        [WF_IR_FCMP_OLE] = { BUSTER_WF_B2V_CC_BAD, 3u },
        [WF_IR_FCMP_ULT] = { 2u, BUSTER_WF_B2V_CC_BAD },
        [WF_IR_FCMP_ULE] = { 6u, BUSTER_WF_B2V_CC_BAD },
        [WF_IR_FCMP_UGT] = { BUSTER_WF_B2V_CC_BAD, 2u },
        [WF_IR_FCMP_UGE] = { BUSTER_WF_B2V_CC_BAD, 6u },
        [WF_IR_FCMP_ONE] = { 5u, 5u },
        [WF_IR_FCMP_UEQ] = { 4u, 4u },
        [WF_IR_FCMP_ORD] = { 11u, 11u },
        [WF_IR_FCMP_UNO] = { 10u, 10u },
    };
    return pred < WF_IR_FCMP_COUNT ? cc[pred][swapped ? 1u : 0u] : BUSTER_WF_B2V_CC_BAD;
}

// Whether the row computes on __int128 or long double, for which x86-64 has no one instruction: K-Emit expands it.
static bool wf_b2v_is_wide_row(const WfB2vCtx* c, uint32_t i)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const uint8_t op = ins->op;
    const bool halves = op == WF_IR_OP_I128_MAKE || op == WF_IR_OP_I128_LO || op == WF_IR_OP_I128_HI;
    const bool computes = !halves && ((op >= WF_IR_OP_ADD && op <= WF_IR_OP_FCMP) || (op >= WF_IR_OP_TRUNC && op <= WF_IR_OP_BITCAST));
    const uint8_t from = computes ? wf_b2v_val_ty(c, ins->op0) : 0u;
    const bool moves = op == WF_IR_OP_BITCAST && (ins->ty == from || ins->ty == WF_IR_TY_V128 || from == WF_IR_TY_V128);
    return computes && !moves &&
           (ins->ty == WF_IR_TY_I128 || ins->ty == WF_IR_TY_F80 || from == WF_IR_TY_I128 || from == WF_IR_TY_F80);
}

// The registers left for a call's arguments (System V x86-64 psABI 3.2.3): rdi, rsi, rdx, rcx, r8 and r9, and xmm0..7.
typedef struct WfB2vAbi WfB2vAbi;
struct WfB2vAbi
{
    uint32_t gprs;
    uint32_t xmms;
    uint32_t stack; // bytes
};

// Where the parts of a value of class CLS and SIZE bytes go: registers REG[0] and REG[1], REG_NONE for a part without one,
// or, all of it, *STACK bytes into the arguments on the stack, at a multiple of ALIGN there. An aggregate goes to
// registers whole or not at all.
static bool wf_b2v_abi_place(WfB2vAbi* abi, uint8_t cls, uint32_t size, uint32_t align, uint8_t reg[2], uint32_t* stack)
{
    static const uint8_t gpr[6] = { BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
                                    BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9 };
    uint32_t g = abi->gprs;
    uint32_t x = abi->xmms;
    bool fits = true;
    bool any = false;
    for (uint32_t part = 0u; part < 2u; part += 1u)
    {
        const uint8_t kind = wf_ir_abi_part(cls, part);
        const bool integer = kind == 1u;
        reg[part] = BUSTER_WF_B2_REG_NONE;
        any = any || kind != 0u;
        fits = fits && (kind == 0u || (integer ? g < 6u : x < 8u));
        if (fits && kind != 0u)
        {
            reg[part] = integer ? gpr[g] : (uint8_t)(BUSTER_WF_B2_XMM_BASE + x);
            g += integer ? 1u : 0u;
            x += integer ? 0u : 1u;
        }
    }
    const bool in_regs = any && fits;
    if (in_regs)
    {
        abi->gprs = g;
        abi->xmms = x;
    }
    else
    {
        abi->stack = (abi->stack + align - 1u) & ~(align - 1u);
        *stack = abi->stack;
        abi->stack += (size + 7u) & ~7u;
    }
    return in_regs;
}

// The class of a value that is no aggregate: INTEGER for integers and pointers, SSE for float and double, SSE and SSEUPs for a
// vector, two INTEGERs for __int128, and memory for long double.
static uint8_t wf_b2v_scalar_class(uint8_t ty)
{
    return ty == WF_IR_TY_I128                                ? (uint8_t)WF_IR_ABI_INT_INT
           : ty == WF_IR_TY_F80                               ? (uint8_t)WF_IR_ABI_X87
           : ty == WF_IR_TY_V128                              ? (uint8_t)WF_IR_ABI_VEC16
           : ty == WF_IR_TY_V256                              ? (uint8_t)WF_IR_ABI_VEC32
           : ty == WF_IR_TY_V512                              ? (uint8_t)WF_IR_ABI_VEC64
           : wf_b2_type_rclass(ty) == WF_B2_RC_XMM           ? (uint8_t)WF_IR_ABI_SSE
                                                               : (uint8_t)WF_IR_ABI_INT;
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

// Operand slots without a value hold val_count in the stream.
static uint32_t wf_b2v_val(const WfB2vCtx* c, uint32_t v)
{
    return v == c->val_count ? BUSTER_WF_IR_VAL_NONE : v;
}

// Every field the encoder reads. cc_scale's bit 6 lets it use a one-byte immediate, so it may be set only when the
// immediate fits one; clear costs bytes and nothing else.
static bool wf_b2v_same(const WfB2vCtx* c, const WfOptMop* m, WfOptMop want)
{
    const bool has_short = want.op != WF_MOP2_COPY && want.op != WF_MOP2_FILL &&
                           (want.flags & BUSTER_WF_VMOP_F_HAS_MEM) == 0u && wf_b2v_fits_i8(m->disp) &&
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
        m.op = ins->op == WF_IR_OP_SYMADDR ? WF_MOP2_LEA_RIP : WF_MOP2_LEA_BLOCK;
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

// Whether the row's materialization is M.
static bool wf_b2v_materializes(const WfB2vCtx* c, const WfOptMop* m, uint32_t v)
{
    return wf_b2v_same(c, m, wf_b2v_materialize(c, v));
}

#define BUSTER_WF_B2V_TERMS 8u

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

// The shift that makes a product by constant V a sum, x + (x << shift), for 3, 5 or 9, or 0.
static uint32_t wf_b2v_lea_mul_shift(const WfB2vCtx* c, uint32_t v)
{
    int32_t by = 0;
    const bool ok = wf_b2v_const_i32(c, v, &by);
    return !ok ? 0 : by == 3 ? 1 : by == 5 ? 2 : by == 9 ? 3 : 0;
}

// Expand V through the rows that make it until only BASE and INDEX << SCALE, what the operation reads in registers, are
// left. Each stands for one term: in c + c with a constant c, the operation may read one c and have the other as its
// displacement. WIDTH bytes of the result are used, so a row at least that wide may be split; a narrower index would need
// its extension, which no address form has. WHOLE splits V itself even where the operation also reads V.
static WfB2vSum wf_b2v_sum(const WfB2vCtx* c, uint32_t v, bool whole, uint32_t base, uint32_t index, uint32_t scale, uint32_t width)
{
    const WfOptFunc* const fn = c->fn;
    WfB2vSum s;
    uint32_t todo[BUSTER_WF_B2V_TERMS + 2u];
    uint32_t todo_shift[BUSTER_WF_B2V_TERMS + 2u];
    uint32_t top = 1u;
    bool base_left = base != BUSTER_WF_IR_VAL_NONE;
    bool index_left = index != BUSTER_WF_IR_VAL_NONE;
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
        const bool split = whole && step == 0u;
        const bool is_base = !split && base_left && x == base && sh == 0u;
        const bool is_index = !split && !is_base && index_left && x == index && sh == scale;
        const bool held = is_base || is_index;
        const bool is_inst = x < fn->inst_count;
        const bool known = x < fn->inst_count + fn->home_count && step < 4u * BUSTER_WF_B2V_TERMS;
        const WfOptInst* const ins = is_inst ? &fn->insts[x] : NULL;
        const bool wide = known && wf_b2_type_width(wf_b2v_val_ty(c, x)) >= width;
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
                base_left = base_left && !is_base;
                index_left = index_left && !is_index;
            }
        }
        else if (ins == NULL)
        {
            s.ok = false;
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
        else if (ins->op == WF_IR_OP_SUB && wide && wf_b2v_const_i32(c, ins->op1, &by))
        {
            s.constant -= (uint64_t)(int64_t)by << sh;
            todo[top] = ins->op0;
            todo_shift[top] = sh;
            top += 1;
        }
        else if (ins->op == WF_IR_OP_SHL && wide && wf_b2v_const_i32(c, ins->op1, &by) && by >= 0 && sh + (uint32_t)by <= 3u)
        {
            todo[top] = ins->op0;
            todo_shift[top] = sh + (uint32_t)by;
            top += 1u;
        }
        else if (ins->op == WF_IR_OP_MUL && wide && top + 2 <= BUSTER_WF_B2V_TERMS)
        {
            // Three, five or nine times a value is the value and two, four or eight times it.
            // When both operands are such constants, expand the one the operation reads as base or index.
            const uint32_t sh0 = wf_b2v_lea_mul_shift(c, ins->op0);
            const uint32_t sh1 = wf_b2v_lea_mul_shift(c, ins->op1);
            const bool ok0 = sh0 != 0 && sh + sh0 <= 3;
            const bool ok1 = sh1 != 0 && sh + sh1 <= 3;
            const bool want_op1 = (base_left && ins->op1 == base) || (index_left && ins->op1 == index);
            const bool want_op0 = (base_left && ins->op0 == base) || (index_left && ins->op0 == index);
            const bool use0 = ok0 && (!ok1 || (want_op1 && !want_op0));
            const uint32_t mul_sh = use0 ? sh0 : sh1;
            const uint32_t of = use0 ? ins->op1 : ins->op0;
            if (ok0 || ok1)
            {
                todo[top] = of;
                todo_shift[top] = sh + mul_sh;
                todo[top + 1] = of;
                todo_shift[top + 1] = sh;
                top += 2;
            }
            else
            {
                s.ok = false;
            }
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

// Whether M's memory operand, BASE + (INDEX << scale) + disp, or the symbol in aux, is the address PTR.
static bool wf_b2v_address(const WfB2vCtx* c, const WfOptMop* m, uint32_t ptr, uint32_t base, uint32_t index)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t where = m->flags & (BUSTER_WF_VMOP_F_MEM_RIP | BUSTER_WF_VMOP_F_MEM_FRAME);
    const uint32_t b = wf_b2v_val(c, base);
    const uint32_t x = wf_b2v_val(c, index);
    const WfB2vSum s = wf_b2v_sum(c, ptr, false, b, x, wf_b2_unpack_scale(m->cc_scale), 8u);
    bool ok = wf_b2v_sum_is(&s, b, x, wf_b2_unpack_scale(m->cc_scale)) && (m->flags & BUSTER_WF_VMOP_F_HAS_MEM) != 0u;
    uint64_t disp = s.constant;
    if (s.symaddr != none)
    {
        const uint32_t sym = wf_ir_aux_lo(c->fn->aux[s.symaddr].imm_u64);
        ok = ok && s.alloca == none && s.terms == 0u && where == BUSTER_WF_VMOP_F_MEM_RIP;
        ok = ok && m->aux == sym;
    }
    else if (s.alloca != none)
    {
        ok = ok && s.terms == 0u && where == BUSTER_WF_VMOP_F_MEM_FRAME && c->alloca_off[s.alloca] != 0u;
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
    return load < fn->inst_count && fn->insts[load].op == WF_IR_OP_LOAD && !wf_b2v_is_volatile_read(&fn->insts[load]) &&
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
    // A RIP-relative operand names its symbol in aux, any other the load it stands for.
    const bool rip = (m->flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u;
    bool ok = wf_b2v_absorbs_load(c, b, i, load);
    if (ok)
    {
        WfOptMop want = wf_b2v_want(op, width, dst, reg, wf_b2v_val(c, m->v_src1), wf_b2v_val(c, m->v_src2));
        want.cc_scale = wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(m->cc_scale), false);
        want.flags = wf_b2v_mem_flags(m);
        want.disp = m->disp;
        want.aux = rip ? m->aux : load;
        ok = wf_b2v_same(c, m, want) && wf_b2v_address(c, m, c->fn->insts[load].op0, m->v_src1, m->v_src2);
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
    const WfB2vSum s = wf_b2v_sum(c, i, true, b, x, scale, width);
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
    const WfOptInst* const o = other < fn->inst_count ? &fn->insts[other] : NULL;
    int32_t one = 0;
    bool ok = false;
    if (o != NULL && o->op == WF_IR_OP_NOT)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_ANDN, width, i, o->op0, a, none));
    }
    else if (o != NULL && o->op == WF_IR_OP_NEG && o->op0 == a)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_BLSI, width, i, a, none, none));
    }
    else if (o != NULL && o->op == WF_IR_OP_SUB && o->op0 == a && wf_b2v_const_i32(c, o->op1, &one) && one == 1)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_BLSR, width, i, a, none, none));
    }
    return ok;
}

// Whether V is AND(x, MASK) in either order; returns x or VAL_NONE.
static uint32_t wf_b2v_rot_unmask(const WfOptFunc* fn, uint32_t v, uint64_t mask)
{
    uint32_t res = BUSTER_WF_IR_VAL_NONE;
    if (v < fn->inst_count && fn->insts[v].op == WF_IR_OP_AND)
    {
        const uint32_t p0 = fn->insts[v].op0;
        const uint32_t p1 = fn->insts[v].op1;
        if (p1 < fn->inst_count && fn->insts[p1].op == WF_IR_OP_ICONST && fn->aux[p1].imm_u64 == mask)
        {
            res = p0;
        }
        else if (p0 < fn->inst_count && fn->insts[p0].op == WF_IR_OP_ICONST && fn->aux[p0].imm_u64 == mask)
        {
            res = p1;
        }
    }
    return res;
}

// Whether V is NEG(N) (when MASKED) or SUB(K, N) with K congruent to 0 mod BITS (or K == BITS when !MASKED).
static bool wf_b2v_rot_neg_of(const WfOptFunc* fn, uint32_t v, uint32_t n, uint64_t mask, uint32_t bits, bool masked)
{
    bool ok = false;
    if (v < fn->inst_count)
    {
        const WfOptInst* const ins = &fn->insts[v];
        if (masked && ins->op == WF_IR_OP_NEG && ins->op0 == n)
        {
            ok = true;
        }
        else if (ins->op == WF_IR_OP_SUB && ins->op1 == n && ins->op0 < fn->inst_count &&
                 fn->insts[ins->op0].op == WF_IR_OP_ICONST)
        {
            const uint64_t kv = fn->aux[ins->op0].imm_u64;
            ok = masked ? (kv & mask) == 0u : kv == (uint64_t)bits;
        }
    }
    return ok;
}

static bool wf_b2v_is_pure_addr_un(uint8_t op)
{
    return op == WF_IR_OP_ZEXT || op == WF_IR_OP_SEXT || op == WF_IR_OP_TRUNC || op == WF_IR_OP_PTRTOINT ||
           op == WF_IR_OP_INTTOPTR || op == WF_IR_OP_BITCAST || op == WF_IR_OP_NEG || op == WF_IR_OP_NOT;
}

static bool wf_b2v_is_pure_addr_bin(uint8_t op)
{
    return op == WF_IR_OP_PTRADD || op == WF_IR_OP_ADD || op == WF_IR_OP_SUB || op == WF_IR_OP_MUL ||
           op == WF_IR_OP_AND || op == WF_IR_OP_OR || op == WF_IR_OP_XOR || op == WF_IR_OP_SHL ||
           op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR;
}

static bool wf_b2v_peel_ptradd(const WfOptFunc* fn, uint32_t* p_io, uint64_t* off_out)
{
    const uint32_t ni = fn->inst_count;
    uint32_t cur = *p_io;
    uint64_t d = 0u;
    uint32_t hops = 0u;
    while (hops < 6u && cur < ni && fn->insts[cur].op == WF_IR_OP_PTRADD)
    {
        const uint32_t o1 = fn->insts[cur].op1;
        if (o1 < ni && fn->insts[o1].op == WF_IR_OP_ICONST)
        {
            d += fn->aux[o1].imm_u64;
            cur = fn->insts[cur].op0;
            hops += 1u;
        }
        else
        {
            break;
        }
    }
    *p_io = cur;
    *off_out = d;
    return hops != 0u;
}

// Independent bounded equality check for two pure address expressions.
static bool wf_b2v_same_pure_val(const WfOptFunc* fn, uint32_t a, uint32_t b)
{
    const uint32_t ni = fn->inst_count;
    uint32_t pa[12];
    uint32_t pb[12];
    pa[0] = a;
    pb[0] = b;
    uint32_t top = 1u;
    bool ok = true;
    for (uint32_t steps = 0u; top > 0u && ok; steps += 1u)
    {
        if (steps >= 16u)
        {
            ok = false;
        }
        else
        {
            top -= 1u;
            uint32_t x = pa[top];
            uint32_t y = pb[top];
            if (x == y)
            {
                // Identical SSA value or home.
            }
            else if (x >= ni || y >= ni || fn->insts[x].ty != fn->insts[y].ty)
            {
                ok = false;
            }
            else
            {
                uint64_t dx = 0u;
                uint64_t dy = 0u;
                const bool px = fn->insts[x].op == WF_IR_OP_PTRADD && wf_b2v_peel_ptradd(fn, &x, &dx);
                const bool py = fn->insts[y].op == WF_IR_OP_PTRADD && wf_b2v_peel_ptradd(fn, &y, &dy);
                if (px || py)
                {
                    if (dx != dy)
                    {
                        ok = false;
                    }
                    else if (x != y)
                    {
                        pa[top] = x;
                        pb[top] = y;
                        top += 1u;
                    }
                }
                else
                {
                    const WfOptInst* const ix = &fn->insts[x];
                    const WfOptInst* const iy = &fn->insts[y];
                    const uint8_t op = ix->op;
                    if (iy->op != op)
                    {
                        ok = false;
                    }
                    else if (op == WF_IR_OP_ICONST)
                    {
                        ok = fn->aux[x].imm_u64 == fn->aux[y].imm_u64;
                    }
                    else if (op == WF_IR_OP_SYMADDR)
                    {
                        ok = wf_ir_aux_lo(fn->aux[x].imm_u64) == wf_ir_aux_lo(fn->aux[y].imm_u64);
                    }
                    else if (wf_b2v_is_pure_addr_un(op))
                    {
                        pa[top] = ix->op0;
                        pb[top] = iy->op0;
                        top += 1u;
                    }
                    else if (wf_b2v_is_pure_addr_bin(op) && top + 2u <= 12u)
                    {
                        pa[top] = ix->op0;
                        pb[top] = iy->op0;
                        pa[top + 1u] = ix->op1;
                        pb[top + 1u] = iy->op1;
                        top += 2u;
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
        }
    }
    return ok;
}

// Whether XL and XR are either the same SSA value or two non-volatile loads in block B of the same pure address
// and type with no intervening memory barrier; writes the kept operand to *OUT_X.
static bool wf_b2v_rot_same_load(const WfB2vCtx* c, uint32_t b, uint32_t i, uint32_t xl, uint32_t xr, uint32_t* out_x)
{
    bool ok = false;
    *out_x = BUSTER_WF_IR_VAL_NONE;
    if (xl == xr)
    {
        *out_x = xl;
        ok = true;
    }
    else
    {
        const WfOptFunc* const fn = c->fn;
        const uint32_t lo = xl < xr ? xl : xr;
        const uint32_t hi = xl < xr ? xr : xl;
        if (lo < hi && hi < i && hi < fn->inst_count && fn->insts[lo].op == WF_IR_OP_LOAD &&
            fn->insts[hi].op == WF_IR_OP_LOAD && fn->insts[lo].ty == fn->insts[hi].ty &&
            !wf_b2v_is_volatile_read(&fn->insts[lo]) && !wf_b2v_is_volatile_read(&fn->insts[hi]) &&
            c->inst_bb[lo] == b && c->inst_bb[hi] == b && c->mem_epoch[lo] == c->mem_epoch[hi] &&
            wf_b2v_same_pure_val(fn, fn->insts[lo].op0, fn->insts[hi].op0))
        {
            *out_x = lo;
            ok = true;
        }
    }
    return ok;
}

// Rotate selection (#6246, #6958): SHLX (rol) or SHRX (ror / rorx) with cc_scale ROT_TW or ROT_RORX, for full-width
// (OR/XOR/ADD of SHL+LSHR) or C-promoted 8/16-bit (TRUNC of OR/XOR/ADD of SHL(zext x) + LSHR/ASHR(zext x)).
static bool wf_b2v_is_rotate(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint8_t width, bool narrow)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t rot = m->cc_scale & 0x3Fu;
    const bool by_imm = (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u;
    const bool left = m->op == WF_MOP2_SHLX;
    const uint32_t bits = (uint32_t)width * 8u;
    const uint64_t mask = (uint64_t)bits - 1u;
    const uint8_t rty = fn->insts[i].ty;
    const bool ty_ok = narrow ? (rty == WF_IR_TY_I8 || rty == WF_IR_TY_I16) : (rty >= WF_IR_TY_I8 && rty <= WF_IR_TY_I64);
    const bool form_ok = ty_ok && (m->op == WF_MOP2_SHLX || m->op == WF_MOP2_SHRX) &&
                         (width == 1u || width == 2u || width == 4u || width == 8u) &&
                         (rot == BUSTER_WF_B2_ROT_TW ||
                          (rot == BUSTER_WF_B2_ROT_RORX && !left && by_imm && (width == 4u || width == 8u)));
    const uint32_t root_id = narrow ? fn->insts[i].op0 : i;
    bool ok = false;
    if (form_ok && root_id < fn->inst_count)
    {
        const WfOptInst* const root = &fn->insts[root_id];
        const bool root_ok = root->op == WF_IR_OP_OR || root->op == WF_IR_OP_XOR || root->op == WF_IR_OP_ADD;
        if (root_ok && root->op0 < fn->inst_count && root->op1 < fn->inst_count)
        {
            const uint8_t o0 = fn->insts[root->op0].op;
            const uint8_t o1 = fn->insts[root->op1].op;
            const bool r0_ok = o0 == WF_IR_OP_LSHR || (narrow && o0 == WF_IR_OP_ASHR);
            const bool r1_ok = o1 == WF_IR_OP_LSHR || (narrow && o1 == WF_IR_OP_ASHR);
            const bool l0 = o0 == WF_IR_OP_SHL && r1_ok;
            const bool l1 = o1 == WF_IR_OP_SHL && r0_ok;
            if (l0 || l1)
            {
                const WfOptInst* const shl = &fn->insts[l0 ? root->op0 : root->op1];
                const WfOptInst* const shr = &fn->insts[l0 ? root->op1 : root->op0];
                uint32_t x = none;
                if (narrow)
                {
                    const uint32_t zl = shl->op0;
                    const uint32_t zr = shr->op0;
                    if (zr < fn->inst_count && fn->insts[zr].op == WF_IR_OP_ZEXT &&
                        wf_b2v_val_ty(c, fn->insts[zr].op0) == fn->insts[i].ty && zl < fn->inst_count &&
                        fn->insts[zl].op == WF_IR_OP_ZEXT && wf_b2v_val_ty(c, fn->insts[zl].op0) == fn->insts[i].ty)
                    {
                        (void)wf_b2v_rot_same_load(c, b, i, fn->insts[zl].op0, fn->insts[zr].op0, &x);
                    }
                }
                else
                {
                    (void)wf_b2v_rot_same_load(c, b, i, shl->op0, shr->op0, &x);
                }
                if (x != none && by_imm)
                {
                    if (shl->op1 < fn->inst_count && fn->insts[shl->op1].op == WF_IR_OP_ICONST &&
                        shr->op1 < fn->inst_count && fn->insts[shr->op1].op == WF_IR_OP_ICONST)
                    {
                        const uint64_t c_l = fn->aux[shl->op1].imm_u64;
                        const uint64_t c_r = fn->aux[shr->op1].imm_u64;
                        if (c_l > 0u && c_l < bits && c_r > 0u && c_r < bits && c_l + c_r == bits)
                        {
                            WfOptMop want = wf_b2v_want(m->op, width, i, x, none, none);
                            want.cc_scale = rot;
                            want.flags = BUSTER_WF_VMOP_F_HAS_IMM;
                            want.disp = (int32_t)(left ? c_l : c_r);
                            ok = wf_b2v_same(c, m, want);
                        }
                    }
                }
                else if (x != none)
                {
                    const uint32_t pos_v = left ? shl->op1 : shr->op1;
                    const uint32_t neg_v = left ? shr->op1 : shl->op1;
                    const uint32_t n = wf_b2v_val(c, m->v_src1);
                    bool cnt_ok = false;
                    if (n != none)
                    {
                        const uint32_t neg_in =
                            root->op == WF_IR_OP_OR ? wf_b2v_rot_unmask(fn, neg_v, mask) : none;
                        if (neg_in != none)
                        {
                            const uint32_t pos_in = wf_b2v_rot_unmask(fn, pos_v, mask);
                            cnt_ok = (pos_in == n || (!narrow && pos_v == n)) &&
                                     wf_b2v_rot_neg_of(fn, neg_in, n, mask, bits, true);
                        }
                        if (!cnt_ok && pos_v == n && wf_b2v_rot_neg_of(fn, neg_v, n, mask, bits, false))
                        {
                            cnt_ok = true;
                        }
                    }
                    if (cnt_ok)
                    {
                        WfOptMop want = wf_b2v_want(m->op, width, i, x, n, none);
                        want.cc_scale = rot;
                        ok = wf_b2v_same(c, m, want);
                    }
                }
            }
        }
    }
    return ok;
}

static bool wf_b2v_arith_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const WfB2vArith f = wf_b2v_arith[ins->op];
    const uint8_t w = wf_b2_type_width(ins->ty);
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = (ins->op == WF_IR_OP_OR || ins->op == WF_IR_OP_XOR || ins->op == WF_IR_OP_ADD) &&
              (m->op == WF_MOP2_SHLX || m->op == WF_MOP2_SHRX) && wf_b2v_is_rotate(c, b, i, m, w, false);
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
            ok = (ins->op == WF_IR_OP_ADD || ins->op == WF_IR_OP_SUB || ins->op == WF_IR_OP_MUL) && m->op == WF_MOP2_LEA_SIB && (w == 4u || w == 8u) && wf_b2v_is_lea(c, i, m, w);
        }
    }
    return ok;
}

// Whether row I is mask.any or mask.all.
static bool wf_b2v_is_mask_test(const WfB2vCtx* c, uint32_t i)
{
    const uint32_t what = i < c->fn->inst_count && c->fn->insts[i].op == WF_IR_OP_VEC_BIN ? wf_ir_vec_what(wf_ir_aux_lo(c->fn->aux[i].imm_u64)) : (uint32_t)WF_VEC_COUNT;
    return what == WF_VEC_KANY || what == WF_VEC_KALL;
}

// Whether value V is a constant whose lowest LANES bits are all set, so that as an active mask it leaves no lane out.
static bool wf_b2v_every_lane(const WfB2vCtx* c, uint32_t v, uint32_t lanes)
{
    const bool constant = v < c->fn->inst_count && c->fn->insts[v].op == WF_IR_OP_ICONST;
    const uint64_t bits = constant ? c->fn->aux[v].imm_u64 : 0u;
    uint32_t set = 0u;
    while (set < lanes && ((bits >> set) & 1u) != 0u)
    {
        set += 1u;
    }
    return set == lanes;
}

// Whether M is the test of row T, mask.any or mask.all: of both masks, or of the first alone where the active one has every bit of its
// type. ZF is set when they have no bit in common, CF when the first has all of the active one's.
static bool wf_b2v_tests_mask(const WfB2vCtx* c, const WfOptMop* m, uint32_t t, uint8_t* cc)
{
    const WfOptInst* const ins = &c->fn->insts[t];
    const uint8_t w = wf_b2_type_width(wf_b2v_val_ty(c, ins->op0));
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    WfOptMop want = wf_b2v_want(WF_MOP2_VEC, w, none, ins->op0, ins->op1, none);
    want.cc_scale = w;
    want.aux = wf_ir_aux_lo(c->fn->aux[t].imm_u64);
    want.v_src1 = wf_b2v_val(c, m->v_src1) == none && wf_b2v_every_lane(c, ins->op1, 8u * w) ? none : want.v_src1;
    *cc = wf_ir_vec_what(want.aux) == WF_VEC_KANY ? BUSTER_WF_B2V_CC_NE : BUSTER_WF_B2V_CC_B;
    return wf_b2v_same(c, m, want);
}

// The mask of row I, a gather, a scatter or a scatter's vec.mask: the gather's own, or that of the last vec.mask up to I in I's block.
static uint32_t wf_b2v_lanes_of(const WfB2vCtx* c, uint32_t i)
{
    const WfOptFunc* const fn = c->fn;
    const bool gathers = fn->insts[i].op == WF_IR_OP_VEC_GATHER;
    uint32_t at = i;
    while (!gathers && at > fn->blocks[c->inst_bb[i]].inst_off && fn->insts[at].op != WF_IR_OP_VEC_MASK)
    {
        at -= 1u;
    }
    return gathers ? fn->insts[i].op2 : fn->insts[at].op == WF_IR_OP_VEC_MASK ? fn->insts[at].op0 : BUSTER_WF_IR_VAL_NONE;
}

// Whether M moves MASK to k7: from its register, or as the constant that it is.
static bool wf_b2v_is_mask_in(const WfB2vCtx* c, const WfOptMop* m, uint32_t mask)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const bool constant = mask < c->fn->inst_count && c->fn->insts[mask].op == WF_IR_OP_ICONST;
    WfOptMop want = wf_b2v_want(WF_MOP2_MASK_IN, wf_b2_type_width(wf_b2v_val_ty(c, mask)), none, none, constant ? none : mask, none);
    if (constant)
    {
        want.flags = BUSTER_WF_VMOP_F_HAS_IMM;
        want.disp = (int32_t)wf_ir_aux_lo(c->fn->aux[mask].imm_u64);
        want.aux = wf_ir_aux_hi(c->fn->aux[mask].imm_u64);
    }
    return wf_b2v_same(c, m, want);
}

// Whether the N operations at M are row I, a load, store, gather or scatter. A gather has its mask's move to k7 before it, and a load or store
// may be without a mask that has every lane. No symbol is ever in the address, since the operation is where that would be.
static bool wf_b2v_vec_access_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const bool loads = ins->op == WF_IR_OP_VEC_LOAD;
    const bool stores = ins->op == WF_IR_OP_VEC_STORE;
    const bool gathers = ins->op == WF_IR_OP_VEC_GATHER;
    const uint32_t mask = loads ? ins->op1 : stores ? ins->op2 : none;
    const uint8_t w = wf_b2_type_width(loads || gathers ? ins->ty : wf_b2v_val_ty(c, stores ? ins->op1 : ins->op2));
    WfOptMop at = m[n - 1u];
    const uint32_t base = wf_b2v_val(c, at.v_src0);
    const uint32_t index = loads ? wf_b2v_val(c, at.v_src1) : none;
    WfOptMop want = wf_b2v_want(WF_MOP2_VEC, w, loads || gathers ? i : none, base, loads ? index : ins->op1, mask != none || gathers ? mask : ins->op2);
    want.flags = BUSTER_WF_VMOP_F_HAS_MEM | (at.flags & BUSTER_WF_VMOP_F_MEM_FRAME);
    want.disp = at.disp;
    want.aux = wf_ir_aux_lo(c->fn->aux[i].imm_u64);
    want.cc_scale = loads ? wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(at.cc_scale), false) : stores ? 0u : wf_b2_type_width(wf_b2v_val_ty(c, ins->op1));
    if (mask != none && wf_b2v_val(c, at.v_src2) == none && wf_b2v_every_lane(c, mask, w / wf_ir_vec_lanes[wf_ir_vec_what(want.aux)]))
    {
        want.v_src2 = none;
    }
    const bool same = n == (gathers ? 2u : 1u) && wf_b2v_same(c, &at, want);
    at.cc_scale = loads ? at.cc_scale : 0u;
    return same && wf_b2v_address(c, &at, ins->op0, base, index) && (!gathers || wf_b2v_is_mask_in(c, m, ins->op2));
}

// Whether M sets the flags for condition row COND, and the condition code *CC under which COND holds after it. COND in a
// register is tested against itself; an absorbed comparison is made here, either way round.
static bool wf_b2v_sets_flags(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t cond, uint8_t* cc)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const ins = cond < fn->inst_count ? &fn->insts[cond] : NULL;
    bool ok = cond != i && wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_TEST_RR, 1u, none, cond, cond, none));
    *cc = BUSTER_WF_B2V_CC_NE;
    if (!ok && ins != NULL && (ins->op == WF_IR_OP_ICMP || ins->op == WF_IR_OP_FCMP) && !wf_b2v_is_wide_row(c, cond))
    {
        const uint32_t pred = wf_ir_aux_lo(fn->aux[cond].imm_u64);
        const uint8_t w = wf_b2_type_width(wf_b2v_val_ty(c, ins->op0));
        const bool real = ins->op == WF_IR_OP_FCMP;
        for (uint32_t swap = 0u; swap < 2u && !ok; swap += 1u)
        {
            const uint32_t x = swap == 0u ? ins->op0 : ins->op1;
            const uint32_t y = swap == 0u ? ins->op1 : ins->op0;
            const WfOptInst* const xi = x < fn->inst_count ? &fn->insts[x] : NULL;
            int32_t imm = 0;
            if (m->op == (real ? WF_MOP2_UCOMIS_RR : WF_MOP2_CMP_RR))
            {
                WfOptMop want = wf_b2v_want(m->op, w, none, x, y, none);
                want.cc_scale = real && (pred & BUSTER_WF_IR_FCMP_SIGNAL) != 0u ? 1u : 0u;
                ok = wf_b2v_same(c, m, want);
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
                     (zero && xi != NULL && xi->op == WF_IR_OP_AND &&
                      wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_TEST_RR, w, none, xi->op0, xi->op1, none)));
            }
            *cc = real ? wf_b2v_float_cc(pred, swap != 0u) : wf_b2v_int_cc(pred, swap != 0u);
            ok = ok && *cc != BUSTER_WF_B2V_CC_BAD;
        }
    }
    else if (!ok && wf_b2v_is_mask_test(c, cond))
    {
        ok = wf_b2v_tests_mask(c, m, cond, cc);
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
    return wf_b2v_same(c, m, want) && wf_b2v_address(c, m, ins->op0, m->v_src0, m->v_src1);
}

// A store of a register or an immediate, or of the arithmetic row that loads the same address first.
static bool wf_b2v_store_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const WfOptInst* const val = ins->op1 < fn->inst_count ? &fn->insts[ins->op1] : NULL;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfB2vArith f = val != NULL ? wf_b2v_arith[val->op] : (WfB2vArith){ 0 };
    const uint8_t w = wf_b2_type_width(wf_b2v_val_ty(c, ins->op1));
    const bool rip = (m->flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u;
    uint32_t stored = ins->op1;
    bool ok = m->op == WF_MOP2_STORE || m->op == WF_MOP2_STORE_MI;
    if (!ok && val != NULL && f.rmw != WF_MOP2_NOP && m->op == f.rmw && (ins->flags & BUSTER_WF_IR_F_VOLATILE) == 0u)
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
             wf_b2v_address(c, m, ins->op0, m->v_src0, m->v_src1);
    }
    return ok;
}

// Whether the COUNT bytes at rbp + DISP are a frame object of this operation's alone: at a multiple of 16, below the
// allocas and in none of the objects before it. Its last 8 bytes may be written whole. Marks them.
static inline __attribute__((always_inline)) bool wf_b2v_frame_object(const WfB2vCtx* c, int32_t disp, uint32_t count)
{
    const int64_t size = ((int64_t)count + 7) & ~(int64_t)7;
    const int64_t down = -(int64_t)disp;
    bool ok = (disp & 15) == 0 && down >= (int64_t)c->static_bytes + size && down <= (int64_t)c->out->static_alloca_bytes;
    for (int64_t at = down - size; ok && at < down; at += 8)
    {
        const uint64_t unit = (uint64_t)(at - (int64_t)c->static_bytes) / 8u;
        ok = c->frame_units[unit] == 0u;
        c->frame_units[unit] = 1u;
    }
    return ok;
}

// The operation that makes row I's value the address of its frame object at DISP.
static WfOptMop wf_b2v_object_address(uint32_t i, int32_t disp)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    WfOptMop want = wf_b2v_want(WF_MOP2_LEA_FRAME, 8u, i, none, none, none);
    want.flags = BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME;
    want.disp = disp;
    return want;
}

// The copy of COUNT bytes from the address in FROM to the one in TO, or to memory at DISP from what WHERE says. PIECE is as in the row.
static WfOptMop wf_b2v_copy(uint32_t to, uint32_t from, uint32_t count, uint32_t piece, uint8_t flags, uint8_t where, int32_t disp)
{
    WfOptMop want = wf_b2v_want(count <= BUSTER_WF_B2_SMALL_COPY ? WF_MOP2_COPY : WF_MOP2_MEMCPY, 0u, BUSTER_WF_IR_VAL_NONE, to, from,
                                BUSTER_WF_IR_VAL_NONE);
    want.width = want.op == WF_MOP2_COPY ? wf_b2_copy_piece(count, piece) : 0u;
    want.flags = (uint8_t)(BUSTER_WF_VMOP_F_HAS_IMM | flags);
    want.cc_scale = where;
    want.disp = disp;
    want.aux = count;
    return want;
}

// Whether address PTR is a place in the frame: *DISP from rbp.
static bool wf_b2v_frame_address(const WfB2vCtx* c, uint32_t ptr, int32_t* disp)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfB2vSum s = wf_b2v_sum(c, ptr, false, none, none, 0u, 8u);
    const bool frame = s.ok && s.terms == 0u && s.symaddr == none && s.alloca != none && c->alloca_off[s.alloca] != 0u;
    const uint64_t at = frame ? s.constant - c->alloca_off[s.alloca] : 0u;
    *disp = (int32_t)at;
    return frame && at == (uint64_t)(int64_t)*disp;
}

// Recover the source from its IR expression, including a displacement independent of the destination's.
static bool wf_b2v_matches_copy(const WfB2vCtx* c, const WfOptMop* m, WfOptMop want)
{
    bool ok = true;
    if (want.op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(m->cc_scale) != 0u)
    {
        int32_t disp = 0;
        ok = wf_b2v_frame_address(c, want.v_src1, &disp);
        want.flags |= BUSTER_WF_VMOP_F_HAS_MEM;
        want.v_src1 = BUSTER_WF_IR_VAL_NONE;
        want.cc_scale |= (uint8_t)(want.aux << 1);
        want.aux = (uint32_t)disp;
    }
    return ok && wf_b2v_same(c, m, want);
}

// Whether row I of block B may read aggregate V where V was loaded from, not in V's copy: only I reads V, and memory can't change in
// between.
static bool wf_b2v_absorbs_aggregate(const WfB2vCtx* c, uint32_t b, uint32_t i, uint32_t v)
{
    const WfOptFunc* const fn = c->fn;
    return v < fn->inst_count && fn->insts[v].op == WF_IR_OP_AGG_LOAD && !wf_b2v_is_volatile_read(&fn->insts[v]) && c->inst_bb[v] == b && v < i &&
           c->use_cnt[v] == 1u && c->mem_epoch[v] == c->mem_epoch[i];
}

// Whether absorbing AGG_LOAD at SRC into AGG_STORE at DST (COUNT bytes, copy piece width PIECE) preserves snapshot semantics.
// Provenance and bounds assumptions: (1) a single-piece COPY (0/1/2/4/8 B, or 16 B when wf_b2_copy_piece selects 16 B) reads
// all source bytes before writing any destination byte; (2) up to 4 constant-offset PTRADD hops bounded to [-2^30, +2^30]
// cannot overflow int64_t, so equal bases with separation >= COUNT are disjoint, and exact self-copy (sep == 0) is allowed
// only for small COPY (never >BUSTER_WF_B2_SMALL_COPY MEMCPY); (3) distinct roots are disjoint only when each fixed stack
// ALLOCA (op0 == NONE) is proven strictly in-bounds ([off, off + count) inside [0, alloca_size) via constant PTRADD hops),
// paired with either another in-bounds distinct fixed ALLOCA or a bare (0-hop) external root (PARAM predating the callee's
// local frame or static SYMADDR whose single-object access cannot cross into a local ALLOCA). Any dynamic or out-of-bounds
// PTRADD is rejected so the two-copy snapshot is preserved.
#if defined(__clang__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_B2V_PROMO_COLD __attribute__((noinline, cold, preserve_most, minsize, section(".wf_opt_promo")))
#else
#define BUSTER_WF_B2V_PROMO_COLD __attribute__((noinline, cold))
#endif

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_copy_peel_safe(const WfB2vCtx* c, uint32_t dst_ptr, uint32_t src_ptr, uint32_t count,
                                                           uint32_t piece)
{
    bool ok = count == 0u || count == 1u || count == 2u || count == 4u || count == 8u ||
              (count == 16u && wf_b2_copy_piece(count, piece) == 16u);
    if (!ok)
    {
        const WfOptFunc* const fn = c->fn;
        const uint32_t ni = fn->inst_count;
        uint32_t dbase = dst_ptr;
        int64_t doff = 0;
        bool dconst = true;
        uint32_t dhops = 0u;
        for (; dhops < 4u && dbase < ni && fn->insts[dbase].op == WF_IR_OP_PTRADD; dhops += 1u)
        {
            const uint32_t o1 = fn->insts[dbase].op1;
            const bool is_imm = o1 < ni && fn->insts[o1].op == WF_IR_OP_ICONST;
            const int64_t step = is_imm ? (int64_t)fn->aux[o1].imm_u64 : 0;
            if (is_imm && step >= -(INT64_C(1) << 30) && step <= (INT64_C(1) << 30))
            {
                doff += step;
            }
            else
            {
                dconst = false;
            }
            dbase = fn->insts[dbase].op0;
        }
        uint32_t sbase = src_ptr;
        int64_t soff = 0;
        bool sconst = true;
        uint32_t shops = 0u;
        for (; shops < 4u && sbase < ni && fn->insts[sbase].op == WF_IR_OP_PTRADD; shops += 1u)
        {
            const uint32_t o1 = fn->insts[sbase].op1;
            const bool is_imm = o1 < ni && fn->insts[o1].op == WF_IR_OP_ICONST;
            const int64_t step = is_imm ? (int64_t)fn->aux[o1].imm_u64 : 0;
            if (is_imm && step >= -(INT64_C(1) << 30) && step <= (INT64_C(1) << 30))
            {
                soff += step;
            }
            else
            {
                sconst = false;
            }
            sbase = fn->insts[sbase].op0;
        }
        const int64_t diff_i = doff - soff;
        const uint64_t sep = diff_i >= 0 ? (uint64_t)diff_i : (uint64_t)(-diff_i);
        const bool same_disjoint = dbase < ni && dbase == sbase && dconst && sconst &&
                                   ((sep == 0u && count <= BUSTER_WF_B2_SMALL_COPY) || sep >= (uint64_t)count);
        const uint8_t dop = dbase < ni ? fn->insts[dbase].op : (uint8_t)WF_IR_OP_INVALID;
        const uint8_t sop = sbase < ni ? fn->insts[sbase].op : (uint8_t)WF_IR_OP_INVALID;
        const uint32_t dsz = dop == WF_IR_OP_ALLOCA ? wf_ir_aux_lo(fn->aux[dbase].imm_u64) : 0u;
        const uint32_t ssz = sop == WF_IR_OP_ALLOCA ? wf_ir_aux_lo(fn->aux[sbase].imm_u64) : 0u;
        const bool d_in_alloca = dop == WF_IR_OP_ALLOCA && fn->insts[dbase].op0 == BUSTER_WF_IR_VAL_NONE && dconst &&
                                 doff >= 0 && (uint64_t)doff <= (uint64_t)dsz && (uint64_t)count <= (uint64_t)dsz - (uint64_t)doff;
        const bool s_in_alloca = sop == WF_IR_OP_ALLOCA && fn->insts[sbase].op0 == BUSTER_WF_IR_VAL_NONE && sconst &&
                                 soff >= 0 && (uint64_t)soff <= (uint64_t)ssz && (uint64_t)count <= (uint64_t)ssz - (uint64_t)soff;
        const bool d_bare_ext = dhops == 0u && (dop == WF_IR_OP_PARAM || dop == WF_IR_OP_SYMADDR);
        const bool s_bare_ext = shops == 0u && (sop == WF_IR_OP_PARAM || sop == WF_IR_OP_SYMADDR);
        const bool diff_disjoint = dbase != sbase &&
                                   ((d_in_alloca && (s_in_alloca || s_bare_ext)) || (s_in_alloca && d_bare_ext));
        ok = same_disjoint || diff_disjoint;
    }
    return ok;
}

// Whether the registers of class CLS hold no byte behind an aggregate's SIZE.
static bool wf_b2v_regs_fit(uint8_t cls, uint32_t size)
{
    const uint32_t last = wf_ir_abi_part(cls, 1u) != 0u ? 2u : 1u;
    return wf_ir_abi_part(cls, last - 1u) != 0u && last * wf_ir_abi_part_bytes(cls) <= size;
}

// The place in the frame, below rbp, that aggregate V of block B, a parameter or a call's result of SIZE bytes in registers of class
// CLS, may be stored to at once: that of the variable which its only reader stores it in. In between, nothing may use the variable. For
// a parameter, which comes first, no row may name it; for a result, no row may use memory. 0 if there is no such place.
static uint32_t wf_b2v_landing(const WfB2vCtx* c, uint32_t b, uint32_t v, uint8_t cls, uint32_t size)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t end = fn->blocks[b].inst_off + fn->blocks[b].inst_count;
    const bool param = fn->insts[v].op == WF_IR_OP_PARAM;
    const bool make = fn->insts[v].op == WF_IR_OP_AGG_MAKE || fn->insts[v].op == WF_IR_OP_AGG_MAKE2;
    uint32_t to = v + 1u;
    while (to < end && !(fn->insts[to].op == WF_IR_OP_AGG_STORE && fn->insts[to].op1 == v))
    {
        to += 1u;
    }
    int32_t disp = 0;
    bool ok = to < end && c->use_cnt[v] == 1u && (make || wf_b2v_regs_fit(cls, size)) && wf_ir_aux_lo(fn->aux[to].imm_u64) == size &&
              (fn->insts[to].flags & BUSTER_WF_IR_F_VOLATILE) == 0u && wf_b2v_frame_address(c, fn->insts[to].op0, &disp);
    ok = ok && (!param || fn->insts[fn->insts[to].op0].op == WF_IR_OP_ALLOCA);
    for (uint32_t j = param ? 0u : v + 1u; j < to && ok; j += 1u)
    {
        const WfOptInst* const row = &fn->insts[j];
        uint32_t operand = BUSTER_WF_IR_VAL_NONE;
        const bool reads = row->op == WF_IR_OP_LOAD || row->op == WF_IR_OP_AGG_LOAD || row->op == WF_IR_OP_LOAD_ALIGNED_PAGE || row->op == WF_IR_OP_VEC_LOAD || row->op == WF_IR_OP_VEC_GATHER;
        ok = param || !(reads || wf_b2v_is_barrier(row));
        for (uint32_t k = 0u; param && ok && wf_b2v_operand(fn, j, k, &operand); k += 1u)
        {
            ok = operand != fn->insts[to].op0;
        }
    }
    return ok ? (uint32_t)-disp : 0u;
}

// Independent System V return register for part PART of aggregate ABI class CLS, or REG_NONE.
static BUSTER_WF_B2V_PROMO_COLD uint8_t wf_b2v_abi_result_reg(uint8_t cls, uint32_t part)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t first = wf_ir_abi_part(cls, 0u);
    const bool second = part != 0u && (first == kind || (first > 1u && kind > 1u));
    return kind == 0u   ? (uint8_t)BUSTER_WF_B2_REG_NONE
           : kind == 1u ? (uint8_t)(second ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX)
                        : (uint8_t)(BUSTER_WF_B2_XMM_BASE + (second ? 1u : 0u));
}

// Independent check that SSA type TY matches the register class and width of part PART of aggregate ABI class CLS.
static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_abi_part_matches_ty(uint8_t cls, uint32_t part, uint8_t ty)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t rc = wf_b2_type_rclass(ty);
    const uint8_t w = wf_b2_type_width(ty);
    bool ok = false;
    if (kind == 1u)
    {
        ok = rc == WF_B2_RC_GPR && ty != WF_IR_TY_I1 && w >= 1u && w <= 8u;
    }
    else if (kind == 2u)
    {
        ok = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
    }
    else if (kind == 3u)
    {
        ok = wf_ir_type_is_vec(ty) && w == wf_ir_abi_part_bytes(cls);
    }
    return ok;
}

// Independent check of whether aggregate row A (PARAM in bb0, or CALL/CALL_IND in block B) has all live uses
// satisfied by adjacent register-ABI agg.get rows in block B. Writes A's ABI class to *OUT_CLS when true.
static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_agg_unpacked(const WfB2vCtx* c, uint32_t b, uint32_t a, uint8_t* out_cls)
{
    bool ok = false;
    uint8_t cls = WF_IR_ABI_NONE;
    const WfOptFunc* const fn = c->fn;
    const uint32_t ni = fn->inst_count;
    if (a < ni && fn->insts[a].ty == WF_IR_TY_AGG && c->inst_bb[a] == b && c->use_cnt[a] >= 1u && c->use_cnt[a] <= 2u)
    {
        const uint8_t aop = fn->insts[a].op;
        const bool is_param = aop == WF_IR_OP_PARAM && b == 0u;
        const bool is_call = aop == WF_IR_OP_CALL || aop == WF_IR_OP_CALL_IND;
        if (is_param)
        {
            cls = (uint8_t)(fn->aux[a].meta >> BUSTER_WF_IR_ABI_SHIFT);
        }
        else if (is_call)
        {
            const uint32_t desc = fn->aux[a].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
            cls = desc != 0u && desc - 1u < fn->const_pool_count ? (uint8_t)fn->const_pool[desc - 1u].hi : (uint8_t)WF_IR_ABI_NONE;
        }
        if (wf_ir_abi_part(cls, 0u) + wf_ir_abi_part(cls, 1u) != 0u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t b1 = blk->inst_off + blk->inst_count;
            if (is_call)
            {
                uint32_t found = 0u;
                uint32_t seen = 0u;
                bool valid = true;
                for (uint32_t j = a + 1u; j < b1 && found < c->use_cnt[a] && valid; j += 1u)
                {
                    if (!wf_b2v_bit(c->out->live_bits, j))
                    {
                        continue;
                    }
                    const uint32_t off = wf_ir_aux_lo(fn->aux[j].imm_u64);
                    const uint32_t part = off >> 3;
                    if (fn->insts[j].op == WF_IR_OP_AGG_GET && fn->insts[j].op0 == a && (off == 0u || off == 8u) &&
                        ((seen >> part) & 1u) == 0u && wf_b2v_abi_part_matches_ty(cls, part, fn->insts[j].ty))
                    {
                        seen |= UINT32_C(1) << part;
                        found += 1u;
                    }
                    else
                    {
                        valid = false;
                    }
                }
                ok = valid && found == c->use_cnt[a];
            }
            else if (is_param && fn->param_count <= 64u)
            {
                uint8_t p_cnt[64];
                uint8_t p_seen[64];
                memset(p_cnt, 0, fn->param_count);
                memset(p_seen, 0, fn->param_count);
                uint32_t touched = 0u;
                uint32_t matched = 0u;
                bool valid = true;
                for (uint32_t j = blk->inst_off; j < b1 && valid; j += 1u)
                {
                    if (!wf_b2v_bit(c->out->live_bits, j) || fn->insts[j].op == WF_IR_OP_PARAM)
                    {
                        continue;
                    }
                    if (fn->insts[j].op != WF_IR_OP_AGG_GET || fn->insts[j].op0 >= fn->param_count ||
                        fn->insts[fn->insts[j].op0].op != WF_IR_OP_PARAM)
                    {
                        break;
                    }
                    const uint32_t p = fn->insts[j].op0;
                    const uint8_t pcls = (uint8_t)(fn->aux[p].meta >> BUSTER_WF_IR_ABI_SHIFT);
                    const uint32_t off = wf_ir_aux_lo(fn->aux[j].imm_u64);
                    const uint32_t part = off >> 3;
                    if (c->use_cnt[p] >= 1u && c->use_cnt[p] <= 2u &&
                        wf_ir_abi_part(pcls, 0u) + wf_ir_abi_part(pcls, 1u) != 0u && (off == 0u || off == 8u) &&
                        ((p_seen[p] >> part) & 1u) == 0u && wf_b2v_abi_part_matches_ty(pcls, part, fn->insts[j].ty))
                    {
                        if (p_cnt[p] == 0u)
                        {
                            touched += 1u;
                        }
                        p_seen[p] |= (uint8_t)(1u << part);
                        p_cnt[p] += 1u;
                        if (p_cnt[p] == c->use_cnt[p])
                        {
                            matched += 1u;
                        }
                    }
                    else
                    {
                        valid = false;
                    }
                    if (p_cnt[a] == c->use_cnt[a] && matched == touched)
                    {
                        break;
                    }
                }
                ok = valid && p_cnt[a] == c->use_cnt[a] && matched == touched;
            }
        }
    }
    if (ok && out_cls != NULL)
    {
        *out_cls = cls;
    }
    return ok;
}

// Whether AGG_MAKE/AGG_MAKE2 row V in block B matches register ABI class CLS; writes its 1-2 active parts to OUT_V0/OUT_V1.
static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_agg_make_parts(const WfB2vCtx* c, uint32_t b, uint32_t v, uint8_t cls, uint32_t* out_v0,
                                  uint32_t* out_v1)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t v0 = none;
    uint32_t v1 = none;
    bool ok = false;
    if (v < fn->inst_count && c->inst_bb[v] == b)
    {
        const WfOptInst* const ins = &fn->insts[v];
        const uint8_t p0 = wf_ir_abi_part(cls, 0u);
        const uint8_t p1 = wf_ir_abi_part(cls, 1u);
        if (ins->op == WF_IR_OP_AGG_MAKE)
        {
            const uint32_t off0 = wf_ir_aux_hi(fn->aux[v].imm_u64);
            if (off0 == 0u && p0 != 0u && p1 == 0u && wf_b2v_abi_part_matches_ty(cls, 0u, wf_b2v_val_ty(c, ins->op0)))
            {
                v0 = ins->op0;
                ok = true;
            }
            else if (off0 == 8u && p0 == 0u && p1 != 0u && wf_b2v_abi_part_matches_ty(cls, 1u, wf_b2v_val_ty(c, ins->op0)))
            {
                v0 = ins->op0;
                ok = true;
            }
        }
        else if (ins->op == WF_IR_OP_AGG_MAKE2)
        {
            if (p0 != 0u && p1 != 0u && wf_b2v_abi_part_matches_ty(cls, 0u, wf_b2v_val_ty(c, ins->op0)) &&
                wf_b2v_abi_part_matches_ty(cls, 1u, wf_b2v_val_ty(c, ins->op1)))
            {
                v0 = ins->op0;
                v1 = ins->op1;
                ok = true;
            }
            else if (p0 == 0u && p1 != 0u && wf_b2v_abi_part_matches_ty(cls, 1u, wf_b2v_val_ty(c, ins->op1)))
            {
                v0 = ins->op1;
                ok = true;
            }
        }
    }
    if (ok)
    {
        *out_v0 = v0;
        *out_v1 = v1;
    }
    return ok;
}

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_call_agg_make_reg_ok(const WfB2vCtx* c, uint32_t b, uint32_t v, uint8_t cls,
                                                                 uint8_t reg_part, uint32_t mi_p, const WfOptMop* m_at)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t mv0 = none;
    uint32_t mv1 = none;
    bool ok = false;
    if (mi_p < 2u && wf_b2v_agg_make_parts(c, b, v, cls, &mv0, &mv1))
    {
        const uint32_t mv = mi_p == 0u ? mv0 : mv1;
        if (mv != none)
        {
            WfOptMop mw = wf_b2v_want(WF_MOP2_ARG_MOV, wf_b2_type_width(wf_b2v_val_ty(c, mv)), none, mv, none, none);
            mw.cc_scale = reg_part;
            ok = wf_b2v_same(c, m_at, mw);
        }
    }
    return ok;
}

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_call_agg_make_stk_ok(const WfB2vCtx* c, uint32_t v, uint32_t at,
                                                                 uint32_t slot_bytes, const WfOptMop* m,
                                                                 uint32_t stacked, uint32_t* stack_at)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const mins = &fn->insts[v];
    const uint32_t off0 = mins->op == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(fn->aux[v].imm_u64) : 0u;
    const uint8_t w0 = wf_b2_type_width(wf_b2v_val_ty(c, mins->op0));
    WfOptMop mw0 = wf_b2v_want(WF_MOP2_STK_ARG, w0, none, mins->op0, none, none);
    mw0.disp = (int32_t)(at + off0);
    bool ok = off0 + w0 <= slot_bytes && wf_b2v_same(c, &m[*stack_at], mw0);
    *stack_at += 1u;
    if (ok && mins->op == WF_IR_OP_AGG_MAKE2)
    {
        const uint8_t w1 = wf_b2_type_width(wf_b2v_val_ty(c, mins->op1));
        WfOptMop mw1 = wf_b2v_want(WF_MOP2_STK_ARG, w1, none, mins->op1, none, none);
        mw1.disp = (int32_t)(at + 8u);
        ok = *stack_at < stacked && w0 <= 8u && 8u + w1 <= slot_bytes && wf_b2v_same(c, &m[*stack_at], mw1);
        *stack_at += 1u;
    }
    return ok;
}

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_agg_make_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t op = ins->op;
    const uint64_t imm = fn->aux[i].imm_u64;
    const uint32_t sz = wf_ir_aux_lo(imm);
    const uint32_t off0 = op == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(imm) : 0u;
    const uint8_t w0 = wf_b2_type_width(wf_b2v_val_ty(c, ins->op0));
    const uint8_t w1 = op == WF_IR_OP_AGG_MAKE2 ? wf_b2_type_width(wf_b2v_val_ty(c, ins->op1)) : 0u;
    const uint32_t need = off0 + w0 > sz ? off0 + w0 : sz;
    const uint32_t full_n = op == WF_IR_OP_AGG_MAKE2 ? 3u : 2u;
    const bool make_fits = op == WF_IR_OP_AGG_MAKE ? (off0 == 0u && w0 == sz) : (w0 == 8u && 8u + w1 == sz);
    const bool lands = make_fits && n + 1u == full_n;
    int32_t object = 0;
    bool ok = false;
    if (lands)
    {
        c->alloca_off[i] = wf_b2v_landing(c, b, i, 0u, sz);
        object = -(int32_t)c->alloca_off[i];
        ok = c->alloca_off[i] != 0u;
    }
    else if (n == full_n)
    {
        object = m[n - 1u].disp;
        ok = wf_b2v_same(c, &m[n - 1u], wf_b2v_object_address(i, object)) &&
             wf_b2v_frame_object(c, object, need > 16u ? need : 16u);
    }
    if (ok)
    {
        WfOptMop st0 = wf_b2v_want(WF_MOP2_STORE, w0, none, none, none, ins->op0);
        st0.flags = BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME;
        st0.disp = object + (int32_t)off0;
        ok = wf_b2v_same(c, &m[0], st0);
    }
    if (ok && op == WF_IR_OP_AGG_MAKE2)
    {
        WfOptMop st1 = wf_b2v_want(WF_MOP2_STORE, w1, none, none, none, ins->op1);
        st1.flags = BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME;
        st1.disp = object + 8;
        ok = wf_b2v_same(c, &m[1], st1);
    }
    return ok;
}

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_agg_get_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t w = wf_b2_type_width(ins->ty);
    const uint32_t a = ins->op0;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    uint8_t ucls = WF_IR_ABI_NONE;
    bool ok = false;
    if (wf_b2v_agg_unpacked(c, b, a, &ucls))
    {
        const uint32_t part = off >> 3;
        WfOptMop want = fn->insts[a].op == WF_IR_OP_PARAM ? wf_b2v_want(WF_MOP2_PARAM_IN, w, i, none, none, none)
                                                          : wf_b2v_want(WF_MOP2_RESULT, w, i, none, none, none);
        want.cc_scale = fn->insts[a].op == WF_IR_OP_PARAM ? (uint8_t)(1u + part) : wf_b2v_abi_result_reg(ucls, part);
        want.aux = fn->insts[a].op == WF_IR_OP_PARAM ? wf_ir_aux_lo(fn->aux[a].imm_u64) : 0u;
        ok = wf_b2v_same(c, m, want);
    }
    else
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_LOAD, w, i, a, none, none);
        want.flags = BUSTER_WF_VMOP_F_HAS_MEM;
        want.disp = (int32_t)off;
        ok = wf_b2v_same(c, m, want);
    }
    return ok;
}

static BUSTER_WF_B2V_PROMO_COLD bool wf_b2v_ret_agg_make_ok(const WfB2vCtx* c, uint32_t b, uint32_t i, uint8_t cls,
                                                            const WfOptMop* m)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = false;
    if (ins->op0 < fn->inst_count && wf_b2v_val_ty(c, ins->op0) == WF_IR_TY_AGG && !wf_ir_abi_in_memory(cls) &&
        cls != WF_IR_ABI_EMPTY && cls != WF_IR_ABI_X87)
    {
        uint32_t mv0 = none;
        uint32_t mv1 = none;
        if (wf_b2v_agg_make_parts(c, b, ins->op0, cls, &mv0, &mv1))
        {
            WfOptMop want = wf_b2v_want(WF_MOP2_RET, wf_b2_type_width(wf_b2v_val_ty(c, mv0)), none, mv0, mv1, none);
            want.flags = BUSTER_WF_VMOP_F_HAS_IMM;
            want.disp = (int32_t)cls;
            want.aux = fn->ret_agg_size;
            ok = wf_b2v_same(c, m, want);
        }
    }
    return ok;
}

// Check the stack and register arguments, the call, then any result copy and its address. An over-aligned hidden
// result takes its frame offset from the first register argument and its rounded address from the call itself.
static bool wf_b2v_call_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t meta = fn->aux[i].meta;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t args = wf_ir_aux_hi(fn->aux[i].imm_u64);
    const bool indirect = ins->op == WF_IR_OP_CALL_IND;
    const uint32_t described = meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    const bool agg_result = ins->ty == WF_IR_TY_AGG;
    uint32_t next = described - 1u;
    bool ok = !agg_result || (described != 0u && next < fn->const_pool_count);
    const WfOptConst128 result = agg_result && ok ? fn->const_pool[next] : (WfOptConst128){ 0 };
    const uint8_t result_cls = (uint8_t)result.hi;
    const bool in_memory = wf_ir_abi_in_memory(result_cls);
    const uint32_t result_align = agg_result && in_memory ? wf_ir_abi_align(result_cls) : 0;
    const bool aligned_hidden = result_align > 16;
    const uint32_t result_slack = aligned_hidden ? result_align - 16 : 0;
    const uint32_t result_bytes = (uint32_t)result.lo <= BUSTER_WF_B2_FRAME_MOST - result_slack
                                      ? (uint32_t)result.lo + result_slack
                                      : BUSTER_WF_B2_FRAME_MOST;
    WfB2vAbi abi = { 0 };
    uint32_t nth_narrow = 0u;
    uint32_t stacked = 0u;
    uint32_t in_regs = agg_result && in_memory ? 1u : 0u;
    next += agg_result ? 1u : 0u;
    // The stack arguments come first, so where the register arguments start is known once all have a place.
    WfB2vAbi count_abi = { .gprs = in_regs };
    uint32_t count_next = next;
    for (uint32_t k = 0u; k < args && ok; k += 1u)
    {
        const uint32_t v = fn->call_args[off + k];
        const uint8_t ty = wf_b2v_val_ty(c, v);
        const bool agg = ty == WF_IR_TY_AGG;
        ok = !agg || (described != 0u && count_next < fn->const_pool_count);
        const WfOptConst128 d = agg && ok ? fn->const_pool[count_next] : (WfOptConst128){ 0 };
        uint8_t reg[2];
        uint32_t at = 0u;
        const uint8_t cls = agg ? (uint8_t)d.hi : wf_b2v_scalar_class(ty);
        const bool empty = cls == WF_IR_ABI_EMPTY || (agg && d.lo == 0u);
        if (!empty)
        {
            const bool placed = wf_b2v_abi_place(&count_abi, cls, agg ? (uint32_t)d.lo : 8u, false, reg, &at);
            if (!placed)
            {
                const bool make2_stk = agg && cls != WF_IR_ABI_X87 && v < fn->inst_count &&
                                       fn->insts[v].op == WF_IR_OP_AGG_MAKE2 && c->inst_bb[v] == b &&
                                       stacked < n && m[stacked].op == WF_MOP2_STK_ARG;
                stacked += make2_stk ? 2u : 1u;
            }
        }
        count_next += agg ? 1u : 0u;
    }
    uint32_t stack_at = 0u;
    uint32_t reg_at = stacked;
    const int32_t object = aligned_hidden ? (reg_at < n ? m[reg_at].disp : 0) : m[n - 1].disp;
    if (ok && in_regs != 0u)
    {
        // The address of the caller's object is the first argument.
        WfOptMop want = wf_b2v_want(WF_MOP2_ARG_MOV, 8u, none, none, none, none);
        want.cc_scale = BUSTER_WF_B2_GPR_RDI;
        want.flags = BUSTER_WF_VMOP_F_MEM_FRAME;
        want.disp = object;
        want.aux = aligned_hidden ? result_align : 0;
        ok = reg_at < n && wf_b2v_same(c, &m[reg_at], want);
        reg_at += 1u;
        abi.gprs = 1u;
    }
    for (uint32_t k = 0u; k < args && ok; k += 1u)
    {
        const uint32_t v = fn->call_args[off + k];
        const uint8_t ty = wf_b2v_val_ty(c, v);
        const bool agg = ty == WF_IR_TY_AGG;
        const WfOptConst128 d = agg ? fn->const_pool[next] : (WfOptConst128){ 0 };
        const uint8_t cls = agg ? (uint8_t)d.hi : wf_b2v_scalar_class(ty);
        const uint8_t w = wf_b2_type_width(ty);
        const uint32_t size = agg ? (uint32_t)d.lo : w;
        const uint32_t align = ty == WF_IR_TY_I128 ? 16u : wf_ir_abi_align(cls);
        const bool narrow = ty == WF_IR_TY_I1 || ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16;
        const bool with_sign = narrow && nth_narrow < 6u && ((meta >> (BUSTER_WF_IR_CALL_SIGNED_SHIFT + nth_narrow)) & 1u) != 0u;
        uint8_t reg[2] = { BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE };
        uint32_t at = 0u;
        nth_narrow += narrow ? 1u : 0u;
        next += agg ? 1u : 0u;
        if (cls == WF_IR_ABI_EMPTY || size == 0u)
        {
            // Takes no room.
        }
        else if (wf_b2v_abi_place(&abi, cls, size, align, reg, &at))
        {
            const bool half = ty == WF_IR_TY_I128;
            uint32_t mi_p = 0u;
            for (uint32_t part = 0u; part < 2u && ok; part += 1u)
            {
                if (reg[part] != BUSTER_WF_B2_REG_NONE)
                {
                    WfOptMop want = wf_b2v_want(WF_MOP2_ARG_MOV, agg ? wf_ir_abi_part_bytes(cls) : half ? 8u : w, none, v, none, none);
                    want.cc_scale = (uint8_t)(reg[part] | (with_sign ? BUSTER_WF_B2_ARG_SIGNED : 0u));
                    want.flags = agg ? BUSTER_WF_VMOP_F_HAS_MEM : 0u;
                    want.disp = agg || half ? (int32_t)(8u * part) : 0;
                    want.aux = agg ? BUSTER_WF_B2_ARG_AT : half ? BUSTER_WF_B2_ARG_HALF : 0u;
                    ok = reg_at < n && wf_b2v_same(c, &m[reg_at], want);
                    if (!ok && reg_at < n && agg)
                    {
                        ok = wf_b2v_call_agg_make_reg_ok(c, b, v, cls, reg[part], mi_p, &m[reg_at]);
                    }
                    if (!ok && reg_at < n && agg && want.width <= 16u && wf_b2v_regs_fit(cls, size) && wf_b2v_absorbs_aggregate(c, b, i, v))
                    {
                        // From where the aggregate was loaded: a place in the frame, or the address in a register.
                        const uint32_t from = fn->insts[v].op0;
                        int32_t disp = 0;
                        const bool frame = (m[reg_at].flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u;
                        const bool found = frame ? wf_b2v_frame_address(c, from, &disp) : from >= fn->inst_count || !wf_b2v_is_remat(fn, from);
                        want.v_src0 = frame ? none : from;
                        want.flags |= frame ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u;
                        want.disp += disp;
                        want.aux = frame ? 0u : BUSTER_WF_B2_ARG_AT;
                        ok = found && wf_b2v_same(c, &m[reg_at], want);
                    }
                    mi_p += 1u;
                    reg_at += 1u;
                }
            }
        }
        else
        {
            const uint32_t slot_bytes = (size + 7u) & ~7u;
            const bool is_make = agg && cls != WF_IR_ABI_X87 && v < fn->inst_count && c->inst_bb[v] == b &&
                                 (fn->insts[v].op == WF_IR_OP_AGG_MAKE || fn->insts[v].op == WF_IR_OP_AGG_MAKE2);
            if (is_make && stack_at < stacked && m[stack_at].op == WF_MOP2_STK_ARG)
            {
                ok = wf_b2v_call_agg_make_stk_ok(c, v, at, slot_bytes, m, stacked, &stack_at);
            }
            else
            {
                WfOptMop want = wf_b2v_want(WF_MOP2_STK_ARG, w, none, v, none, none);
                want.disp = (int32_t)at;
                want = agg ? wf_b2v_copy(none, v, size, wf_ir_abi_align(wf_ir_abi_base(cls)), 0u, BUSTER_WF_B2_OUTGOING, (int32_t)at) : want;
                ok = stack_at < stacked && wf_b2v_same(c, &m[stack_at], want);
                if (!ok && stack_at < stacked && agg && wf_b2v_absorbs_aggregate(c, b, i, v))
                {
                    want.v_src1 = fn->insts[v].op0;
                    ok = wf_b2v_matches_copy(c, &m[stack_at], want);
                }
                stack_at += 1u;
            }
        }
    }
    const bool copied = agg_result && !in_memory && result_cls != WF_IR_ABI_EMPTY;
    const bool unpacked = copied && n == reg_at + 1u && wf_b2v_agg_unpacked(c, b, i, NULL);
    const bool lands = copied && !unpacked && m[n - 1u].op == WF_MOP2_RESULT;
    ok = ok && stack_at == stacked &&
         n == reg_at + 1 + (copied && !unpacked ? 1 : 0) + (agg_result && !lands && !unpacked && !aligned_hidden ? 1 : 0);
    if (ok)
    {
        const uint32_t dst = ins->ty != WF_IR_TY_VOID && (!agg_result || aligned_hidden) ? i : none;
        WfOptMop want = wf_b2v_want(indirect ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL,
                                    agg_result && !aligned_hidden ? 0 : wf_b2_type_width(ins->ty), dst,
                                    indirect ? ins->op0 : none, none, none);
        // al says how many vector registers a callee that may be variadic has to save.
        want.cc_scale = (uint8_t)(((meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u ? 1u + abi.xmms : 0u) |
                                  (ins->ty == WF_IR_TY_F80 ? BUSTER_WF_B2_RESULT_X87 : ins->ty == WF_IR_TY_I128 ? BUSTER_WF_B2_RESULT_PAIR : 0u));
        want.aux = fn->aux[i].alias_id;
        ok = wf_b2v_same(c, &m[reg_at], want);
    }
    if (ok && copied && !unpacked)
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_RESULT, 0u, none, none, none, none);
        want.cc_scale = result_cls;
        want.flags = BUSTER_WF_VMOP_F_MEM_FRAME;
        want.disp = object;
        want.aux = (uint32_t)result.lo;
        ok = wf_b2v_same(c, &m[reg_at + 1u], want);
    }
    if (ok && lands)
    {
        c->alloca_off[i] = wf_b2v_landing(c, b, i, result_cls, (uint32_t)result.lo);
        ok = c->alloca_off[i] != 0u && object == -(int32_t)c->alloca_off[i];
    }
    else if (ok && aligned_hidden)
    {
        ok = wf_b2v_frame_object(c, object, result_bytes);
    }
    else if (ok && agg_result && !unpacked)
    {
        ok = wf_b2v_same(c, &m[n - 1u], wf_b2v_object_address(i, object)) && wf_b2v_frame_object(c, object, (uint32_t)result.lo);
    }
    return ok;
}

// The N operations of a system call's row: its number and arguments in order, in the registers that the kernel reads them from (Linux,
// syscall(2)), and the instruction, which has its result in rax.
static bool wf_b2v_syscall_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m, uint32_t n)
{
    static const uint8_t regs[7] = { BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
                                     BUSTER_WF_B2_GPR_R10, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9 };
    const WfOptFunc* const fn = c->fn;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t args = wf_ir_aux_hi(fn->aux[i].imm_u64);
    bool ok = args <= 7u && n == args + 1u;
    for (uint32_t k = 0u; k < args && ok; k += 1u)
    {
        const uint32_t v = fn->call_args[off + k];
        WfOptMop want = wf_b2v_want(WF_MOP2_ARG_MOV, 8u, none, v, none, none);
        want.cc_scale = regs[k];
        ok = wf_b2v_val_ty(c, v) == WF_IR_TY_I64 && wf_b2v_same(c, &m[k], want);
    }
    if (ok)
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_CALL_REL, 8u, i, none, none, none);
        want.cc_scale = BUSTER_WF_B2_CALL_KERNEL;
        ok = wf_b2v_same(c, &m[args], want);
    }
    return ok;
}

// A copy or a fill of memory. An aggregate's value is the address of a copy in the frame; a load that only a store reads,
// with no write to memory between the two, may copy straight to where the store does. A store may have its place in the frame.
static bool wf_b2v_memory_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptInst* const ins = &fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = false;
    if (ins->op == WF_IR_OP_AGG_LOAD)
    {
        const uint32_t count = wf_ir_aux_lo(fn->aux[i].imm_u64);
        const int32_t object = m[n - 1u].disp;
        ok = n == (count != 0u ? 2u : 1u) && wf_b2v_same(c, &m[n - 1u], wf_b2v_object_address(i, object)) &&
             (count == 0u || wf_b2v_matches_copy(c, m, wf_b2v_copy(none, ins->op0, count, wf_ir_aux_hi(fn->aux[i].imm_u64), BUSTER_WF_VMOP_F_MEM_FRAME, 0u, object))) &&
             wf_b2v_frame_object(c, object, count);
    }
    else if (ins->op == WF_IR_OP_AGG_STORE)
    {
        const uint32_t count = wf_ir_aux_lo(fn->aux[i].imm_u64);
        const uint32_t load = ins->op1;
        const uint8_t frame = m->flags & BUSTER_WF_VMOP_F_MEM_FRAME;
        const uint32_t to = frame != 0u ? none : ins->op0;
        int32_t disp = 0;
        const uint32_t piece = wf_ir_aux_hi(fn->aux[i].imm_u64);
        ok = n == 1u && (frame == 0u || wf_b2v_frame_address(c, ins->op0, &disp));
        if (ok && !wf_b2v_matches_copy(c, m, wf_b2v_copy(to, load, count, piece, frame, 0u, disp)))
        {
            const bool absorbs = wf_b2v_absorbs_aggregate(c, b, i, load);
            const uint32_t either = absorbs && wf_ir_aux_hi(fn->aux[load].imm_u64) > piece ? wf_ir_aux_hi(fn->aux[load].imm_u64) : piece;
            ok = absorbs && wf_b2v_copy_peel_safe(c, ins->op0, fn->insts[load].op0, count, either) &&
                 wf_b2v_matches_copy(c, m, wf_b2v_copy(to, fn->insts[load].op0, count, either, frame, 0u, disp));
        }
    }
    else
    {
        const bool set = ins->op == WF_IR_OP_MEMSET;
        const bool sized = ins->op2 < fn->inst_count && fn->insts[ins->op2].op == WF_IR_OP_ICONST &&
                           fn->aux[ins->op2].imm_u64 <= (uint64_t)INT32_MAX;
        const uint32_t count = sized ? (uint32_t)fn->aux[ins->op2].imm_u64 : 0u;
        const bool small = sized && count <= BUSTER_WF_B2_SMALL_COPY;
        const uint8_t mop = set ? WF_MOP2_MEMSET : ins->op == WF_IR_OP_MEMMOVE ? WF_MOP2_MEMMOVE : WF_MOP2_MEMCPY;
        WfOptMop want = wf_b2v_want(mop, 0u, none, ins->op0, ins->op1, sized ? none : ins->op2);
        if (ins->op == WF_IR_OP_MEMCPY && small)
        {
            want.op = WF_MOP2_COPY;
            want.width = wf_b2_copy_piece(count, wf_ir_aux_hi(fn->aux[i].imm_u64));
        }
        else if (set && small && ins->op1 < fn->inst_count && fn->insts[ins->op1].op == WF_IR_OP_ICONST)
        {
            want.op = WF_MOP2_FILL;
            want.v_src1 = none;
            want.disp = (int32_t)(fn->aux[ins->op1].imm_u64 & 0xFFu);
        }
        want.flags = sized ? BUSTER_WF_VMOP_F_HAS_IMM : 0u;
        want.aux = count;
        const bool frame = (m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u;
        int32_t disp = 0;
        ok = n == 1u && (!frame || ((want.op == WF_MOP2_COPY || want.op == WF_MOP2_FILL) && wf_b2v_frame_address(c, ins->op0, &disp)));
        if (frame)
        {
            want.flags |= BUSTER_WF_VMOP_F_MEM_FRAME;
            if (want.op == WF_MOP2_FILL)
            {
                want.flags |= BUSTER_WF_VMOP_F_HAS_MEM;
                want.cc_scale = (uint8_t)want.disp;
            }
            want.disp = disp;
            want.v_src0 = none;
        }
        ok = ok && wf_b2v_matches_copy(c, m, want);
    }
    return ok;
}

// A parameter: into a register, or for an aggregate that may come in registers the copy it is put together in, and then
// the address of that, or its place in a variable.
static bool wf_b2v_param_row(const WfB2vCtx* c, uint32_t b, uint32_t i, const WfOptMop* m, uint32_t n)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t cls = (uint8_t)(c->fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT);
    const bool copied = ins->ty == WF_IR_TY_AGG && (wf_ir_abi_part(cls, 0u) != 0u || wf_ir_abi_part(cls, 1u) != 0u);
    const bool lands = copied && n == 1u;
    const int32_t object = copied ? m[n - 1u].disp : 0;
    if (lands)
    {
        c->alloca_off[i] = wf_b2v_landing(c, b, i, cls, wf_ir_aux_hi(c->fn->aux[i].imm_u64));
    }
    WfOptMop want = wf_b2v_want(WF_MOP2_PARAM_IN, wf_b2_type_width(ins->ty), copied ? none : i, none, none, none);
    want.aux = wf_ir_aux_lo(c->fn->aux[i].imm_u64);
    want.flags = copied ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u;
    want.disp = object;
    const bool placed = lands ? c->alloca_off[i] != 0u && object == -(int32_t)c->alloca_off[i]
                              : !copied || (n == 2u && wf_b2v_same(c, &m[1], wf_b2v_object_address(i, object)) && wf_b2v_frame_object(c, object, wf_ir_abi_copy_bytes(cls)));
    return n <= 2u && (copied || n == 1u) && wf_b2v_same(c, m, want) && (ins->ty != WF_IR_TY_AGG || cls != WF_IR_ABI_NONE) && placed;
}

// A return: a scalar, with its width and sign, or an aggregate, whose address the operation has, by its class. SOURCE says that it has
// the address that the aggregate was loaded from.
static WfOptMop wf_b2v_return(const WfB2vCtx* c, uint32_t i, bool source)
{
    const WfOptFunc* const fn = c->fn;
    const uint32_t v = fn->insts[i].op0;
    const uint32_t meta = fn->aux[i].meta;
    WfOptMop want = wf_b2v_want(WF_MOP2_RET, 0u, BUSTER_WF_IR_VAL_NONE, v, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE);
    if (v < fn->inst_count + fn->home_count)
    {
        const uint8_t ty = wf_b2v_val_ty(c, v);
        const bool agg = ty == WF_IR_TY_AGG;
        const bool wide = ty == WF_IR_TY_F80 || ty == WF_IR_TY_I128 || ty == WF_IR_TY_V128;
        want.width = wf_b2_type_width(ty);
        want.cc_scale = ty == WF_IR_TY_F80                                        ? BUSTER_WF_B2_RESULT_X87
                        : ty == WF_IR_TY_I128                                     ? BUSTER_WF_B2_RESULT_PAIR
                        : !agg && want.width < 16u && (meta & BUSTER_WF_IR_RET_SIGNED) != 0u ? BUSTER_WF_B2_ARG_SIGNED
                                                                                  : 0u;
        want.v_src0 = (agg || wide) && v < fn->inst_count && fn->insts[v].op == WF_IR_OP_UNDEF ? BUSTER_WF_IR_VAL_NONE : source ? fn->insts[v].op0 : v;
        want.disp = agg ? (int32_t)(meta >> BUSTER_WF_IR_ABI_SHIFT) : 0;
        want.aux = agg ? fn->ret_agg_size : 0u;
    }
    return want;
}

// The next variable argument: its class, 0 for a plain one, and for an aggregate the copy its registers may go to.
static bool wf_b2v_va_arg_row(const WfB2vCtx* c, uint32_t i, const WfOptMop* m)
{
    const WfOptInst* const ins = &c->fn->insts[i];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const bool agg = ins->ty == WF_IR_TY_AGG;
    const uint8_t cls = agg ? (uint8_t)(c->fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT) : wf_b2v_scalar_class(ins->ty);
    WfOptMop want = wf_b2v_want(WF_MOP2_VA_ARG, wf_b2_type_width(ins->ty), i, ins->op0, none, none);
    want.cc_scale = cls == WF_IR_ABI_INT && !agg ? 0u : cls == WF_IR_ABI_SSE && !agg ? 0u : cls;
    want.flags = agg ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u;
    want.disp = agg ? m->disp : 0;
    want.aux = wf_ir_aux_lo(c->fn->aux[i].imm_u64);
    return wf_b2v_same(c, m, want) && (!agg || (cls != WF_IR_ABI_NONE && wf_b2v_frame_object(c, m->disp, 16u)));
}

// Whether V is a constant vector shift count (fconst or vec.un from.int of iconst), returning its low 64 bits.
static bool wf_b2v_vec_shift_const(const WfB2vCtx* c, uint32_t v, uint64_t* cnt)
{
    const WfOptFunc* const fn = c->fn;
    bool ok = false;
    uint64_t val = 0u;
    if (v < fn->inst_count)
    {
        const WfOptInst* const ins = &fn->insts[v];
        if (ins->op == WF_IR_OP_FCONST)
        {
            const uint32_t idx = wf_ir_aux_lo(fn->aux[v].imm_u64);
            if (idx < fn->const_pool_count)
            {
                val = fn->const_pool[idx].lo;
                ok = true;
            }
        }
        else if (ins->op == WF_IR_OP_VEC_UN && wf_ir_vec_what(wf_ir_aux_lo(fn->aux[v].imm_u64)) == WF_VEC_FROM_INT)
        {
            const uint32_t k = ins->op0;
            if (k < fn->inst_count && fn->insts[k].op == WF_IR_OP_ICONST)
            {
                val = fn->insts[k].ty == WF_IR_TY_I32 ? (uint32_t)fn->aux[k].imm_u64 : fn->aux[k].imm_u64;
                ok = true;
            }
        }
    }
    *cnt = val;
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
    // An update has its old value for a result only where a row reads it.
    const bool result = ins->ty != WF_IR_TY_VOID && (ins->op != WF_IR_OP_ATOMIC_RMW || c->use_cnt[i] != 0u);
    WfOptMop want = wf_b2v_want(f.mop, wf_b2_type_width(ins->ty), result ? i : none, s0, s1, s2);
    want.width = ins->op == WF_IR_OP_ATOMIC_STORE ? wf_b2_type_width(wf_b2v_val_ty(c, ins->op1)) : want.width; // it has no result
    want.aux = f.takes_aux != 0u ? wf_ir_aux_lo(c->fn->aux[i].imm_u64) : 0u;
    const uint8_t from = f.operands > 0u ? wf_b2v_val_ty(c, ins->op0) : (uint8_t)WF_IR_TY_VOID;
    const uint32_t vec = ins->op >= WF_IR_OP_VEC_UN && ins->op <= WF_IR_OP_VEC_TER ? wf_ir_vec_what(want.aux) : (uint32_t)WF_VEC_COUNT;
    const bool by_mask = ins->op == WF_IR_OP_VEC_BIN && wf_ir_type_is_mask(wf_b2v_val_ty(c, ins->op1)); // mask logic, compress and expand
    want.cc_scale = f.takes_from != 0 || by_mask || vec == WF_VEC_JOIN            ? wf_b2_type_width(from)
                    : ins->op == WF_IR_OP_SMULH || ins->op == WF_IR_OP_UMULH ? BUSTER_WF_B2_HIGH_PRODUCT
                                                                                 : 0;
    // A result that is written over an operand: vfmadd213 over a, or b in its place, 231 over c; vpermt2 over the first table, vpermi2 over the index.
    const uint32_t first = wf_ir_vec_imm(m->aux);
    const bool fused = vec >= WF_VEC_MADDF32 && vec <= WF_VEC_NMSUBF64;
    if ((fused || (vec >= WF_VEC_PERM2B && vec <= WF_VEC_PERM2Q)) && (first == 1u || (first == 2u && fused)))
    {
        want.aux = wf_ir_vec_pack(vec, first);
        want.v_src0 = first == 1u ? ins->op1 : ins->op2;
        want.v_src1 = ins->op0;
        want.v_src2 = first == 1u ? ins->op2 : ins->op1;
    }
    if (ins->op == WF_IR_OP_VEC_CMP && wf_b2v_val(c, m->v_src2) == none && wf_b2v_every_lane(c, s2, wf_b2_type_width(from) / wf_ir_vec_lanes[wf_ir_vec_what(want.aux)]))
    {
        want.v_src2 = none;
    }
    if (ins->op == WF_IR_OP_VEC_BIN && want.width == 16u && vec < WF_VEC_COUNT &&
        wf_ir_vec_shapes[vec] == WF_VEC_SHAPE_SHIFT && (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u)
    {
        uint64_t cnt = 0u;
        if (wf_b2v_vec_shift_const(c, s1, &cnt))
        {
            want.v_src1 = none;
            want.flags |= BUSTER_WF_VMOP_F_HAS_IMM;
            want.aux = wf_ir_vec_pack(vec, cnt > 255u ? 255u : (uint32_t)cnt);
        }
    }
    const bool exchanges = wf_ir_store_exchanges(ins->op, ins->flags);
    want.op = exchanges ? WF_MOP2_ATOMIC_RMW : want.op;
    want.aux = exchanges ? (uint32_t)WF_IR_RMW_XCHG : want.aux;
    want.op = ins->op == WF_IR_OP_X86_SYS && wf_ir_vec_what(want.aux) > WF_X86_LAST_FIXED ? WF_MOP2_X86 : want.op;
    want.op = ins->op == WF_IR_OP_BITCAST && ins->ty == wf_b2v_val_ty(c, ins->op0) ? WF_MOP2_MOV_RR : want.op;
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
    bool ok = false;
    if (op == WF_IR_OP_SYSCALL)
    {
        ok = wf_b2v_syscall_row(c, i, m, n);
    }
    else if (wf_b2v_is_call(op))
    {
        ok = wf_b2v_call_row(c, b, i, m, n);
    }
    else if (op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_AGG_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE ||
             op == WF_IR_OP_MEMSET)
    {
        ok = wf_b2v_memory_row(c, b, i, m, n);
    }
    else if (op == WF_IR_OP_PARAM)
    {
        ok = wf_b2v_param_row(c, b, i, m, n);
    }
    else if (op == WF_IR_OP_AGG_MAKE || op == WF_IR_OP_AGG_MAKE2)
    {
        ok = wf_b2v_agg_make_row(c, b, i, m, n);
    }
    else if (wf_b2v_is_wide_row(c, i))
    {
        const bool compares = op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP;
        const bool two = wf_ir_op_operand_count_tbl[op] > 1u;
        WfOptMop want = wf_b2v_want(WF_MOP2_WIDE, w, i, ins->op0, two ? ins->op1 : none, op == WF_IR_OP_FMA ? ins->op2 : none);
        want.aux = wf_b2_wide_pack(op, compares ? (uint8_t)wf_ir_aux_lo(imm) : 0u, wf_b2v_val_ty(c, ins->op0), ins->ty);
        ok = n == 1u && wf_b2v_same(c, m, want);
    }
    else if (op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP || op == WF_IR_OP_SELECT || op == WF_IR_OP_COND_BR || wf_b2v_is_mask_test(c, i))
    {
        // The flags, then the operation that reads them, with nothing between.
        const bool compares = op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP || op == WF_IR_OP_VEC_BIN;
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
    else if (op == WF_IR_OP_VEC_LOAD || op == WF_IR_OP_VEC_STORE || op == WF_IR_OP_VEC_GATHER || op == WF_IR_OP_VEC_SCATTER)
    {
        ok = wf_b2v_vec_access_row(c, i, m, n);
    }
    else if (n != 1u)
    {
        ok = false;
    }
    else if (op == WF_IR_OP_VEC_MASK)
    {
        ok = wf_b2v_is_mask_in(c, m, ins->op0);
    }
    else if (op == WF_IR_OP_AGG_GET)
    {
        ok = wf_b2v_agg_get_row(c, b, i, m);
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
        int32_t disp = 0;
        ok = m->op == WF_MOP2_LEA_FRAME ? wf_b2v_frame_address(c, i, &disp) && wf_b2v_same(c, m, wf_b2v_object_address(i, disp))
                                        : wf_b2v_is_lea(c, i, m, w);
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
        // The instruction has the count's low bits. C leaves a larger one undefined, but it may stand in code that doesn't run.
        const uint32_t count = ins->op1;
        ok = count < fn->inst_count && fn->insts[count].op == WF_IR_OP_ICONST &&
             wf_b2v_is_reg_imm(c, m, mop, w, i, ins->op0, (int32_t)(fn->aux[count].imm_u64 & 63u));
    }
    else if (op == WF_IR_OP_TRUNC && (ins->ty == WF_IR_TY_I8 || ins->ty == WF_IR_TY_I16) &&
             (m->op == WF_MOP2_SHLX || m->op == WF_MOP2_SHRX))
    {
        ok = wf_b2v_is_rotate(c, b, i, m, w, true);
    }
    else if (wf_b2v_extend[op][0] != WF_MOP2_NOP)
    {
        const uint8_t from = wf_b2_type_width(wf_b2v_val_ty(c, ins->op0));
        WfOptMop want = wf_b2v_want(wf_b2v_extend[op][0], w, i, ins->op0, none, none);
        want.cc_scale = wf_b2_pack_cc_scale(from, 0u, false);
        ok = wf_b2v_same(c, m, want);
        if (!ok && wf_b2v_absorbs_load(c, b, i, ins->op0))
        {
            want = wf_b2v_want(wf_b2v_extend[op][1], w, i, wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), none);
            want.cc_scale = wf_b2_pack_cc_scale(from, wf_b2_unpack_scale(m->cc_scale), false);
            want.flags = wf_b2v_mem_flags(m);
            want.disp = m->disp;
            want.aux = (m->flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u ? m->aux : ins->op0;
            ok = wf_b2v_same(c, m, want) && wf_b2v_address(c, m, fn->insts[ins->op0].op0, m->v_src0, m->v_src1);
        }
    }
    else if (op == WF_IR_OP_RET)
    {
        const bool described = ins->op0 >= fn->inst_count + fn->home_count || wf_b2v_val_ty(c, ins->op0) != WF_IR_TY_AGG ||
                               (c->fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT) != WF_IR_ABI_NONE;
        const uint8_t cls = (uint8_t)(fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT);
        const bool source = described && (wf_ir_abi_in_memory(cls) || wf_b2v_regs_fit(cls, fn->ret_agg_size)) && wf_b2v_absorbs_aggregate(c, b, i, ins->op0);
        ok = described && (wf_b2v_same(c, m, wf_b2v_return(c, i, false)) || (source && wf_b2v_same(c, m, wf_b2v_return(c, i, true))));
        if (!ok && described)
        {
            ok = wf_b2v_ret_agg_make_ok(c, b, i, cls, m);
        }
    }
    else if (op == WF_IR_OP_VA_ARG)
    {
        ok = wf_b2v_va_arg_row(c, i, m);
    }
    else if (op == WF_IR_OP_ALLOCA)
    {
        ok = wf_b2v_same(c, m, wf_b2v_want(WF_MOP2_ALL_DYN, w, i, ins->op0, none, none));
    }
    else if (op == WF_IR_OP_BR)
    {
        WfOptMop want = wf_b2v_want(WF_MOP2_JMP, 0u, none, none, none, none);
        want.disp = (int32_t)wf_ir_aux_lo(imm);
        ok = wf_b2v_same(c, m, want);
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

// One trapping operation at I followed by both of its results. The later row may be read here only because
// it has the same inputs and therefore cannot be the first to trap. Its result has its own IR identity.
static bool wf_b2v_div_pair(const WfB2vCtx* c, uint32_t i, const WfOptMop* m)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t j = m[2].ir_id;
    const WfOptInst* const row = &c->fn->insts[i];
    const WfOptInst* const other = &c->fn->insts[j];
    const uint8_t mate = row->op == WF_IR_OP_SDIV ? WF_IR_OP_SREM : row->op == WF_IR_OP_UDIV ? WF_IR_OP_UREM :
                         row->op == WF_IR_OP_SREM ? WF_IR_OP_SDIV : WF_IR_OP_UDIV;
    const uint8_t w = wf_b2_type_width(row->ty);
    const bool quotient = row->op == WF_IR_OP_SDIV || row->op == WF_IR_OP_UDIV;
    WfOptMop first = wf_b2v_want(WF_MOP2_RESULT, w, i, none, none, none);
    WfOptMop second = wf_b2v_want(WF_MOP2_RESULT, w, j, none, none, none);
    first.cc_scale = quotient ? BUSTER_WF_B2_GPR_RAX : BUSTER_WF_B2_GPR_RDX;
    second.cc_scale = quotient ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX;
    return (row->ty == WF_IR_TY_I32 || row->ty == WF_IR_TY_I64) && other->ty == row->ty && other->op == mate &&
           row->op0 == other->op0 && row->op1 == other->op1 && (row->op1 >= c->fn->inst_count || c->fn->insts[row->op1].op != WF_IR_OP_ICONST) &&
           wf_b2v_same(c, m, wf_b2v_want(wf_b2v_direct[row->op].mop, w, none, row->op0, row->op1, none)) &&
           wf_b2v_same(c, m + 1, first) && wf_b2v_same(c, m + 2, second);
}

// Map a stream operand through the block's symbolic vreg->IR map, preserving the val_count sentinel.
static uint32_t wf_b2v_map_vreg(uint32_t raw, uint32_t nval, const uint32_t* def_mark, const uint32_t* vreg_ir,
                                uint32_t stamp)
{
    return (raw < nval && def_mark[raw] == stamp) ? vreg_ir[raw] : raw;
}

// Verify that K-Match's operations compute the IR's rows, in the IR's order, with nothing missing.
static bool wf_b2_verify_match(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out,
                               WfOptB2VerifyErr* err)
{
    const size_t saved = scratch->used;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const uint32_t nvals = ni + nh;
    const size_t rows = (size_t)ni + 1u;
    WfB2vCtx ctx;
    const WfB2vCtx* const c = &ctx;
    const bool ctx_ok = wf_b2v_ctx_init(&ctx, scratch, fn, fi, out, err, "K-Match", true);
    const uint32_t nval = c->val_count;
    const size_t vrows = (size_t)nval + 1u;
    uint32_t* const def_mark = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, vrows * sizeof(uint32_t), 64u);
    uint32_t* const vreg_ir = (uint32_t*)wf_opt_ir_arena_alloc(scratch, vrows * sizeof(uint32_t), 64u);
    uint8_t* const emitted = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, rows, 64u);
    uint8_t* const live = nh > 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nvals + 1u, 64u) : NULL;
    uint8_t* const hw_live =
        nh > 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)fn->home_write_count + 1u, 64u) : NULL;
    uint32_t* const hw_val =
        nh > 0u ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, ((size_t)nh + 1u) * sizeof(uint32_t), 64u) : NULL;
    uint32_t* const hm_mark =
        nh > 0u ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nh + 1u) * sizeof(uint32_t), 64u) : NULL;
    const bool homes_ok = nh == 0u || (live != NULL && hw_live != NULL && hw_val != NULL && hm_mark != NULL &&
                                       wf_b2v_compute_live(c, scratch, live, hw_live));
    if (!ctx_ok || def_mark == NULL || vreg_ir == NULL || emitted == NULL || !homes_ok)
    {
        wf_b2v_error(c, 0u, 0u, "verifier scratch OOM");
    }
    else
    {
        if (nh > 0u)
        {
            memset(hw_val, 0xFF, ((size_t)nh + 1u) * sizeof(uint32_t));
        }
        // Per-block memory epochs and live use counts (including live home_write uses).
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
            for (uint32_t k = 0u; nh > 0u && c->reach[b] != 0u && k < blk->hw_count; k += 1u)
            {
                const uint32_t hwi = blk->hw_off + k;
                if (hw_live[hwi] != 0u && fn->home_writes[hwi].val < ni)
                {
                    ctx.use_cnt[fn->home_writes[hwi].val] += 1u;
                }
            }
        }

        for (uint32_t b = 0u; b < fn->block_count && err->ok; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t stamp = b + 1u;
            const uint32_t first = c->reach[b] != 0u ? out->bb_vmop_off[b] : 0u;
            const uint32_t count = c->reach[b] != 0u ? out->bb_vmop_cnt[b] : 0u;
            for (uint32_t k = 0u; nh > 0u && c->reach[b] != 0u && k < blk->hw_count; k += 1u)
            {
                const uint32_t hwi = blk->hw_off + k;
                if (hw_live[hwi] != 0u)
                {
                    hw_val[fn->home_writes[hwi].home] = fn->home_writes[hwi].val;
                }
            }
            uint32_t pos = 0u;
            uint32_t v = c->reach[b] != 0u ? wf_b2v_next_live_in(c, b, &pos) : BUSTER_WF_IR_VAL_NONE;
            while (v < nvals)
            {
                def_mark[v] = stamp;
                vreg_ir[v] = v;
                v = wf_b2v_next_live_in(c, b, &pos);
            }
            if (first > out->vmop_count || count > out->vmop_count - first)
            {
                wf_b2v_error(c, b, first, "block's operations lie outside the stream");
            }
            uint32_t next_row = blk->inst_off;
            bool saw_home_mov = false;
            for (uint32_t mi = 0u; mi < count && err->ok;)
            {
                const WfOptMop* const m = &out->vmops[first + mi];
                const uint32_t i = m->ir_id;
                if (i == BUSTER_WF_IR_VAL_NONE && m->op == WF_MOP2_MOV_RR)
                {
                    const uint32_t vd = wf_b2v_val(c, m->v_dst);
                    const uint32_t sv = wf_b2v_val(c, m->v_src0);
                    const bool ok_snap = nh > 0u && !saw_home_mov && vd >= nvals && vd < nval && sv >= ni &&
                                         sv < nvals && def_mark[sv] == stamp && def_mark[vd] != stamp &&
                                         m->width == 8u && m->cc_scale == 0u && m->flags == 0u &&
                                         wf_b2v_val(c, m->v_src1) == BUSTER_WF_IR_VAL_NONE &&
                                         wf_b2v_val(c, m->v_src2) == BUSTER_WF_IR_VAL_NONE && m->disp == 0 &&
                                         m->aux == 0u && wf_b2_type_rclass(fn->home_tys[sv - ni]) == WF_B2_RC_GPR;
                    if (!ok_snap)
                    {
                        wf_b2v_error(c, b, mi, "malformed terminator home snapshot MOV_RR");
                    }
                    else
                    {
                        def_mark[vd] = stamp;
                        vreg_ir[vd] = vreg_ir[sv];
                        mi += 1u;
                    }
                }
                else if (i == BUSTER_WF_IR_VAL_NONE && m->op == WF_MOP2_HOME_MOV)
                {
                    if (nh == 0u || saw_home_mov)
                    {
                        wf_b2v_error(c, b, mi, "unexpected or repeated HOME_MOV batch");
                    }
                    else
                    {
                        saw_home_mov = true;
                        uint32_t batch = 1u;
                        while (mi + batch < count && m[batch].ir_id == BUSTER_WF_IR_VAL_NONE &&
                               m[batch].op == WF_MOP2_HOME_MOV)
                        {
                            batch += 1u;
                        }
                        const size_t b_saved = scratch->used;
                        uint32_t pend_stk[64];
                        uint32_t* const pend =
                            batch <= 64u ? pend_stk
                                         : (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)batch * sizeof(uint32_t), 64u);
                        if (pend == NULL)
                        {
                            wf_b2v_error(c, b, mi, "verifier scratch OOM in HOME_MOV batch");
                        }
                        else
                        {
                            for (uint32_t q = 0u; q < batch && err->ok; q += 1u)
                            {
                                const uint32_t hv = wf_b2v_val(c, m[q].v_dst);
                                const uint32_t sv = wf_b2v_val(c, m[q].v_src0);
                                const bool ok_hm =
                                    hv >= ni && hv < nvals && hw_val[hv - ni] != BUSTER_WF_IR_VAL_NONE &&
                                    hm_mark[hv - ni] != stamp && m[q].width == wf_b2_type_width(fn->home_tys[hv - ni]) &&
                                    m[q].cc_scale == 0u && m[q].flags == 0u && m[q].disp == 0 && m[q].aux == 0u &&
                                    wf_b2v_val(c, m[q].v_src1) == BUSTER_WF_IR_VAL_NONE &&
                                    wf_b2v_val(c, m[q].v_src2) == BUSTER_WF_IR_VAL_NONE && sv < nvals &&
                                    (sv >= ni || wf_b2v_bit(out->live_bits, sv)) &&
                                    (def_mark[sv] == stamp || wf_b2v_is_remat(fn, sv));
                                if (!ok_hm)
                                {
                                    wf_b2v_error(c, b, mi + q, "malformed or invalid HOME_MOV operand");
                                }
                                else
                                {
                                    hm_mark[hv - ni] = stamp;
                                    pend[q] = def_mark[sv] == stamp ? vreg_ir[sv] : sv;
                                }
                            }
                            for (uint32_t q = 0u; q < batch && err->ok; q += 1u)
                            {
                                const uint32_t hv = m[q].v_dst;
                                def_mark[hv] = stamp;
                                vreg_ir[hv] = pend[q];
                            }
                        }
                        scratch->used = b_saved;
                        mi += batch;
                    }
                }
                else if (i >= ni || c->inst_bb[i] != b || !wf_b2v_bit(out->live_bits, i))
                {
                    wf_b2v_error(c, b, mi, "MOP ir_id belongs to wrong block or dead op");
                }
                else if (i < next_row || emitted[i] != 0u)
                {
                    wf_b2v_error(c, b, i, "IR rows reordered");
                }
                else if (saw_home_mov && i != blk->inst_off + blk->inst_count - 1u)
                {
                    wf_b2v_error(c, b, i, "non-terminator IR row follows HOME_MOV batch");
                }
                else
                {
                    uint32_t n = 1u;
                    while (mi + n < count && m[n].ir_id == i)
                    {
                        n += 1u;
                    }
                    const bool pair = n == 2u && wf_ir_op_is_divrem(fn->insts[i].op) && mi + n < count;
                    if (pair)
                    {
                        const uint32_t j = m[n].ir_id;
                        if (j <= i || j >= ni || c->inst_bb[j] != b || !wf_b2v_bit(out->live_bits, j) || emitted[j] != 0u)
                        {
                            wf_b2v_error(c, b, i, "invalid second division result");
                            break;
                        }
                        emitted[j] = 1u;
                        n += 1u;
                    }
                    const size_t t_saved = scratch->used;
                    WfOptMop tmp_stk[64];
                    WfOptMop* const tmp =
                        n <= 64u ? tmp_stk : (WfOptMop*)wf_opt_ir_arena_alloc(scratch, (size_t)n * sizeof(WfOptMop), 64u);
                    if (tmp == NULL)
                    {
                        wf_b2v_error(c, b, i, "verifier scratch OOM for row translation");
                    }
                    else
                    {
                        uint8_t flags = 0u;
                        for (uint32_t q = 0u; q < n && err->ok; q += 1u)
                        {
                            const uint32_t srcs[3] = { m[q].v_src0, m[q].v_src1, m[q].v_src2 };
                            for (uint32_t k = 0u; k < 3u && err->ok; k += 1u)
                            {
                                const uint32_t sv = wf_b2v_val(c, srcs[k]);
                                const bool known = sv < nval && (sv >= ni || wf_b2v_bit(out->live_bits, sv));
                                if (sv != BUSTER_WF_IR_VAL_NONE && !known)
                                {
                                    wf_b2v_error(c, b, mi + q, "MOP reads dead or out-of-range IR value");
                                }
                                else if (known && def_mark[sv] != stamp && !wf_b2v_is_remat(fn, sv))
                                {
                                    wf_b2v_error(c, b, mi + q, "MOP reads value not defined/live-in before use");
                                }
                            }
                            tmp[q] = m[q];
                            tmp[q].v_src0 = wf_b2v_map_vreg(m[q].v_src0, nval, def_mark, vreg_ir, stamp);
                            tmp[q].v_src1 = wf_b2v_map_vreg(m[q].v_src1, nval, def_mark, vreg_ir, stamp);
                            tmp[q].v_src2 = wf_b2v_map_vreg(m[q].v_src2, nval, def_mark, vreg_ir, stamp);
                            const uint32_t vd = wf_b2v_val(c, m[q].v_dst);
                            if (vd != BUSTER_WF_IR_VAL_NONE && vd >= ni)
                            {
                                if (nh == 0u || vd >= nvals || hw_val[vd - ni] != m[q].ir_id)
                                {
                                    wf_b2v_error(c, b, i, "MOP coalesced into wrong or unwritten home");
                                }
                                else
                                {
                                    tmp[q].v_dst = m[q].ir_id;
                                }
                            }
                            flags |= m[q].flags;
                        }
                        const bool root = wf_b2v_is_root(&fn->insts[i]);
                        if (err->ok && !(pair ? wf_b2v_div_pair(c, i, tmp) : wf_b2v_row(c, b, i, tmp, n)))
                        {
                            wf_b2v_error(c, b, i, "selected operations do not compute their IR row");
                        }
                        else if (err->ok && root && (flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) == 0u)
                        {
                            wf_b2v_error(c, b, i, "side-effecting IR row selected without its side-effect flag");
                        }
                        for (uint32_t q = 0u; q < n && err->ok; q += 1u)
                        {
                            const uint32_t vd = wf_b2v_val(c, m[q].v_dst);
                            if (vd != BUSTER_WF_IR_VAL_NONE && vd < nval)
                            {
                                def_mark[vd] = stamp;
                                vreg_ir[vd] = m[q].ir_id;
                            }
                        }
                    }
                    scratch->used = t_saved;
                    emitted[i] = 1u;
                    next_row = i + 1u;
                    mi += n;
                }
            }
            // Every live non-phi row was selected, or its value was absorbed where it is used; the uses are checked above.
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && c->reach[b] != 0u && err->ok; i += 1u)
            {
                const WfOptInst* const ins = &fn->insts[i];
                const uint32_t size = ins->op == WF_IR_OP_AGG_STORE ? wf_ir_aux_lo(fn->aux[i].imm_u64) : 1u;
                const bool copies = ins->op == WF_IR_OP_MEMCPY || ins->op == WF_IR_OP_MEMMOVE || ins->op == WF_IR_OP_MEMSET;
                const bool nothing = size == 0u || (copies && ins->op2 < ni && fn->insts[ins->op2].op == WF_IR_OP_ICONST &&
                                                    fn->aux[ins->op2].imm_u64 == 0u);
                const bool absent = emitted[i] == 0u && !wf_b2v_is_phi(ins->op) && ins->op != WF_IR_OP_NOP && !nothing;
                if (absent && wf_b2v_bit(out->live_bits, i))
                {
                    if (out->folded_away[i] == 0u)
                    {
                        wf_b2v_error(c, b, i, "live non-folded IR instruction missing from MOP stream");
                    }
                    else if (ins->op == WF_IR_OP_AGG_STORE && ins->op1 < ni && fn->insts[ins->op1].op != WF_IR_OP_ALLOCA && c->alloca_off[ins->op1] != 0u)
                    {
                        // The row that made the aggregate stored it, which was checked there.
                    }
                    else if (ins->op == WF_IR_OP_PARAM && ins->ty == WF_IR_TY_AGG && wf_b2v_agg_unpacked(c, b, i, NULL))
                    {
                        // The parameter's agg.get rows read its registers directly.
                    }
                    else if (wf_b2v_is_root(ins) || ins->op == WF_IR_OP_PARAM)
                    {
                        wf_b2v_error(c, b, i, "side-effecting or param IR op illegally folded away");
                    }
                }
            }
            // Every live home_write of block b must hold its assigned IR value at block exit.
            for (uint32_t k = 0u; nh > 0u && c->reach[b] != 0u && k < blk->hw_count; k += 1u)
            {
                const uint32_t hwi = blk->hw_off + k;
                const WfOptHomeWrite hw = fn->home_writes[hwi];
                if (hw_live[hwi] != 0u && err->ok)
                {
                    const uint32_t hv = ni + hw.home;
                    if (def_mark[hv] != stamp || vreg_ir[hv] != hw.val)
                    {
                        wf_b2v_error(c, b, hv, "live home_write missing or holds wrong value at block exit");
                    }
                }
                hw_val[hw.home] = BUSTER_WF_IR_VAL_NONE;
            }
        }
    }
    scratch->used = saved;
    return err->ok;
}

// ---------------------------------------------------------------------------
// 4. K-RA: each allocated operation against the selected one, by simulation
// ---------------------------------------------------------------------------

#define BUSTER_WF_B2V_SLOT_BYTES 16u // of one for a value of up to 16 bytes; a wider one has the size of the function's widest
#define BUSTER_WF_B2V_SCRATCH_SLOTS 2u // beside the values' slots, at least: a cycle's or an operand's, and a saved register's

// System V x86-64 psABI 3.2.1: a call keeps rbx, rsp, rbp and r12..r15 (rsp and rbp are never allocated).
#define BUSTER_WF_B2V_KEPT_GPRS                                                                                  \
    ((1u << BUSTER_WF_B2_GPR_RBX) | (1u << BUSTER_WF_B2_GPR_R12) | (1u << BUSTER_WF_B2_GPR_R13) |                \
     (1u << BUSTER_WF_B2_GPR_R14) | (1u << BUSTER_WF_B2_GPR_R15))

// Which value each register and each spill slot holds, VAL_NONE where it is not known, and the registers written.
typedef struct WfB2vState WfB2vState;
struct WfB2vState
{
    uint32_t reg[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint32_t* slot;     // the slots of 16 bytes, and behind them the wide ones
    uint32_t slots;     // of 16 bytes
    uint32_t all_slots; // of both sizes
    uint64_t* written;
};

static bool wf_b2v_allocatable(uint8_t r)
{
    return wf_b2_reg_rclass(r) != WF_B2_RC_NONE && r != BUSTER_WF_B2_GPR_RSP && r != BUSTER_WF_B2_GPR_RBP &&
           r != BUSTER_WF_B2_KMASK_BASE && r != BUSTER_WF_B2_KMASK_IN;
}

// Whether a move of WIDTH bytes may name register R. Only instructions on more than 16 bytes are encoded with xmm16 to xmm31.
static bool wf_b2v_movable(const WfB2vCtx* c, uint8_t r, uint32_t width)
{
    return wf_b2v_allocatable(r) && (r < BUSTER_WF_B2_XMM_HIGH_BASE || (c->upper && width > 16u));
}

// Spill slot S is 16 bytes, below the static allocas, K-Match's frame objects and the slots before it, 16-byte aligned
// from rbp. A wide one is C's wide_bytes, and lies as many of them from where K-Emit puts the first.
static int32_t wf_b2v_slot_disp(const WfB2vCtx* c, uint32_t s)
{
    const uint32_t objects = (c->out->static_alloca_bytes + BUSTER_WF_B2V_SLOT_BYTES - 1u) & ~(BUSTER_WF_B2V_SLOT_BYTES - 1u);
    const uint32_t first = c->out->wide_slot_first;
    return c->wide_bytes != 0u && s >= first ? (int32_t)((s - first) * c->wide_bytes) : -(int32_t)(objects + (s + 1u) * BUSTER_WF_B2V_SLOT_BYTES);
}

// What the state has in spill slot S, which an access of WIDTH bytes names, or NULL when the frame has no slot of that size
// there: K-Emit finds a slot by its displacement and the width.
static uint32_t* wf_b2v_slot(const WfB2vCtx* c, const WfB2vState* st, uint32_t s, uint32_t width)
{
    const uint32_t first = c->out->wide_slot_first;
    const bool wide = width > BUSTER_WF_B2V_SLOT_BYTES;
    const bool there = wide ? width <= c->wide_bytes && s >= first && s - first < st->all_slots - st->slots : s < st->slots;
    return !there ? NULL : wide ? &st->slot[st->slots + (s - first)] : &st->slot[s];
}

// Whether register R may hold value V.
static bool wf_b2v_fits_reg(const WfB2vCtx* c, uint8_t r, uint32_t v)
{
    return v < c->val_count && wf_b2v_movable(c, r, wf_b2_type_width(wf_b2v_val_ty(c, v))) && wf_b2_reg_rclass(r) == wf_b2_type_rclass(wf_b2v_val_ty(c, v));
}

// Whether R may carry V to a spill slot, or a constant or address into one. A mask goes through k0, which no operation may name.
static bool wf_b2v_carries(const WfB2vCtx* c, uint8_t r, uint32_t v)
{
    return wf_b2v_fits_reg(c, r, v) || (r == BUSTER_WF_B2_KMASK_BASE && v < c->val_count && wf_ir_type_is_mask(wf_b2v_val_ty(c, v)));
}

static void wf_b2v_write(WfB2vState* st, uint8_t r, uint32_t v)
{
    st->reg[r] = v;
    *st->written |= UINT64_C(1) << r;
}

// An operation that destroys its first operand: its result's register is src0's.
static bool wf_b2v_two_address(const WfOptMop* m)
{
    const uint8_t op = m->op;
    return (op >= WF_MOP2_ADD_RR && op <= WF_MOP2_XOR_RM && op != WF_MOP2_MUL_RI) ||
           (op >= WF_MOP2_SHL_RI && op <= WF_MOP2_SAR_RI) ||
           ((op == WF_MOP2_SHLX || op == WF_MOP2_SHRX) && (m->cc_scale & 0x3Fu) == BUSTER_WF_B2_ROT_TW) ||
           op == WF_MOP2_NEG || op == WF_MOP2_NOT ||
           op == WF_MOP2_CMOVCC || op == WF_MOP2_FNEG || op == WF_MOP2_FMA || op == WF_MOP2_FADD_RR || op == WF_MOP2_FADD_RM ||
           op == WF_MOP2_FSUB_RR || op == WF_MOP2_FSUB_RM || op == WF_MOP2_FMUL_RR || op == WF_MOP2_FMUL_RM ||
           op == WF_MOP2_FDIV_RR || op == WF_MOP2_FDIV_RM || (op == WF_MOP2_VEC && wf_ir_vec_ties(wf_ir_vec_what(m->aux), m->width));
}

// An operation that K-Emit makes several instructions or a library call of, which may write every register a call may.
static bool wf_b2v_clobbers(uint8_t op)
{
    return op == WF_MOP2_CALL_REL || op == WF_MOP2_CALL_IND || op == WF_MOP2_MEMCPY || op == WF_MOP2_MEMMOVE ||
           op == WF_MOP2_MEMSET || op == WF_MOP2_ATOMIC_RMW || op == WF_MOP2_VA_START || op == WF_MOP2_VA_ARG ||
           op == WF_MOP2_VA_COPY || op == WF_MOP2_WIDE || op == WF_MOP2_X86_SYS;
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
           op == WF_MOP2_CMP_RR || op == WF_MOP2_UCOMIS_RR || op == WF_MOP2_CMOVCC || op == WF_MOP2_MASK_IN;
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
            !wf_b2v_movable(c, pm->dst_reg, pm->width) || !wf_b2v_movable(c, pm->src0_reg, pm->width) ||
            wf_b2_reg_rclass(pm->src0_reg) != rc || (swap && (rc != WF_B2_RC_GPR || pm->width != 8u)))
        {
            bad = "malformed register copy or exchange";
        }
        else
        {
            const uint32_t v = st->reg[pm->src0_reg];
            const uint32_t old = st->reg[pm->dst_reg];
            if (v == BUSTER_WF_IR_VAL_NONE || pm->width < wf_b2_type_width(wf_b2v_val_ty(c, v)) || !wf_b2v_fits_reg(c, pm->dst_reg, v))
            {
                bad = "copy of a register that holds no value, or of part of one, or to one that can't hold it";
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
        uint32_t* const at = wf_b2v_slot(c, st, slot, pm->width);
        const bool named = wf_b2v_movable(c, r, pm->width) || (edge != 0u && r == BUSTER_WF_B2_KMASK_BASE);
        if (!plain || pm->flags != (uint8_t)(mem | edge) || other != none || !named || at == NULL || pm->width == 0u)
        {
            bad = "malformed spill store or reload";
        }
        else if (pm->disp != wf_b2v_slot_disp(c, slot))
        {
            bad = "spill store or reload at another frame offset than its slot's";
        }
        else
        {
            const uint32_t v = store ? st->reg[r] : *at;
            if (v != BUSTER_WF_IR_VAL_NONE &&
                (!wf_b2v_carries(c, r, v) || pm->width < wf_b2_type_width(wf_b2v_val_ty(c, v))))
            {
                bad = "spill store or reload of part of a value, or in another register class";
            }
            if (store)
            {
                *at = v;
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
        WfOptMop m = wf_b2v_want(pm->op, pm->width, pc->val, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                 BUSTER_WF_IR_VAL_NONE);
        m.cc_scale = pm->cc_scale;
        m.flags = pm->flags ^ edge;
        m.disp = pm->disp;
        m.aux = (uint32_t)pm->imm32;
        if ((m.flags & ~BUSTER_WF_PMOP_F_COPY_MASK) != 0u || pm->src0_reg != none || pm->src1_reg != none ||
            pm->idx_reg != none || !wf_b2v_carries(c, pm->dst_reg, pc->val) || !wf_b2v_materializes(c, &m, pc->val))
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
        const bool sse = v < c->val_count && wf_b2_type_rclass(wf_b2v_val_ty(c, v)) == WF_B2_RC_XMM;
        const bool right = pm->dst_reg == (sse ? BUSTER_WF_B2_XMM_BASE : rax);
        bad = v != BUSTER_WF_IR_VAL_NONE && !right ? "call result outside rax or xmm0" : NULL;
    }
    else if (wf_b2v_is_div(m->op))
    {
        const bool quotient = m->op == WF_MOP2_IDIV || m->op == WF_MOP2_UDIV;
        const uint8_t result = m->v_dst == c->val_count ? BUSTER_WF_B2_REG_NONE : quotient ? rax : rdx;
        const bool right = pm->src0_reg == rax && pm->src1_reg != rax && pm->src1_reg != rdx && pm->dst_reg == result;
        bad = right ? NULL : "division outside its fixed rax and rdx";
    }
    else if (m->op == WF_MOP2_ATOMIC_CAS)
    {
        bad = pm->src0_reg == rax || pm->idx_reg == rax ? "compare-exchange operand in rax" : NULL;
    }
    else if (wf_b2v_two_address(m))
    {
        bad = pm->dst_reg == pm->src0_reg ? NULL : "two-address operation does not write over its first operand";
    }
    return bad;
}

// Whether PM, a register argument whose value K-RA left in a slot or makes again, names what the selected M reads: the
// slot, or the constant or address.
static const char* wf_b2v_arg_source(const WfB2vCtx* c, const WfOptMop* m, const WfOptPhysMop* pm, uint16_t slot, const WfB2vState* st)
{
    const uint32_t v = wf_b2v_val(c, m->v_src0);
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const char* bad = NULL;
    if (v == BUSTER_WF_IR_VAL_NONE)
    {
        // The address of the object a call returns an aggregate in.
        bad = pm->flags == m->flags && pm->disp == m->disp && pm->imm32 == (int32_t)m->aux ? NULL : "argument is another frame address than the selected one";
    }
    else if (!wf_b2v_is_remat(c->fn, v))
    {
        const bool part = m->aux == BUSTER_WF_B2_ARG_AT; // of an aggregate, whose address is in the slot
        const int32_t in_slot = m->aux == BUSTER_WF_B2_ARG_HALF ? m->disp : 0;
        const uint32_t* const at = wf_b2v_slot(c, st, slot, part ? 8u : pm->width);
        const bool same = pm->flags == mem && at != NULL && *at == v && pm->disp == wf_b2v_slot_disp(c, slot) + in_slot &&
                          pm->imm32 == (part ? (int32_t)(BUSTER_WF_B2_ARG_AT | ((uint32_t)m->disp << 8)) : 0);
        bad = same ? NULL : "argument read from a slot that holds another value";
    }
    else
    {
        // As its materialization has it, but MEM_FRAME or MEM_RIP alone for an address, with HAS_MEM for a symbol's.
        const WfOptMop made = wf_b2v_materialize(c, v);
        const bool undef = made.op == WF_MOP2_MOV_UNDEF;
        // The high half of an __int128 constant is 0.
        const bool half = m->aux == BUSTER_WF_B2_ARG_HALF && c->fn->insts[v].op == WF_IR_OP_ICONST;
        const bool constant = c->fn->insts[v].op == WF_IR_OP_ICONST || c->fn->insts[v].op == WF_IR_OP_FCONST;
        const uint64_t value = constant && !(half && m->disp != 0) ? c->fn->aux[v].imm_u64 : 0u;
        const uint8_t flags = made.op == WF_MOP2_LEA_FRAME   ? BUSTER_WF_PMOP_F_MEM_FRAME
                              : made.op == WF_MOP2_LEA_RIP   ? (uint8_t)(BUSTER_WF_PMOP_F_MEM_RIP | BUSTER_WF_PMOP_F_HAS_MEM)
                              : made.op == WF_MOP2_LEA_BLOCK ? BUSTER_WF_PMOP_F_MEM_RIP
                              : undef                        ? 0u
                                                             : BUSTER_WF_PMOP_F_HAS_IMM;
        const bool address = made.op == WF_MOP2_LEA_FRAME || made.op == WF_MOP2_LEA_RIP || made.op == WF_MOP2_LEA_BLOCK;
        const int32_t disp = address ? made.disp : (int32_t)wf_ir_aux_lo(value);
        const int32_t imm = address ? (int32_t)made.aux : (int32_t)wf_ir_aux_hi(value);
        bad = (m->aux == 0u || half) && pm->flags == flags && pm->disp == disp && pm->imm32 == imm ? NULL : "argument is another constant or address than the selected value";
    }
    return bad;
}

// Follows k7 through M. A MASK_IN leaves the mask there that the IR gives M's row; a gather or scatter asks for its own and clears it. No
// other operation can name k7. A gather clears its result first, so that must not be in its index's register.
static const char* wf_b2v_follow_k7(const WfB2vCtx* c, const WfOptMop* m, const WfOptPhysMop* pm, WfB2vState* st)
{
    const uint8_t shape = m->op == WF_MOP2_VEC ? wf_ir_vec_shapes[wf_ir_vec_what(m->aux)] : (uint8_t)WF_VEC_SHAPE_COUNT;
    const char* bad = NULL;
    if (m->op == WF_MOP2_MASK_IN)
    {
        st->reg[BUSTER_WF_B2_KMASK_IN] = wf_b2v_lanes_of(c, m->ir_id);
    }
    else if (shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER)
    {
        const uint32_t mask = wf_b2v_lanes_of(c, m->ir_id);
        if (mask == BUSTER_WF_IR_VAL_NONE || st->reg[BUSTER_WF_B2_KMASK_IN] != mask)
        {
            bad = "gather or scatter without its mask in k7";
        }
        else if (shape == WF_VEC_SHAPE_GATHER && pm->dst_reg == pm->src1_reg)
        {
            bad = "gather into its index's register";
        }
        st->reg[BUSTER_WF_B2_KMASK_IN] = BUSTER_WF_IR_VAL_NONE;
    }
    return bad;
}

// Whether M may stand in for the address a selected operation reads from its spill slot: a call's or a jump's target or
// a switch's index, when no register was free to reload it.
static bool wf_b2v_reads_slot(uint8_t op)
{
    return op == WF_MOP2_CALL_IND || op == WF_MOP2_JMP_IND || op == WF_MOP2_JMP_TABLE;
}

// Run the allocated form of selected operation M: the same operation, each operand where the state has it, the result in
// a register its instruction allows.
static const char* wf_b2v_step_selected(const WfB2vCtx* c, const WfOptMop* m, const WfOptPhysMop* pm, uint16_t slot,
                                        WfB2vState* st)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t dst = wf_b2v_val(c, m->v_dst);
    const uint8_t fold = BUSTER_WF_PMOP_F_FOLDED_SPILL | BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const bool folded = (pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u;
    const bool param = m->op == WF_MOP2_PARAM_IN;
    const bool moved = m->op == WF_MOP2_ARG_MOV && pm->src0_reg == BUSTER_WF_B2_REG_NONE;
    const bool from_slot = wf_b2v_reads_slot(m->op) && pm->src0_reg == BUSTER_WF_B2_REG_NONE && wf_b2v_val(c, m->v_src0) != none;
    const bool to_slot = (param || m->op == WF_MOP2_RESULT) && dst != none && pm->dst_reg == BUSTER_WF_B2_REG_NONE;
    const bool scratch = m->op == WF_MOP2_COPY || m->op == WF_MOP2_JMP_TABLE; // K-Emit's, in dst and a table's in src1 too
    const uint8_t regs[3] = { pm->src0_reg, m->op == WF_MOP2_JMP_TABLE ? BUSTER_WF_B2_REG_NONE : pm->src1_reg, pm->idx_reg };
    uint32_t vals[3] = { wf_b2v_val(c, m->v_src0), wf_b2v_val(c, m->v_src1), wf_b2v_val(c, m->v_src2) };
    uint32_t* const at = wf_b2v_slot(c, st, slot, from_slot ? 8u : pm->width); // the slot of an address has 8 bytes in use, whatever a call gives
    const char* bad = NULL;
    if (pm->op != m->op || pm->width != m->width || pm->cc_scale != m->cc_scale || (!moved && pm->imm32 != (int32_t)m->aux) ||
        (!moved && pm->flags != (uint8_t)((m->flags & BUSTER_WF_PMOP_F_COPY_MASK) | (folded ? fold : 0u) | (from_slot || to_slot ? mem : 0u))))
    {
        bad = "allocated operation differs from the selected one";
    }
    else if (moved)
    {
        bad = wf_b2v_arg_source(c, m, pm, slot, st);
        vals[0] = none;
    }
    else if (from_slot || to_slot)
    {
        const bool holds = at != NULL && (to_slot || *at == vals[0]);
        bad = holds && pm->disp == wf_b2v_slot_disp(c, slot) ? NULL : "operand's slot holds another value, or lies elsewhere";
        vals[0] = none;
    }
    else if (folded)
    {
        const uint32_t held = at != NULL ? *at : none;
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
        bad = wf_b2v_follow_k7(c, m, pm, st);
    }
    if (bad == NULL)
    {
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            const bool call = wf_b2v_clobbers(m->op);
            const bool used = scratch && (r == pm->dst_reg || (m->op == WF_MOP2_JMP_TABLE && r == pm->src1_reg));
            const bool kept = r < 16u && ((BUSTER_WF_B2V_KEPT_GPRS >> r) & 1u) != 0u;
            const bool rax = r == BUSTER_WF_B2_GPR_RAX && (wf_b2v_is_div(m->op) || m->op == WF_MOP2_ATOMIC_CAS);
            const bool rdx = r == BUSTER_WF_B2_GPR_RDX && wf_b2v_is_div(m->op);
            st->reg[r] = (call && !kept) || rax || rdx || used ? none : st->reg[r];
            *st->written |= used ? UINT64_C(1) << r : 0u;
        }
        if (!scratch && dst >= c->fn->inst_count && dst < c->val_count)
        {
            for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
            {
                st->reg[r] = st->reg[r] == dst ? none : st->reg[r];
            }
            for (uint32_t s = 0u; s < st->all_slots; s += 1u)
            {
                st->slot[s] = st->slot[s] == dst ? none : st->slot[s];
            }
        }
        if (scratch)
        {
            const bool table = m->op == WF_MOP2_JMP_TABLE;
            const uint8_t rc = !table && m->width == 16u ? WF_B2_RC_XMM : WF_B2_RC_GPR;
            const bool two = !table || (pm->src1_reg < 16u && pm->src1_reg != pm->dst_reg && pm->src1_reg != pm->src0_reg && wf_b2v_allocatable(pm->src1_reg));
            const bool none_free = table && pm->dst_reg == BUSTER_WF_B2_REG_NONE && pm->src1_reg == BUSTER_WF_B2_REG_NONE;
            const bool good = none_free || (wf_b2v_movable(c, pm->dst_reg, 16u) && wf_b2_reg_rclass(pm->dst_reg) == rc && two &&
                                            pm->dst_reg != pm->src0_reg && (table || pm->dst_reg != pm->src1_reg));
            bad = good ? NULL : "scratch register missing, reserved, of another class or one of the operands'";
        }
        else if (dst != none && pm->dst_reg != BUSTER_WF_B2_REG_NONE && wf_b2v_fits_reg(c, pm->dst_reg, dst))
        {
            wf_b2v_write(st, pm->dst_reg, dst);
        }
        else if (to_slot)
        {
            *at = dst;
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

static const char* wf_b2v_record_home_mov(const WfB2vCtx* c, const WfOptMop* m, uint32_t* home_mov_src)
{
    const uint32_t ni = c->fn->inst_count;
    const uint32_t nvals = ni + c->fn->home_count;
    const uint32_t hv = wf_b2v_val(c, m->v_dst);
    const uint32_t sv = wf_b2v_val(c, m->v_src0);
    const char* bad = NULL;
    if (home_mov_src == NULL || hv < ni || hv >= nvals || sv >= nvals)
    {
        bad = "malformed HOME_MOV in RA stream";
    }
    else
    {
        home_mov_src[hv - ni] = sv;
    }
    return bad;
}

// Run block B's allocated operations from ST: the selected ones in order, none missing, and nothing after the
// terminator.
static void wf_b2v_run_block(const WfB2vCtx* c, uint32_t b, WfB2vState* st, uint32_t* home_mov_src)
{
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t first = out->bb_pmop_off[b];
    const uint32_t count = out->bb_pmop_cnt[b];
    const uint32_t v_first = out->bb_vmop_off[b];
    const uint32_t v_end = v_first + out->bb_vmop_cnt[b];
    uint32_t next = v_first;
    bool params_open = b == 0u;
    bool results_open = false;                   // a call or the first of a pair of results
    bool divided = false;                        // both divide outputs are still in their fixed registers
    bool ended = false;
    bool arguments = false;                      // an ARG_MOV has read its register, and the call is still to come
    bool home_mov_open = false;                  // inside the lowered physical moves for a WF_MOP2_HOME_MOV batch
    uint8_t address_reg = BUSTER_WF_B2_REG_NONE; // the register with the address of the aggregate parameter just read
    if (first > out->pmop_count || count > out->pmop_count - first || v_end < v_first || v_end > out->vmop_count)
    {
        wf_b2v_error(c, b, first, "block's operations lie outside the stream");
    }
    for (uint32_t k = 0u; k < count && c->err->ok; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[first + k];
        const WfOptPhysCert* const pc = &out->pcerts[first + k];
        const char* bad = ended ? "operation after the block's terminator" : NULL;
        if (bad == NULL && pc->vmop == BUSTER_WF_B2_VMOP_NONE && (pm->flags & BUSTER_WF_PMOP_F_EDGE_MOVE) != 0u)
        {
            results_open = false;
            divided = false;
            if (!home_mov_open)
            {
                while (next < v_end && wf_b2v_droppable(c, &out->vmops[next]))
                {
                    next += 1u;
                }
                if (arguments || next >= v_end || out->vmops[next].op != WF_MOP2_HOME_MOV)
                {
                    bad = "in-block edge move outside a HOME_MOV batch";
                }
                else
                {
                    while (next < v_end && out->vmops[next].op == WF_MOP2_HOME_MOV && bad == NULL)
                    {
                        bad = wf_b2v_record_home_mov(c, &out->vmops[next], home_mov_src);
                        next += 1u;
                    }
                    home_mov_open = true;
                    params_open = false;
                    address_reg = BUSTER_WF_B2_REG_NONE;
                }
            }
            if (bad == NULL)
            {
                bad = wf_b2v_step_inserted(c, pm, pc, BUSTER_WF_PMOP_F_EDGE_MOVE, st);
            }
        }
        else if (bad == NULL && pc->vmop == BUSTER_WF_B2_VMOP_NONE)
        {
            home_mov_open = false;
            results_open = false;
            // A divider may restore borrowed scratch registers before its two parallel copies.
            divided = divided && pm->op == WF_MOP2_RELOAD_LOAD && pm->dst_reg != BUSTER_WF_B2_GPR_RAX && pm->dst_reg != BUSTER_WF_B2_GPR_RDX;
            // Among the parameters only the address of an aggregate's copy may go to its slot at once. Among a call's
            // arguments only the callee's address may be made, in r11, which passes nothing.
            const bool address = pm->op == WF_MOP2_SPILL_STORE && address_reg != BUSTER_WF_B2_REG_NONE && pm->src0_reg == address_reg;
            const bool callee = pm->dst_reg == BUSTER_WF_B2_GPR_R11 && pc->val != BUSTER_WF_IR_VAL_NONE;
            params_open = params_open && address;
            address_reg = BUSTER_WF_B2_REG_NONE;
            bad = arguments && !callee ? "operation between a call's arguments and the call" : wf_b2v_step_inserted(c, pm, pc, 0u, st);
        }
        else if (bad == NULL && (pc->vmop < next || pc->vmop >= v_end))
        {
            bad = "allocated operation repeats, reorders or leaves its block's selected operations";
        }
        else if (bad == NULL)
        {
            home_mov_open = false;
            const WfOptMop* const m = &out->vmops[pc->vmop];
            for (; next < pc->vmop && bad == NULL; next += 1u)
            {
                if (out->vmops[next].op == WF_MOP2_HOME_MOV)
                {
                    bad = wf_b2v_record_home_mov(c, &out->vmops[next], home_mov_src);
                    params_open = false;
                    results_open = false;
                    address_reg = BUSTER_WF_B2_REG_NONE;
                }
                else
                {
                    bad = wf_b2v_droppable(c, &out->vmops[next]) ? NULL : "selected operation has no allocated one";
                }
            }
            next = pc->vmop + 1u;
            if (bad == NULL && m->op == WF_MOP2_HOME_MOV)
            {
                bad = "HOME_MOV emitted as selected pmop";
            }
            // Parameters arrive together, so anything before one of them could write over its register.
            const bool copy = m->op == WF_MOP2_LEA_FRAME && pc->vmop > v_first && m[-1].op == WF_MOP2_PARAM_IN && m[-1].ir_id == m->ir_id;
            params_open = params_open && (m->op == WF_MOP2_PARAM_IN || copy);
            address_reg = copy ? pm->dst_reg : BUSTER_WF_B2_REG_NONE;
            if (bad == NULL && m->op == WF_MOP2_PARAM_IN && !params_open)
            {
                bad = "parameter read after another operation";
            }
            if (bad == NULL && m->op == WF_MOP2_RESULT && !results_open && !divided)
            {
                bad = "result read after another operation";
            }
            const bool call = m->op == WF_MOP2_CALL_REL || m->op == WF_MOP2_CALL_IND;
            if (bad == NULL && arguments && m->op != WF_MOP2_ARG_MOV && !call)
            {
                bad = "operation between a call's arguments and the call";
            }
            arguments = m->op == WF_MOP2_ARG_MOV;
            results_open = call || ((results_open || divided) && m->op == WF_MOP2_RESULT);
            divided = wf_b2v_is_div(m->op) && m->v_dst == c->val_count;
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
        if (out->vmops[next].op == WF_MOP2_HOME_MOV)
        {
            const char* const bad = wf_b2v_record_home_mov(c, &out->vmops[next], home_mov_src);
            if (bad != NULL)
            {
                wf_b2v_error(c, b, next - v_first, bad);
            }
        }
        else if (!wf_b2v_droppable(c, &out->vmops[next]))
        {
            wf_b2v_error(c, b, next - v_first, "selected operation has no allocated one");
        }
    }
}

// Check the form of what the producer says holds block B's live-in values.
static void wf_b2v_check_entry(const WfB2vCtx* c, uint32_t b)
{
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t ni = c->fn->inst_count;
    const uint32_t nvals = ni + c->fn->home_count;
    const uint32_t first = out->bb_entry_off[b];
    const uint32_t count = out->bb_entry_cnt[b];
    if (count != 0u && ((b == 0u && c->fn->home_count == 0u) || first > out->bb_entry_total || count > out->bb_entry_total - first))
    {
        wf_b2v_error(c, b, count, "entry state for the entry block, or outside its table");
    }
    for (uint32_t k = 0u; k < count && c->err->ok; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[first + k];
        const bool in_reg = el->reg != BUSTER_WF_B2_REG_NONE;
        const bool in_slot = el->slot != BUSTER_WF_B2_SLOT_NONE;
        const bool wide = el->val < nvals && wf_b2_type_width(wf_b2v_val_ty(c, el->val)) > BUSTER_WF_B2V_SLOT_BYTES;
        const bool has_slot = wide ? el->slot >= out->wide_slot_first && el->slot - out->wide_slot_first < out->wide_slot_count : el->slot < out->spill_slot_count;
        if (el->val >= nvals || (b == 0u && el->val < ni) || in_reg == in_slot ||
            (in_reg && !wf_b2v_fits_reg(c, el->reg, el->val)) || (in_slot && !has_slot))
        {
            wf_b2v_error(c, b, el->val, "entry state places a value nowhere, twice or where it does not fit");
        }
    }
}

// Fill ST from block B's entry state. Every edge into B is checked against the same list, so the claim is inductive; the
// entry block has no edge to check, and only homes uninitialized on some path may enter there.
static void wf_b2v_enter_block(const WfB2vCtx* c, uint32_t b, WfB2vState* st)
{
    const WfOptB2FuncOut* const out = c->out;
    memset(st->reg, 0xFF, sizeof(st->reg));
    memset(st->slot, 0xFF, (size_t)st->all_slots * sizeof(uint32_t));
    for (uint32_t k = 0u; k < out->bb_entry_cnt[b] && c->err->ok; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[out->bb_entry_off[b] + k];
        uint32_t* const at = el->reg != BUSTER_WF_B2_REG_NONE ? &st->reg[el->reg] : wf_b2v_slot(c, st, el->slot, wf_b2_type_width(wf_b2v_val_ty(c, el->val)));
        if (*at != BUSTER_WF_IR_VAL_NONE && *at != el->val)
        {
            wf_b2v_error(c, b, el->val, "two live-in values interfere in one register or slot");
        }
        *at = el->val;
    }
}

// Run edge E's moves from ST and check that every value live into SUCC is where SUCC expects it. A phi's location must
// hold its operand for this edge: on a back edge the phi's own old value there means its move is missing.
static void wf_b2v_run_edge(const WfB2vCtx* c, uint32_t b, uint32_t succ, uint32_t e, uint32_t ord, WfB2vState* st,
                            const uint32_t* home_mov_src)
{
    const WfOptFunc* const fn = c->fn;
    const WfOptB2FuncOut* const out = c->out;
    const uint32_t ni = fn->inst_count;
    const uint32_t nvals = ni + fn->home_count;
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
        const bool phi = el->val < ni && c->inst_bb[el->val] == succ && wf_b2v_is_phi(fn->insts[el->val].op);
        uint32_t expected = phi ? wf_b2v_phi_arg_at(fn, el->val, ord) : el->val;
        if (expected >= ni && expected < nvals && home_mov_src != NULL &&
            home_mov_src[expected - ni] != BUSTER_WF_IR_VAL_NONE)
        {
            expected = home_mov_src[expected - ni];
        }
        const uint32_t held = el->reg != BUSTER_WF_B2_REG_NONE ? st->reg[el->reg] : *wf_b2v_slot(c, st, el->slot, wf_b2_type_width(wf_b2v_val_ty(c, el->val)));
        const bool any = expected < ni && fn->insts[expected].op == WF_IR_OP_UNDEF;
        if (!any && (expected >= nvals || held != expected))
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
    // The registers that an operation borrows are saved past the two scratch slots when there are more of them, as far as
    // the frame goes.
    const uint32_t objects = (out->static_alloca_bytes + BUSTER_WF_B2V_SLOT_BYTES - 1u) & ~(BUSTER_WF_B2V_SLOT_BYTES - 1u);
    const uint32_t in_frame = out->frame_bytes > objects ? (out->frame_bytes - objects) / BUSTER_WF_B2V_SLOT_BYTES : 0u;
    const uint32_t least = out->spill_slot_count + BUSTER_WF_B2V_SCRATCH_SLOTS;
    const uint32_t slots = in_frame > least ? in_frame : least;
    const uint32_t all_slots = slots + out->wide_slot_count;
    const uint32_t nh = fn->home_count;
    uint64_t written = 0u;
    WfB2vCtx ctx;
    WfB2vCtx* const c = &ctx;
    WfB2vState st;
    WfB2vState at_end;
    const bool ctx_ok = wf_b2v_ctx_init(c, scratch, fn, fi, out, err, "K-RA", true);
    st.slot = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)all_slots * sizeof(uint32_t), 64u);
    at_end.slot = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)all_slots * sizeof(uint32_t), 64u);
    uint32_t* const home_mov_src =
        nh > 0u ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nh * sizeof(uint32_t), 64u) : NULL;
    st.slots = slots;
    st.all_slots = all_slots;
    st.written = &written;
    at_end.slots = slots;
    at_end.all_slots = all_slots;
    at_end.written = &written;
    if (out->pcerts == NULL || out->edge_certs == NULL || out->bb_entries == NULL)
    {
        wf_b2v_error(c, 0u, 0u, "certificate metadata not recorded");
    }
    else if (!ctx_ok || st.slot == NULL || at_end.slot == NULL || (nh > 0u && home_mov_src == NULL))
    {
        wf_b2v_error(c, 0u, 0u, "verifier RA scratch OOM");
    }
    else if (out->static_alloca_bytes < c->static_bytes || out->spill_slot_count >= BUSTER_WF_B2_SLOT_NONE ||
             (int64_t)out->frame_bytes < -(int64_t)wf_b2v_slot_disp(c, slots - 1u))
    {
        wf_b2v_error(c, 0u, out->frame_bytes, "frame does not hold the static allocas and the spill slots");
    }
    else if (out->wide_bytes != c->wide_bytes || (c->wide_bytes == 0u ? out->wide_slot_count != 0u : out->wide_slot_first < slots))
    {
        wf_b2v_error(c, 0u, out->wide_slot_first, "wide spill slots of another size than the function's widest value, or numbered like the others");
    }
    else if (out->has_masks != c->masks)
    {
        wf_b2v_error(c, 0u, 0u, "K-Emit is told the wrong thing about whether the function has masks");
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
            if (nh > 0u)
            {
                memset(home_mov_src, 0xFF, (size_t)nh * sizeof(uint32_t));
            }
            c->stage = "K-RA-BB";
            wf_b2v_enter_block(c, b, &at_end);
            wf_b2v_run_block(c, b, &at_end, home_mov_src);
            c->stage = "K-RA-Edge";
        }
        for (uint32_t s = 0u; s < blk->succ_count && c->reach[b] != 0u && err->ok; s += 1u)
        {
            uint32_t ord = UINT32_MAX;
            const uint32_t succ = wf_opt_term_succ_at(fn, b, s, &ord);
            memcpy(st.reg, at_end.reg, sizeof(st.reg));
            memcpy(st.slot, at_end.slot, (size_t)all_slots * sizeof(uint32_t));
            wf_b2v_run_edge(c, b, succ, blk->succ_off + s, ord, &st, home_mov_src);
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
