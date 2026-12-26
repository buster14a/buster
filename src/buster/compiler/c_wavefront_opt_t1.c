// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loop transform T1 recognizer, report-only (#4967 T1.1, part of #5520 M3 / Track 2).
//
// T1 vectorizes a strict floating sum in a nest across the OUTER index: a lane is one outer iteration, and each
// lane's sum keeps the plain loop's order. This file only finds and classifies the candidates on B1's WfOptIr; it
// changes nothing. Entry points: wf_t1_scan_module (accumulates WfT1Census over a module) and wf_t1_shape_name.
//
// Per function with an fadd, fsub or fma (fp_funcs; the loop counts cover only those): dominators
// (wf_opt_compute_doms), natural loops from back edges (a header that dominates its latch), loop nesting, then every
// innermost loop is searched for:
//   - a register sum: a floating phi in the header whose one latch value is a chain of fadd / fsub (accumulator first)
//     / fma (accumulator last) links back to the phi, each link used once inside the loop;
//   - a memory sum: a store whose value is such a chain from a load of the same loop-invariant address.
// A sum is classified, in this order, by the first condition of #4967's list that the IR shows it fails:
//   fast    a link may be reassociated (BUSTER_WF_IR_F_FP_FAST): clang's reduction, not T1's
//   single  no enclosing loop: the "none" row (1x)
//   effect  the inner loop calls, has inline asm, a volatile or atomic access, or a store other than the sum's
//   bound   the inner trip count may depend on the outer index (condition 2)
//   stride  an operand or the result is not affine with unit stride across the outer index (condition 2: the
//           matrix-times-vector row) or is not a load
//   unit    every condition the IR can show holds; condition 1 (no overlap) stays a run-time check
// The derivative of an address with respect to one outer iteration (wf_t1_deriv) is ZERO (invariant), CONST (bytes),
// SYMBOLIC (a product with an invariant that is not a constant, as in a[i * n + k]) or UNKNOWN. Integer extensions and
// truncations pass through, as the report needs no proof of the absence of wrapping; the transform (T1.2) will.
//
// Report-only and scalar (#4967 T1.1 counts; T1.4 owns compile time once a transform exists): it is linked into
// wf_opt_b1_test only. A pass over the opcode column skips every function without a floating add (2,541 of sqlite3.c's
// 2,544); a scan of sqlite3.c takes 0.75 ms warm in a cloud container, 0.2 ms of it that pass. In the transform, the
// pass belongs in B1's emission and the loop forest is M3's loop engine's, not rebuilt here.
#pragma once

#define BUSTER_WF_T1_MAX_LOOPS 2048u
#define BUSTER_WF_T1_MAX_CHAIN 32u
#define BUSTER_WF_T1_MAX_LEAVES 64u
#define BUSTER_WF_T1_DERIV_STACK 256u

enum WfT1Shape
{
    WF_T1_SHAPE_FAST = 0,
    WF_T1_SHAPE_SINGLE = 1,
    WF_T1_SHAPE_EFFECT = 2,
    WF_T1_SHAPE_BOUND = 3,
    WF_T1_SHAPE_STRIDE = 4,
    WF_T1_SHAPE_UNIT = 5,
    WF_T1_SHAPE_COUNT = 6,
};

enum WfT1Kind
{
    WF_T1_KIND_REG = 0,
    WF_T1_KIND_MEM = 1,
    WF_T1_KIND_COUNT = 2,
};

enum WfT1Fty
{
    WF_T1_FTY_F32 = 0,
    WF_T1_FTY_F64 = 1,
    WF_T1_FTY_F80 = 2,
    WF_T1_FTY_COUNT = 3,
};

enum WfT1DerivKind
{
    WF_T1_D_ZERO = 0,
    WF_T1_D_CONST = 1,
    WF_T1_D_SYMBOLIC = 2,
    WF_T1_D_UNKNOWN = 3,
    WF_T1_D_PENDING = 4,
};

typedef struct WfT1Deriv WfT1Deriv;
struct WfT1Deriv
{
    uint32_t kind;
    int64_t c;
};

typedef struct WfT1Census WfT1Census;
struct WfT1Census
{
    uint64_t funcs;
    uint64_t fp_funcs;
    uint64_t loops;
    uint64_t innermost_loops;
    uint64_t innermost_in_nest;
    uint64_t skipped_funcs;
    uint64_t sums[WF_T1_SHAPE_COUNT][WF_T1_KIND_COUNT][WF_T1_FTY_COUNT];
    uint64_t unit_contract_off;
    bool list_candidates;
    FILE* list_out;
    const char* label;
};

typedef struct WfT1Loop WfT1Loop;
struct WfT1Loop
{
    uint32_t header;
    uint32_t parent;
    uint32_t latch_count;
    uint32_t latch;
    bool innermost;
};

typedef struct WfT1Ctx WfT1Ctx;
struct WfT1Ctx
{
    const WfOptModule* mod;
    const WfOptFunc* fn;
    WfOptDomTree dt;
    uint32_t* inst_bb;
    uint64_t* body;
    uint32_t words;
    WfT1Loop* loops;
    uint32_t loop_count;
    uint32_t* loop_of_header;
    uint32_t* stack;
    uint32_t* in_loop_uses;
    WfT1Deriv* deriv;
    uint32_t* deriv_gen;
    uint32_t gen;
    uint32_t outer;
    uint32_t inner;
};

static const char* wf_t1_shape_name(uint32_t shape)
{
    static const char* const names[WF_T1_SHAPE_COUNT] = {
        "fast",
        "single",
        "effect",
        "bound",
        "stride",
        "unit",
    };
    const char* name = "?";
    if (shape < WF_T1_SHAPE_COUNT)
    {
        name = names[shape];
    }
    return name;
}

static bool wf_t1_in_body(const WfT1Ctx* cx, uint32_t loop, uint32_t bb)
{
    bool in = false;
    if (bb < cx->fn->block_count)
    {
        in = ((cx->body[(size_t)loop * cx->words + (bb >> 6)] >> (bb & 63u)) & 1u) != 0u;
    }
    return in;
}

static bool wf_t1_val_in_loop(const WfT1Ctx* cx, uint32_t loop, uint32_t v)
{
    bool in = false;
    if (v < cx->fn->inst_count)
    {
        in = wf_t1_in_body(cx, loop, cx->inst_bb[v]);
    }
    return in;
}

// Value operands of one instruction, as wf_opt_verify reads them. Returns false for an operation whose operands this
// recognizer does not know (inline asm, va_*): a loop holding one is never a candidate.
static bool wf_t1_operands(const WfOptFunc* fn, uint32_t iid, uint32_t* out, uint32_t cap, uint32_t* out_count)
{
    bool known = true;
    uint32_t n = 0u;
    const WfOptInst* const in = &fn->insts[iid];
    const WfOptInstAux* const aux = &fn->aux[iid];
    switch (in->op)
    {
        case WF_IR_OP_NOP:
        case WF_IR_OP_PARAM:
        case WF_IR_OP_ICONST:
        case WF_IR_OP_FCONST:
        case WF_IR_OP_SYMADDR:
        case WF_IR_OP_BLOCKADDR:
        case WF_IR_OP_UNDEF:
        case WF_IR_OP_BR:
        case WF_IR_OP_UNREACHABLE:
        case WF_IR_OP_FENCE:
            break;
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
        case WF_IR_OP_FNEG:
        case WF_IR_OP_I128_LO:
        case WF_IR_OP_I128_HI:
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        case WF_IR_OP_FPTRUNC:
        case WF_IR_OP_FPEXT:
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
        case WF_IR_OP_FPTOSI:
        case WF_IR_OP_FPTOUI:
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
        case WF_IR_OP_BITCAST:
        case WF_IR_OP_LOAD:
        case WF_IR_OP_ATOMIC_LOAD:
        case WF_IR_OP_VBROADCAST:
        case WF_IR_OP_COND_BR:
        case WF_IR_OP_BR_TABLE:
        case WF_IR_OP_INDIRECT_BR:
        case WF_IR_OP_RET:
            out[n++] = in->op0;
            break;
        case WF_IR_OP_PHI2:
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_MUL:
        case WF_IR_OP_SDIV:
        case WF_IR_OP_UDIV:
        case WF_IR_OP_SREM:
        case WF_IR_OP_UREM:
        case WF_IR_OP_AND:
        case WF_IR_OP_OR:
        case WF_IR_OP_XOR:
        case WF_IR_OP_SHL:
        case WF_IR_OP_LSHR:
        case WF_IR_OP_ASHR:
        case WF_IR_OP_I128_MAKE:
        case WF_IR_OP_FADD:
        case WF_IR_OP_FSUB:
        case WF_IR_OP_FMUL:
        case WF_IR_OP_FDIV:
        case WF_IR_OP_ICMP:
        case WF_IR_OP_FCMP:
        case WF_IR_OP_PTRADD:
        case WF_IR_OP_STORE:
        case WF_IR_OP_ATOMIC_STORE:
        case WF_IR_OP_ATOMIC_RMW:
        case WF_IR_OP_VEXTRACT_LANE:
            out[n++] = in->op0;
            out[n++] = in->op1;
            break;
        case WF_IR_OP_FMA:
        case WF_IR_OP_SELECT:
        case WF_IR_OP_COPY_FWD:
        case WF_IR_OP_FILL_FWD:
        case WF_IR_OP_MEMCPY:
        case WF_IR_OP_MEMMOVE:
        case WF_IR_OP_MEMSET:
        case WF_IR_OP_ATOMIC_CAS:
        case WF_IR_OP_VINSERT_LANE:
        case WF_IR_OP_LOAD_ALIGNED_PAGE:
            out[n++] = in->op0;
            out[n++] = in->op1;
            out[n++] = in->op2;
            break;
        case WF_IR_OP_PHI:
        case WF_IR_OP_CALL:
        case WF_IR_OP_SYSCALL:
        case WF_IR_OP_CALL_IND:
        {
            const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
            const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
            const uint32_t* const arr = in->op == WF_IR_OP_PHI ? fn->phi_args : fn->call_args;
            const uint32_t arr_count = in->op == WF_IR_OP_PHI ? fn->phi_arg_count : fn->call_arg_count;
            if (in->op == WF_IR_OP_CALL_IND)
            {
                out[n++] = in->op0;
            }
            for (uint32_t k = 0u; k < cnt && off + k < arr_count && n < cap; k += 1u)
            {
                out[n++] = arr[off + k];
            }
            known = n < cap;
            break;
        }
        default:
            known = false;
            break;
    }
    *out_count = n;
    return known;
}

static bool wf_t1_is_fp(uint8_t ty)
{
    return ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64 || ty == WF_IR_TY_F80;
}

static uint32_t wf_t1_fty(uint8_t ty)
{
    uint32_t f = WF_T1_FTY_F80;
    if (ty == WF_IR_TY_F32)
    {
        f = WF_T1_FTY_F32;
    }
    else if (ty == WF_IR_TY_F64)
    {
        f = WF_T1_FTY_F64;
    }
    return f;
}

// ---------------------------------------------------------------------------
// Loops: back edges, bodies, nesting
// ---------------------------------------------------------------------------

static void wf_t1_mark_body(WfT1Ctx* cx, uint32_t loop, uint32_t latch)
{
    const WfOptFunc* const fn = cx->fn;
    uint64_t* const bits = cx->body + (size_t)loop * cx->words;
    const uint32_t h = cx->loops[loop].header;
    uint32_t sp = 0u;
    if (((bits[latch >> 6] >> (latch & 63u)) & 1u) == 0u)
    {
        bits[latch >> 6] |= UINT64_C(1) << (latch & 63u);
        cx->stack[sp++] = latch;
    }
    while (sp != 0u)
    {
        const uint32_t b = cx->stack[--sp];
        if (b != h)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
            {
                const uint32_t q = fn->preds[blk->pred_off + p];
                if (q < fn->block_count && cx->dt.rpo_num[q] != UINT32_MAX &&
                    ((bits[q >> 6] >> (q & 63u)) & 1u) == 0u)
                {
                    bits[q >> 6] |= UINT64_C(1) << (q & 63u);
                    cx->stack[sp++] = q;
                }
            }
        }
    }
}

static bool wf_t1_find_loops(WfT1Ctx* cx)
{
    const WfOptFunc* const fn = cx->fn;
    const uint32_t nb = fn->block_count;
    bool ok = true;
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        cx->loop_of_header[b] = UINT32_MAX;
    }
    for (uint32_t u = 0u; u < nb && ok; u += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[u];
        if (cx->dt.rpo_num[u] != UINT32_MAX)
        {
            for (uint32_t s = 0u; s < blk->succ_count && ok; s += 1u)
            {
                const uint32_t h = fn->succs[blk->succ_off + s];
                if (h < nb && wf_opt_dom_dominates(&cx->dt, h, u))
                {
                    uint32_t li = cx->loop_of_header[h];
                    if (li == UINT32_MAX)
                    {
                        if (cx->loop_count >= BUSTER_WF_T1_MAX_LOOPS)
                        {
                            ok = false;
                        }
                        else
                        {
                            li = cx->loop_count;
                            cx->loop_count += 1u;
                            cx->loop_of_header[h] = li;
                            cx->loops[li].header = h;
                            cx->loops[li].parent = UINT32_MAX;
                            cx->loops[li].latch_count = 0u;
                            cx->loops[li].latch = u;
                            cx->loops[li].innermost = true;
                            memset(cx->body + (size_t)li * cx->words, 0, (size_t)cx->words * sizeof(uint64_t));
                            cx->body[(size_t)li * cx->words + (h >> 6)] |= UINT64_C(1) << (h & 63u);
                        }
                    }
                    if (ok)
                    {
                        cx->loops[li].latch_count += 1u;
                        cx->loops[li].latch = u;
                        wf_t1_mark_body(cx, li, u);
                    }
                }
            }
        }
    }
    // Nesting: the parent of L is the smallest other loop whose body holds L's header; L is innermost when its body
    // holds no other header.
    for (uint32_t l = 0u; l < cx->loop_count && ok; l += 1u)
    {
        uint32_t best = UINT32_MAX;
        uint32_t best_size = UINT32_MAX;
        for (uint32_t m = 0u; m < cx->loop_count; m += 1u)
        {
            if (m != l && wf_t1_in_body(cx, m, cx->loops[l].header))
            {
                cx->loops[m].innermost = false;
                uint32_t size = 0u;
                for (uint32_t w = 0u; w < cx->words; w += 1u)
                {
                    size += (uint32_t)__builtin_popcountll(cx->body[(size_t)m * cx->words + w]);
                }
                if (size < best_size)
                {
                    best_size = size;
                    best = m;
                }
            }
        }
        cx->loops[l].parent = best;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Derivative of a value with respect to one iteration of the outer loop
// ---------------------------------------------------------------------------

static WfT1Deriv wf_t1_d(uint32_t kind, int64_t c)
{
    WfT1Deriv d;
    d.kind = kind;
    d.c = kind == WF_T1_D_CONST ? c : 0;
    if (kind == WF_T1_D_CONST && c == 0)
    {
        d.kind = WF_T1_D_ZERO;
    }
    return d;
}

static WfT1Deriv wf_t1_d_add(WfT1Deriv a, WfT1Deriv b, bool sub)
{
    WfT1Deriv r = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    if (a.kind == WF_T1_D_UNKNOWN || b.kind == WF_T1_D_UNKNOWN)
    {
        r = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    }
    else if (a.kind == WF_T1_D_SYMBOLIC || b.kind == WF_T1_D_SYMBOLIC)
    {
        r = wf_t1_d(WF_T1_D_SYMBOLIC, 0);
    }
    else
    {
        r = wf_t1_d(WF_T1_D_CONST, sub ? a.c - b.c : a.c + b.c);
    }
    return r;
}

// An integer constant, looking through the sign and zero extensions B1 wraps int literals in.
static bool wf_t1_iconst(const WfOptFunc* fn, uint32_t v, int64_t* out)
{
    bool is = false;
    uint32_t cur = v;
    for (uint32_t hop = 0u; hop < 4u && cur < fn->inst_count && (fn->insts[cur].op == WF_IR_OP_SEXT || fn->insts[cur].op == WF_IR_OP_ZEXT); hop += 1u)
    {
        cur = fn->insts[cur].op0;
    }
    if (cur < fn->inst_count && cur != v && fn->insts[cur].op == WF_IR_OP_ICONST && fn->insts[v].op == WF_IR_OP_ZEXT)
    {
        // A zero extension of a negative literal is positive: read the literal at its own width unsigned.
        const uint32_t bytes = wf_ir_type_bytes(fn->insts[cur].ty);
        const uint64_t mask = bytes >= 8u ? UINT64_MAX : ((UINT64_C(1) << (8u * bytes)) - 1u);
        *out = (int64_t)(fn->aux[cur].imm_u64 & mask);
        is = true;
    }
    else if (cur < fn->inst_count && fn->insts[cur].op == WF_IR_OP_ICONST)
    {
        uint64_t raw = fn->aux[cur].imm_u64;
        const uint32_t bytes = wf_ir_type_bytes(fn->insts[cur].ty);
        if (bytes != 0u && bytes < 8u)
        {
            const uint32_t sh = 64u - 8u * bytes;
            raw = (uint64_t)((int64_t)(raw << sh) >> sh);
        }
        *out = (int64_t)raw;
        is = true;
    }
    return is;
}

// The step of an induction phi of the given loop: its one latch value is add(phi, s) or add(s, phi) with s invariant
// in that loop. Returns the step value or BUSTER_WF_IR_VAL_NONE.
static uint32_t wf_t1_iv_step(const WfT1Ctx* cx, uint32_t loop, uint32_t phi)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t step = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const pi = &fn->insts[phi];
    const WfT1Loop* const lp = &cx->loops[loop];
    if (pi->op == WF_IR_OP_PHI2 && lp->latch_count == 1u && cx->inst_bb[phi] == lp->header)
    {
        const WfOptBlock* const hb = &fn->blocks[lp->header];
        uint32_t latch_val = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t p = 0u; p < hb->pred_count && p < 2u; p += 1u)
        {
            if (fn->preds[hb->pred_off + p] == lp->latch)
            {
                latch_val = p == 0u ? pi->op0 : pi->op1;
            }
        }
        if (latch_val < fn->inst_count)
        {
            const WfOptInst* const li = &fn->insts[latch_val];
            if (li->op == WF_IR_OP_ADD || li->op == WF_IR_OP_SUB)
            {
                uint32_t other = BUSTER_WF_IR_VAL_NONE;
                if (li->op0 == phi)
                {
                    other = li->op1;
                }
                else if (li->op1 == phi && li->op == WF_IR_OP_ADD)
                {
                    other = li->op0;
                }
                int64_t k = 0;
                if (other < fn->inst_count && (!wf_t1_val_in_loop(cx, loop, other) || wf_t1_iconst(fn, other, &k)))
                {
                    step = other;
                }
            }
        }
    }
    return step;
}

// The value of a header phi on the edge from outside its loop (the loop must have one latch and two predecessors).
static uint32_t wf_t1_phi_init(const WfT1Ctx* cx, uint32_t loop, uint32_t phi)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t init = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const pi = &fn->insts[phi];
    const WfT1Loop* const lp = &cx->loops[loop];
    const WfOptBlock* const hb = &fn->blocks[lp->header];
    if (pi->op == WF_IR_OP_PHI2 && hb->pred_count == 2u && lp->latch_count == 1u)
    {
        for (uint32_t p = 0u; p < 2u; p += 1u)
        {
            if (fn->preds[hb->pred_off + p] != lp->latch)
            {
                init = p == 0u ? pi->op0 : pi->op1;
            }
        }
    }
    return init;
}

// The derivative of a value already known without evaluating it: UNKNOWN for no value, ZERO outside the outer loop,
// the memo once evaluated in this generation (UNKNOWN while it is still pending, which is a cycle).
static bool wf_t1_deriv_known(const WfT1Ctx* cx, uint32_t v, WfT1Deriv* out)
{
    bool known = true;
    if (v >= cx->fn->inst_count)
    {
        *out = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    }
    else if (!wf_t1_val_in_loop(cx, cx->outer, v))
    {
        *out = wf_t1_d(WF_T1_D_ZERO, 0);
    }
    else if (cx->deriv_gen[v] == cx->gen)
    {
        *out = cx->deriv[v].kind == WF_T1_D_PENDING ? wf_t1_d(WF_T1_D_UNKNOWN, 0) : cx->deriv[v];
    }
    else
    {
        known = false;
    }
    return known;
}

static WfT1Deriv wf_t1_deriv_of(const WfT1Ctx* cx, uint32_t v)
{
    WfT1Deriv d = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    (void)wf_t1_deriv_known(cx, v, &d);
    return d;
}

// The values the derivative of v is computed from (at most two).
static uint32_t wf_t1_deriv_deps(const WfT1Ctx* cx, uint32_t v, uint32_t* deps)
{
    const WfOptFunc* const fn = cx->fn;
    const WfOptInst* const in = &fn->insts[v];
    uint32_t n = 0u;
    switch (in->op)
    {
        case WF_IR_OP_PHI2:
        {
            const uint32_t lh = cx->loop_of_header[cx->inst_bb[v]];
            if (lh != UINT32_MAX && lh != cx->outer && cx->loops[lh].parent == cx->outer)
            {
                const uint32_t step = wf_t1_iv_step(cx, lh, v);
                const uint32_t init = wf_t1_phi_init(cx, lh, v);
                if (step != BUSTER_WF_IR_VAL_NONE && init != BUSTER_WF_IR_VAL_NONE)
                {
                    deps[n++] = step;
                    deps[n++] = init;
                }
            }
            break;
        }
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_PTRADD:
        case WF_IR_OP_MUL:
        case WF_IR_OP_SHL:
            deps[n++] = in->op0;
            deps[n++] = in->op1;
            break;
        case WF_IR_OP_SEXT:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_BITCAST:
            deps[n++] = in->op0;
            break;
        default:
            break;
    }
    return n;
}

// The derivative of v from its dependencies' (already evaluated, or UNKNOWN).
static WfT1Deriv wf_t1_deriv_node(const WfT1Ctx* cx, uint32_t v)
{
    const WfOptFunc* const fn = cx->fn;
    const WfOptInst* const in = &fn->insts[v];
    WfT1Deriv r = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    int64_t k = 0;
    switch (in->op)
    {
        case WF_IR_OP_ICONST:
            r = wf_t1_d(WF_T1_D_ZERO, 0);
            break;
        case WF_IR_OP_PHI2:
        {
            const uint32_t lh = cx->loop_of_header[cx->inst_bb[v]];
            if (lh == cx->outer)
            {
                const uint32_t step = wf_t1_iv_step(cx, cx->outer, v);
                if (step != BUSTER_WF_IR_VAL_NONE && wf_t1_iconst(fn, step, &k))
                {
                    const uint32_t init = wf_t1_phi_init(cx, cx->outer, v);
                    const uint32_t latch_val = in->op0 == init ? in->op1 : in->op0;
                    const bool down = latch_val < fn->inst_count && fn->insts[latch_val].op == WF_IR_OP_SUB;
                    r = wf_t1_d(WF_T1_D_CONST, down ? -k : k);
                }
            }
            else
            {
                // An induction phi of a loop directly inside the outer one: at a fixed count of its own iterations it
                // moves with the outer index as its start does, when its step is invariant there.
                uint32_t deps[2];
                if (wf_t1_deriv_deps(cx, v, deps) == 2u && wf_t1_deriv_of(cx, deps[0]).kind == WF_T1_D_ZERO)
                {
                    r = wf_t1_deriv_of(cx, deps[1]);
                }
            }
            break;
        }
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_PTRADD:
            r = wf_t1_d_add(wf_t1_deriv_of(cx, in->op0), wf_t1_deriv_of(cx, in->op1), in->op == WF_IR_OP_SUB);
            break;
        case WF_IR_OP_MUL:
        {
            const WfT1Deriv a = wf_t1_deriv_of(cx, in->op0);
            const WfT1Deriv b = wf_t1_deriv_of(cx, in->op1);
            if (a.kind == WF_T1_D_ZERO && b.kind == WF_T1_D_ZERO)
            {
                r = wf_t1_d(WF_T1_D_ZERO, 0);
            }
            else if (a.kind == WF_T1_D_UNKNOWN || b.kind == WF_T1_D_UNKNOWN)
            {
                r = wf_t1_d(WF_T1_D_UNKNOWN, 0);
            }
            else if (b.kind == WF_T1_D_ZERO && wf_t1_iconst(fn, in->op1, &k))
            {
                r = a.kind == WF_T1_D_CONST ? wf_t1_d(WF_T1_D_CONST, a.c * k) : a;
            }
            else if (a.kind == WF_T1_D_ZERO && wf_t1_iconst(fn, in->op0, &k))
            {
                r = b.kind == WF_T1_D_CONST ? wf_t1_d(WF_T1_D_CONST, b.c * k) : b;
            }
            else if (a.kind == WF_T1_D_ZERO || b.kind == WF_T1_D_ZERO)
            {
                r = wf_t1_d(WF_T1_D_SYMBOLIC, 0);
            }
            break;
        }
        case WF_IR_OP_SHL:
        {
            const WfT1Deriv a = wf_t1_deriv_of(cx, in->op0);
            if (wf_t1_iconst(fn, in->op1, &k) && k >= 0 && k < 32)
            {
                r = a.kind == WF_T1_D_CONST ? wf_t1_d(WF_T1_D_CONST, a.c * ((int64_t)1 << k)) : a;
            }
            else if (a.kind == WF_T1_D_ZERO && wf_t1_deriv_of(cx, in->op1).kind == WF_T1_D_ZERO)
            {
                r = wf_t1_d(WF_T1_D_ZERO, 0);
            }
            break;
        }
        case WF_IR_OP_SEXT:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_BITCAST:
            r = wf_t1_deriv_of(cx, in->op0);
            break;
        default:
            break;
    }
    return r;
}

// Evaluates the derivative of v depth-first on an explicit stack (the engine has no recursion): a node is computed
// once every dependency is evaluated; a dependency still pending is a cycle and reads as UNKNOWN, and a dependency
// past the stack's capacity makes its dependent UNKNOWN.
static WfT1Deriv wf_t1_deriv(WfT1Ctx* cx, uint32_t v)
{
    WfT1Deriv r = wf_t1_d(WF_T1_D_UNKNOWN, 0);
    if (!wf_t1_deriv_known(cx, v, &r))
    {
        uint32_t stack[BUSTER_WF_T1_DERIV_STACK];
        uint32_t sp = 0u;
        stack[sp++] = v;
        cx->deriv[v].kind = WF_T1_D_PENDING;
        cx->deriv_gen[v] = cx->gen;
        while (sp != 0u)
        {
            const uint32_t x = stack[sp - 1u];
            uint32_t deps[2];
            const uint32_t nd = wf_t1_deriv_deps(cx, x, deps);
            bool pushed = false;
            bool overflow = false;
            for (uint32_t i = 0u; i < nd; i += 1u)
            {
                WfT1Deriv known;
                if (!wf_t1_deriv_known(cx, deps[i], &known))
                {
                    if (sp < BUSTER_WF_T1_DERIV_STACK)
                    {
                        stack[sp++] = deps[i];
                        cx->deriv[deps[i]].kind = WF_T1_D_PENDING;
                        cx->deriv_gen[deps[i]] = cx->gen;
                        pushed = true;
                    }
                    else
                    {
                        overflow = true;
                    }
                }
            }
            if (!pushed)
            {
                cx->deriv[x] = overflow ? wf_t1_d(WF_T1_D_UNKNOWN, 0) : wf_t1_deriv_node(cx, x);
                sp -= 1u;
            }
        }
        r = cx->deriv[v];
    }
    return r;
}

// ---------------------------------------------------------------------------
// Sums
// ---------------------------------------------------------------------------

// The accumulator operand of a chain link, or BUSTER_WF_IR_VAL_NONE when the instruction is no link.
static uint32_t wf_t1_link_acc(const WfOptFunc* fn, uint32_t v, uint32_t operand_slot)
{
    uint32_t acc = BUSTER_WF_IR_VAL_NONE;
    const WfOptInst* const in = &fn->insts[v];
    if (in->op == WF_IR_OP_FADD)
    {
        acc = operand_slot == 0u ? in->op0 : in->op1;
    }
    else if (in->op == WF_IR_OP_FSUB && operand_slot == 0u)
    {
        acc = in->op0;
    }
    else if (in->op == WF_IR_OP_FMA && operand_slot == 0u)
    {
        acc = in->op2;
    }
    return acc;
}

// Walks back from the latch value to the start (the phi, or the load of a memory sum) through links inside the inner
// loop. chain[] receives the links, latch value first. Returns the link count, 0 when there is no such chain.
static uint32_t wf_t1_chain(WfT1Ctx* cx, uint32_t from, uint32_t start, uint32_t* chain)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t len = 0u;
    uint32_t slot[BUSTER_WF_T1_MAX_CHAIN];
    uint32_t cur = from;
    bool done = false;
    bool found = false;
    // Depth-first over the accumulator operand choices (fadd's two operands), bounded by the chain cap.
    while (!done)
    {
        if (cur < fn->inst_count && wf_t1_val_in_loop(cx, cx->inner, cur) && len < BUSTER_WF_T1_MAX_CHAIN &&
            wf_t1_link_acc(fn, cur, 0u) != BUSTER_WF_IR_VAL_NONE && fn->insts[cur].ty == fn->insts[start].ty)
        {
            chain[len] = cur;
            slot[len] = 0u;
            len += 1u;
            cur = wf_t1_link_acc(fn, cur, 0u);
            if (cur == start)
            {
                found = true;
                done = true;
            }
        }
        else
        {
            // Backtrack to the most recent link with an untried accumulator slot.
            bool resumed = false;
            while (len != 0u && !resumed)
            {
                const uint32_t top = len - 1u;
                slot[top] += 1u;
                const uint32_t next = slot[top] < 2u ? wf_t1_link_acc(fn, chain[top], slot[top]) : BUSTER_WF_IR_VAL_NONE;
                if (next != BUSTER_WF_IR_VAL_NONE)
                {
                    cur = next;
                    resumed = true;
                    if (cur == start)
                    {
                        found = true;
                        done = true;
                    }
                }
                else
                {
                    len -= 1u;
                }
            }
            if (!resumed)
            {
                done = true;
            }
        }
    }
    return found ? len : 0u;
}

// Counts the uses of every value inside the inner loop (reset per loop through the use array).
static bool wf_t1_count_uses(WfT1Ctx* cx, uint32_t loop, bool* out_dirty, uint32_t* out_stores)
{
    const WfOptFunc* const fn = cx->fn;
    bool known = true;
    bool dirty = false;
    uint32_t stores = 0u;
    uint32_t ops[64];
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        if (wf_t1_in_body(cx, loop, b))
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = 0u; i < blk->inst_count; i += 1u)
            {
                const uint32_t iid = blk->inst_off + i;
                const WfOptInst* const in = &fn->insts[iid];
                uint32_t n = 0u;
                if (!wf_t1_operands(fn, iid, ops, 64u, &n))
                {
                    known = false;
                }
                if (in->op == WF_IR_OP_CALL || in->op == WF_IR_OP_CALL_IND || in->op == WF_IR_OP_SYSCALL ||
                    in->op == WF_IR_OP_INLINE_ASM || in->op == WF_IR_OP_X86_SYS || (in->op >= WF_IR_OP_ATOMIC_LOAD && in->op <= WF_IR_OP_FENCE) ||
                    (in->op >= WF_IR_OP_MEMCPY && in->op <= WF_IR_OP_AGG_STORE) ||
                    in->op == WF_IR_OP_COPY_FWD || in->op == WF_IR_OP_FILL_FWD ||
                    (in->flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
                {
                    dirty = true;
                }
                if (in->op == WF_IR_OP_STORE)
                {
                    stores += 1u;
                }
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    if (ops[k] < fn->inst_count)
                    {
                        cx->in_loop_uses[ops[k]] += 1u;
                    }
                }
            }
        }
    }
    *out_dirty = dirty || !known;
    *out_stores = stores;
    return known;
}

static void wf_t1_clear_uses(WfT1Ctx* cx, uint32_t loop)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t ops[64];
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        if (wf_t1_in_body(cx, loop, b))
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = 0u; i < blk->inst_count; i += 1u)
            {
                uint32_t n = 0u;
                (void)wf_t1_operands(fn, blk->inst_off + i, ops, 64u, &n);
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    if (ops[k] < fn->inst_count)
                    {
                        cx->in_loop_uses[ops[k]] = 0u;
                    }
                }
            }
        }
    }
}

// Structural equality of two address expressions made of pure integer/pointer operations, compared pair by pair on
// an explicit stack (no recursion); a pair past the stack's capacity reads as different.
static bool wf_t1_same_expr(const WfOptFunc* fn, uint32_t a, uint32_t b)
{
    uint32_t sa[BUSTER_WF_T1_MAX_LEAVES];
    uint32_t sb[BUSTER_WF_T1_MAX_LEAVES];
    uint32_t sp = 0u;
    bool same = true;
    sa[sp] = a;
    sb[sp] = b;
    sp += 1u;
    while (sp != 0u && same)
    {
        sp -= 1u;
        const uint32_t x = sa[sp];
        const uint32_t y = sb[sp];
        if (x != y)
        {
            same = false;
            if (x < fn->inst_count && y < fn->inst_count && fn->insts[x].op == fn->insts[y].op &&
                fn->insts[x].ty == fn->insts[y].ty)
            {
                const WfOptInst* const ix = &fn->insts[x];
                const WfOptInst* const iy = &fn->insts[y];
                switch (ix->op)
                {
                    case WF_IR_OP_ICONST:
                    case WF_IR_OP_SYMADDR:
                        same = fn->aux[x].imm_u64 == fn->aux[y].imm_u64 && fn->aux[x].alias_id == fn->aux[y].alias_id;
                        break;
                    case WF_IR_OP_ADD:
                    case WF_IR_OP_SUB:
                    case WF_IR_OP_MUL:
                    case WF_IR_OP_SHL:
                    case WF_IR_OP_PTRADD:
                        if (sp + 2u <= BUSTER_WF_T1_MAX_LEAVES)
                        {
                            sa[sp] = ix->op0;
                            sb[sp] = iy->op0;
                            sa[sp + 1u] = ix->op1;
                            sb[sp + 1u] = iy->op1;
                            sp += 2u;
                            same = true;
                        }
                        break;
                    case WF_IR_OP_SEXT:
                    case WF_IR_OP_ZEXT:
                    case WF_IR_OP_TRUNC:
                        if (sp < BUSTER_WF_T1_MAX_LEAVES)
                        {
                            sa[sp] = ix->op0;
                            sb[sp] = iy->op0;
                            sp += 1u;
                            same = true;
                        }
                        break;
                    default:
                        break;
                }
            }
        }
    }
    return same;
}

// Invariance in the inner loop of a pure address expression (its leaves are defined outside the loop), walked on an
// explicit stack (no recursion); an expression past the stack's capacity reads as variant.
static bool wf_t1_invariant(const WfT1Ctx* cx, uint32_t v)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t stack[BUSTER_WF_T1_MAX_LEAVES];
    uint32_t sp = 0u;
    bool inv = true;
    stack[sp++] = v;
    while (sp != 0u && inv)
    {
        const uint32_t x = stack[--sp];
        inv = false;
        if (x < fn->inst_count)
        {
            const WfOptInst* const in = &fn->insts[x];
            if (!wf_t1_val_in_loop(cx, cx->inner, x) || in->op == WF_IR_OP_ICONST || in->op == WF_IR_OP_SYMADDR)
            {
                inv = true;
            }
            else if ((in->op == WF_IR_OP_ADD || in->op == WF_IR_OP_SUB || in->op == WF_IR_OP_MUL ||
                      in->op == WF_IR_OP_SHL || in->op == WF_IR_OP_PTRADD) && sp + 2u <= BUSTER_WF_T1_MAX_LEAVES)
            {
                stack[sp++] = in->op0;
                stack[sp++] = in->op1;
                inv = true;
            }
            else if ((in->op == WF_IR_OP_SEXT || in->op == WF_IR_OP_ZEXT || in->op == WF_IR_OP_TRUNC) &&
                     sp < BUSTER_WF_T1_MAX_LEAVES)
            {
                stack[sp++] = in->op0;
                inv = true;
            }
        }
    }
    return inv;
}

// Condition 2's trip count: the inner loop leaves from one block, on a compare of one of its induction phis (or its
// latch value) with a bound, and the bound and the phi's start move alike with the outer index (both invariant, or
// both by the same constant, as in for (j = i; j < i + taps; ...)).
static bool wf_t1_trip_count_uniform(WfT1Ctx* cx)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t exiting = UINT32_MAX;
    uint32_t exits = 0u;
    bool uniform = false;
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        if (wf_t1_in_body(cx, cx->inner, b))
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
            {
                if (!wf_t1_in_body(cx, cx->inner, fn->succs[blk->succ_off + s]))
                {
                    exits += 1u;
                    exiting = b;
                }
            }
        }
    }
    if (exits == 1u)
    {
        const WfOptBlock* const eb = &fn->blocks[exiting];
        const uint32_t term = eb->inst_off + eb->inst_count - 1u;
        const WfOptInst* const ti = &fn->insts[term];
        if (eb->inst_count != 0u && ti->op == WF_IR_OP_COND_BR && ti->op0 < fn->inst_count &&
            fn->insts[ti->op0].op == WF_IR_OP_ICMP)
        {
            const WfOptInst* const cmp = &fn->insts[ti->op0];
            for (uint32_t side = 0u; side < 2u && !uniform; side += 1u)
            {
                uint32_t iv = side == 0u ? cmp->op0 : cmp->op1;
                const uint32_t bound = side == 0u ? cmp->op1 : cmp->op0;
                // The compare may read the incremented value: step back to its phi.
                if (iv < fn->inst_count && fn->insts[iv].op == WF_IR_OP_ADD && wf_t1_val_in_loop(cx, cx->inner, iv))
                {
                    const uint32_t a = fn->insts[iv].op0;
                    const uint32_t c = fn->insts[iv].op1;
                    iv = a < fn->inst_count && cx->inst_bb[a] == cx->loops[cx->inner].header ? a : c;
                }
                if (iv < fn->inst_count && fn->insts[iv].op == WF_IR_OP_PHI2 &&
                    cx->inst_bb[iv] == cx->loops[cx->inner].header && wf_t1_iv_step(cx, cx->inner, iv) != BUSTER_WF_IR_VAL_NONE)
                {
                    const uint32_t init = wf_t1_phi_init(cx, cx->inner, iv);
                    const uint32_t step = wf_t1_iv_step(cx, cx->inner, iv);
                    const WfT1Deriv di = wf_t1_deriv(cx, init);
                    const WfT1Deriv db = wf_t1_deriv(cx, bound);
                    const WfT1Deriv ds = wf_t1_deriv(cx, step);
                    uniform = init != BUSTER_WF_IR_VAL_NONE && ds.kind == WF_T1_D_ZERO &&
                              (di.kind == WF_T1_D_ZERO || di.kind == WF_T1_D_CONST) && di.kind == db.kind && di.c == db.c;
                }
            }
        }
    }
    return uniform;
}

// Condition 2's operands: every leaf of the non-accumulator operands of the chain is either invariant in the outer
// loop or a load whose address moves by exactly its element size per outer iteration.
static bool wf_t1_operands_unit(WfT1Ctx* cx, const uint32_t* chain, uint32_t len, uint32_t start)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t work[BUSTER_WF_T1_MAX_LEAVES];
    uint32_t wn = 0u;
    bool unit = true;
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        const uint32_t next = i + 1u < len ? chain[i + 1u] : start;
        uint32_t ops[3];
        uint32_t n = 0u;
        bool skipped = false;
        (void)wf_t1_operands(fn, chain[i], ops, 3u, &n);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            // Skip the accumulator operand once (s + s keeps the second as an operand).
            if (ops[k] == next && !skipped)
            {
                skipped = true;
            }
            else if (wn < BUSTER_WF_T1_MAX_LEAVES)
            {
                work[wn++] = ops[k];
            }
            else
            {
                unit = false;
            }
        }
    }
    while (wn != 0u && unit)
    {
        const uint32_t v = work[--wn];
        const WfT1Deriv d = wf_t1_deriv(cx, v);
        if (d.kind == WF_T1_D_ZERO)
        {
            // Invariant across the outer loop: a broadcast operand.
        }
        else if (v < fn->inst_count && fn->insts[v].op == WF_IR_OP_LOAD)
        {
            const WfT1Deriv da = wf_t1_deriv(cx, fn->insts[v].op0);
            // The same element for every lane (a broadcast) or the next element for the next lane.
            unit = da.kind == WF_T1_D_ZERO || (da.kind == WF_T1_D_CONST && da.c == (int64_t)wf_ir_type_bytes(fn->insts[v].ty));
        }
        else if (v < fn->inst_count && (fn->insts[v].op == WF_IR_OP_FMUL || fn->insts[v].op == WF_IR_OP_FADD ||
                                        fn->insts[v].op == WF_IR_OP_FSUB || fn->insts[v].op == WF_IR_OP_FNEG ||
                                        fn->insts[v].op == WF_IR_OP_FPEXT || fn->insts[v].op == WF_IR_OP_FPTRUNC) &&
                 wf_t1_val_in_loop(cx, cx->inner, v))
        {
            uint32_t ops[3];
            uint32_t n = 0u;
            (void)wf_t1_operands(fn, v, ops, 3u, &n);
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                if (wn < BUSTER_WF_T1_MAX_LEAVES)
                {
                    work[wn++] = ops[k];
                }
                else
                {
                    unit = false;
                }
            }
        }
        else
        {
            unit = false;
        }
    }
    return unit;
}

static bool wf_t1_strict(const WfOptFunc* fn, const uint32_t* chain, uint32_t len, bool* out_contract_off)
{
    bool strict = true;
    bool off = true;
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        const uint16_t flags = fn->insts[chain[i]].flags;
        if ((flags & BUSTER_WF_IR_F_FP_FAST) != 0u)
        {
            strict = false;
        }
        if (wf_ir_get_fp_contract(flags) != (BUSTER_WF_IR_F_FP_CONTRACT_OFF >> BUSTER_WF_IR_F_FP_CONTRACT_SHIFT))
        {
            off = false;
        }
    }
    *out_contract_off = off;
    return strict;
}

static void wf_t1_record(WfT1Ctx* cx, WfT1Census* cen, uint32_t shape, uint32_t kind, uint8_t ty, bool contract_off)
{
    cen->sums[shape][kind][wf_t1_fty(ty)] += 1u;
    if (shape == WF_T1_SHAPE_UNIT && contract_off)
    {
        cen->unit_contract_off += 1u;
    }
    if (cen->list_candidates && cen->list_out != NULL)
    {
        const WfOptSymbol* const sym = &cx->mod->syms[cx->fn->sym_id];
        fprintf(cen->list_out, "t1-sum\t%s\t%.*s\t%s\t%s\t%s\n", cen->label != NULL ? cen->label : "-",
                (int)sym->name_len, cx->mod->str_pool + sym->name_off, wf_t1_shape_name(shape),
                kind == WF_T1_KIND_REG ? "reg" : "mem", ty == WF_IR_TY_F32 ? "f32" : (ty == WF_IR_TY_F64 ? "f64" : "f80"));
    }
}

// Classifies one sum whose chain[0..len) runs from its latch value back to start; result_addr is the store address of
// the sum's result (inside the inner loop for a memory sum, after it for a register sum) or NONE.
static uint32_t wf_t1_classify(WfT1Ctx* cx, const uint32_t* chain, uint32_t len, uint32_t start, uint32_t result_addr,
                               bool dirty, bool strict)
{
    uint32_t shape = WF_T1_SHAPE_UNIT;
    if (!strict)
    {
        shape = WF_T1_SHAPE_FAST;
    }
    else if (cx->outer == UINT32_MAX)
    {
        shape = WF_T1_SHAPE_SINGLE;
    }
    else if (dirty)
    {
        shape = WF_T1_SHAPE_EFFECT;
    }
    else
    {
        cx->gen += 1u;
        if (!wf_t1_trip_count_uniform(cx))
        {
            shape = WF_T1_SHAPE_BOUND;
        }
        else
        {
            const uint8_t ty = cx->fn->insts[chain[0]].ty;
            const WfT1Deriv dr = wf_t1_deriv(cx, result_addr);
            const bool result_unit = result_addr != BUSTER_WF_IR_VAL_NONE && dr.kind == WF_T1_D_CONST &&
                                     dr.c == (int64_t)wf_ir_type_bytes(ty);
            if (!result_unit || !wf_t1_operands_unit(cx, chain, len, start))
            {
                shape = WF_T1_SHAPE_STRIDE;
            }
        }
    }
    return shape;
}

// The store of a register sum's result: the one store after the inner loop, inside the outer loop, of the phi or of
// the latch value (B1 stores the phi from the exit block).
static uint32_t wf_t1_result_store_addr(const WfT1Ctx* cx, uint32_t phi, uint32_t latch_val)
{
    const WfOptFunc* const fn = cx->fn;
    uint32_t addr = BUSTER_WF_IR_VAL_NONE;
    uint32_t found = 0u;
    if (cx->outer != UINT32_MAX)
    {
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            if (wf_t1_in_body(cx, cx->outer, b) && !wf_t1_in_body(cx, cx->inner, b))
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = 0u; i < blk->inst_count; i += 1u)
                {
                    const WfOptInst* const in = &fn->insts[blk->inst_off + i];
                    if (in->op == WF_IR_OP_STORE && (in->op1 == phi || in->op1 == latch_val))
                    {
                        addr = in->op0;
                        found += 1u;
                    }
                }
            }
        }
    }
    return found == 1u ? addr : BUSTER_WF_IR_VAL_NONE;
}

static void wf_t1_scan_innermost(WfT1Ctx* cx, WfT1Census* cen, uint32_t loop)
{
    const WfOptFunc* const fn = cx->fn;
    const WfT1Loop* const lp = &cx->loops[loop];
    const WfOptBlock* const hb = &fn->blocks[lp->header];
    uint32_t chain[BUSTER_WF_T1_MAX_CHAIN];
    bool dirty = false;
    uint32_t stores = 0u;
    cx->inner = loop;
    cx->outer = lp->parent;
    (void)wf_t1_count_uses(cx, loop, &dirty, &stores);
    // Register sums.
    if (lp->latch_count == 1u && hb->pred_count == 2u)
    {
        for (uint32_t k = 0u; k < hb->phi_count; k += 1u)
        {
            const uint32_t phi = hb->inst_off + k;
            const WfOptInst* const pi = &fn->insts[phi];
            if (pi->op == WF_IR_OP_PHI2 && wf_t1_is_fp(pi->ty))
            {
                const uint32_t latch_val = fn->preds[hb->pred_off] == lp->latch ? pi->op0 : pi->op1;
                const uint32_t len = wf_t1_chain(cx, latch_val, phi, chain);
                bool single_use = len != 0u && cx->in_loop_uses[phi] == 1u;
                for (uint32_t i = 1u; i < len; i += 1u)
                {
                    single_use = single_use && cx->in_loop_uses[chain[i]] == 1u;
                }
                // The latch value is read by the phi alone (its in-loop use is the phi's edge operand).
                single_use = single_use && cx->in_loop_uses[latch_val] == 1u;
                if (single_use)
                {
                    bool contract_off = false;
                    const bool strict = wf_t1_strict(fn, chain, len, &contract_off);
                    const uint32_t addr = wf_t1_result_store_addr(cx, phi, latch_val);
                    const uint32_t shape = wf_t1_classify(cx, chain, len, phi, addr, dirty || stores != 0u, strict);
                    wf_t1_record(cx, cen, shape, WF_T1_KIND_REG, pi->ty, contract_off);
                }
            }
        }
    }
    // Memory sums: store A, chain(load A') with A and A' the same loop-invariant address.
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        if (wf_t1_in_body(cx, loop, b))
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = 0u; i < blk->inst_count; i += 1u)
            {
                const WfOptInst* const st = &fn->insts[blk->inst_off + i];
                if (st->op == WF_IR_OP_STORE && st->op1 < fn->inst_count && wf_t1_is_fp(fn->insts[st->op1].ty) &&
                    (st->flags & BUSTER_WF_IR_F_VOLATILE) == 0u && wf_t1_invariant(cx, st->op0))
                {
                    // Find the load the chain starts from: the deepest accumulator operand.
                    uint32_t cur = st->op1;
                    uint32_t start = BUSTER_WF_IR_VAL_NONE;
                    for (uint32_t step = 0u; step < BUSTER_WF_T1_MAX_CHAIN && cur < fn->inst_count &&
                                             start == BUSTER_WF_IR_VAL_NONE; step += 1u)
                    {
                        const WfOptInst* const ci = &fn->insts[cur];
                        if (ci->op == WF_IR_OP_LOAD && wf_t1_same_expr(fn, ci->op0, st->op0))
                        {
                            start = cur;
                        }
                        else if (ci->op == WF_IR_OP_FADD && ci->op1 < fn->inst_count &&
                                 fn->insts[ci->op1].op == WF_IR_OP_LOAD && wf_t1_same_expr(fn, fn->insts[ci->op1].op0, st->op0))
                        {
                            cur = ci->op1;
                        }
                        else
                        {
                            cur = wf_t1_link_acc(fn, cur, 0u);
                        }
                    }
                    const uint32_t len = start != BUSTER_WF_IR_VAL_NONE ? wf_t1_chain(cx, st->op1, start, chain) : 0u;
                    bool single_use = len != 0u && cx->in_loop_uses[start] == 1u;
                    for (uint32_t c = 0u; c < len; c += 1u)
                    {
                        single_use = single_use && cx->in_loop_uses[chain[c]] == 1u;
                    }
                    if (single_use)
                    {
                        bool contract_off = false;
                        const bool strict = wf_t1_strict(fn, chain, len, &contract_off);
                        const uint32_t shape = wf_t1_classify(cx, chain, len, start, st->op0, dirty || stores != 1u, strict);
                        wf_t1_record(cx, cen, shape, WF_T1_KIND_MEM, fn->insts[st->op1].ty, contract_off);
                    }
                }
            }
        }
    }
    wf_t1_clear_uses(cx, loop);
}

// Scans one function. scratch is reset to its entry mark on return.
static void wf_t1_scan_func(WfOptIrArena* scratch, const WfOptModule* mod, uint32_t fi, WfT1Census* cen)
{
    const WfOptFunc* fn = &mod->funcs[fi];
    const size_t mark = scratch->used;
    WfT1Ctx cx;
    memset(&cx, 0, sizeof(cx));
    cx.mod = mod;
    cx.fn = fn;
    cen->funcs += 1u;
    const uint32_t nb = fn->block_count;
    uint32_t ni = fn->inst_count;
    // Only a function with a floating add can hold a sum: one pass over the opcode column skips the rest (sqlite3.c's
    // 2,544 functions cost 5.7 ms with dominators and loops for all of them, in the container).
    uint32_t fp_links = 0u;
    for (uint32_t i = 0u; i < ni && (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u; i += 1u)
    {
        const uint8_t op = fn->insts[i].op;
        fp_links += (op == WF_IR_OP_FADD || op == WF_IR_OP_FSUB || op == WF_IR_OP_FMA) ? 1u : 0u;
    }
    if (nb != 0u && fp_links != 0u)
    {
        cen->fp_funcs += 1u;
        WfOptFunc ssa_fn;
        bool ssa_ok = true;
        if (fn->home_count > 0u)
        {
            ssa_ok = wf_opt_homes_to_ssa(scratch, fn, &ssa_fn);
            if (ssa_ok)
            {
                fn = &ssa_fn;
                cx.fn = fn;
                ni = fn->inst_count;
            }
        }
        cx.words = (nb + 63u) / 64u;
        cx.inst_bb = ssa_ok ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)ni * sizeof(uint32_t), 64u) : NULL;
        cx.loops = ssa_ok ? (WfT1Loop*)wf_opt_ir_arena_alloc(scratch, (size_t)BUSTER_WF_T1_MAX_LOOPS * sizeof(WfT1Loop), 64u)
                          : NULL;
        cx.loop_of_header = ssa_ok ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u) : NULL;
        cx.stack = ssa_ok ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(nb + 1u) * sizeof(uint32_t), 64u) : NULL;
        cx.in_loop_uses = ssa_ok ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)ni * sizeof(uint32_t), 64u) : NULL;
        cx.deriv = ssa_ok ? (WfT1Deriv*)wf_opt_ir_arena_alloc(scratch, (size_t)ni * sizeof(WfT1Deriv), 64u) : NULL;
        cx.deriv_gen = ssa_ok ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)ni * sizeof(uint32_t), 64u) : NULL;
        const bool alloc_ok = cx.inst_bb != NULL && cx.loops != NULL && cx.loop_of_header != NULL && cx.stack != NULL &&
                              cx.in_loop_uses != NULL && cx.deriv != NULL && cx.deriv_gen != NULL;
        // Loop bodies are allocated after the loops are counted would need two passes; bound them instead.
        const size_t body_words = (size_t)BUSTER_WF_T1_MAX_LOOPS * cx.words;
        cx.body = alloc_ok ? (uint64_t*)wf_opt_ir_arena_alloc(scratch, body_words * sizeof(uint64_t), 64u) : NULL;
        if (cx.body != NULL && wf_opt_compute_doms(scratch, fn, &cx.dt))
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = 0u; i < blk->inst_count; i += 1u)
                {
                    cx.inst_bb[blk->inst_off + i] = b;
                }
            }
            if (wf_t1_find_loops(&cx))
            {
                cen->loops += cx.loop_count;
                for (uint32_t l = 0u; l < cx.loop_count; l += 1u)
                {
                    if (cx.loops[l].innermost)
                    {
                        cen->innermost_loops += 1u;
                        cen->innermost_in_nest += cx.loops[l].parent != UINT32_MAX ? 1u : 0u;
                        wf_t1_scan_innermost(&cx, cen, l);
                    }
                }
            }
            else
            {
                cen->skipped_funcs += 1u;
            }
        }
        else
        {
            cen->skipped_funcs += 1u;
        }
    }
    scratch->used = mark;
}

static void wf_t1_scan_module(WfOptIrArena* scratch, const WfOptModule* mod, WfT1Census* cen)
{
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        wf_t1_scan_func(scratch, mod, fi, cen);
    }
}

static void wf_t1_census_add(WfT1Census* dst, const WfT1Census* src)
{
    dst->funcs += src->funcs;
    dst->fp_funcs += src->fp_funcs;
    dst->loops += src->loops;
    dst->innermost_loops += src->innermost_loops;
    dst->innermost_in_nest += src->innermost_in_nest;
    dst->skipped_funcs += src->skipped_funcs;
    dst->unit_contract_off += src->unit_contract_off;
    for (uint32_t s = 0u; s < WF_T1_SHAPE_COUNT; s += 1u)
    {
        for (uint32_t k = 0u; k < WF_T1_KIND_COUNT; k += 1u)
        {
            for (uint32_t t = 0u; t < WF_T1_FTY_COUNT; t += 1u)
            {
                dst->sums[s][k][t] += src->sums[s][k][t];
            }
        }
    }
}

static uint64_t wf_t1_shape_total(const WfT1Census* cen, uint32_t shape)
{
    uint64_t total = 0u;
    for (uint32_t k = 0u; k < WF_T1_KIND_COUNT; k += 1u)
    {
        for (uint32_t t = 0u; t < WF_T1_FTY_COUNT; t += 1u)
        {
            total += cen->sums[shape][k][t];
        }
    }
    return total;
}

static void wf_t1_print_census(FILE* out, const char* label, const WfT1Census* cen)
{
    fprintf(out, "[t1 %s] funcs=%llu fp_funcs=%llu loops=%llu innermost=%llu in_nest=%llu skipped_funcs=%llu sums:", label,
            (unsigned long long)cen->funcs, (unsigned long long)cen->fp_funcs, (unsigned long long)cen->loops, (unsigned long long)cen->innermost_loops,
            (unsigned long long)cen->innermost_in_nest, (unsigned long long)cen->skipped_funcs);
    for (uint32_t s = 0u; s < WF_T1_SHAPE_COUNT; s += 1u)
    {
        fprintf(out, " %s=%llu", wf_t1_shape_name(s), (unsigned long long)wf_t1_shape_total(cen, s));
    }
    fprintf(out, " (unit: reg f32=%llu f64=%llu f80=%llu mem f32=%llu f64=%llu f80=%llu contract_off=%llu)\n",
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_REG][WF_T1_FTY_F32],
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_REG][WF_T1_FTY_F64],
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_REG][WF_T1_FTY_F80],
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_MEM][WF_T1_FTY_F32],
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_MEM][WF_T1_FTY_F64],
            (unsigned long long)cen->sums[WF_T1_SHAPE_UNIT][WF_T1_KIND_MEM][WF_T1_FTY_F80],
            (unsigned long long)cen->unit_contract_off);
}
