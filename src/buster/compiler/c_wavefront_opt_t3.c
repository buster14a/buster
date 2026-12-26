// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path, loop transform T3 (#4969, part of #5520): early-exit scans, milestone T3.1.
//
// A report-only recognizer over WfOptIr as B1 builds it (c_wavefront_opt_b1_sink.c). It changes nothing; the
// harness that includes it (tools/wavefront/wf_opt_b1_test.c --t3-report) counts what T3.2's transform could take.
// It is not on any compile path, so it is plain scalar code: T3.4 gates the compile-time cost of the transform.
//
// A scan is an innermost natural loop that:
//   - is entered by one edge from outside and closed by one back edge, and carries one header phi, its induction
//     variable (IV): an index stepping by one element or a pointer stepping by the element size;
//   - loads only the element at the IV (one stream), or a table indexed by that element (T4's form);
//   - stores nothing, calls nothing, has no volatile or atomic access and no division that can trap (#4969 condition 3);
//   - branches only on the element against loop invariants and on the IV against a bound;
//   - has at least one exit that depends on the element (otherwise it is a counted loop);
//   - leaves only the IV (or its next value) live after the loop (condition 5).
// Conditions 1, 2 and 4 (page-safe blocks, alignment of the pointer, no sanitizer) are T3.2's to check.
//
// Layout: wf_t3_dominators (RPO + Cooper-Harvey-Kennedy idoms), wf_t3_loops (back edges, natural loop bodies,
// innermost test), wf_t3_classify_loop (value kinds in RPO, verdict, predicate form), wf_t3_census_module (the walk
// and the report rows). Predicate forms follow the issue's order: equality with one value, a set of equalities,
// ranges (relational compares or arithmetic on the element), a table of classes (T4).

#include <stdio.h>

enum WfT3Verdict
{
    WF_T3_SCAN = 0,
    WF_T3_REFUSE_LATCH = 1,
    WF_T3_REFUSE_PHI = 2,
    WF_T3_REFUSE_STEP = 3,
    WF_T3_REFUSE_EFFECT = 4,
    WF_T3_REFUSE_SWITCH = 5,
    WF_T3_REFUSE_STREAM = 6,
    WF_T3_REFUSE_ELEM = 7,
    WF_T3_REFUSE_COND = 8,
    WF_T3_REFUSE_COUNTED = 9,
    WF_T3_REFUSE_LIVE_OUT = 10,
    WF_T3_REFUSE_CALL = 11,
    WF_T3_VERDICT_COUNT = 12,
};

enum WfT3Form
{
    WF_T3_FORM_EQ = 0,
    WF_T3_FORM_EQ_SET = 1,
    WF_T3_FORM_RANGE = 2,
    WF_T3_FORM_TABLE = 3,
    WF_T3_FORM_COUNT = 4,
};

enum WfT3Kind
{
    WF_T3_K_NONE = 0,
    WF_T3_K_INV = 1,
    WF_T3_K_IV = 2,
    WF_T3_K_IV_NEXT = 3,
    WF_T3_K_IV_SCALED = 4,
    WF_T3_K_ADDR = 5,
    WF_T3_K_TADDR = 6,
    WF_T3_K_ELEM = 7,
    WF_T3_K_BOOL = 8,
    WF_T3_K_SEC = 9,
    WF_T3_K_BAD = 10,
};

// Flags of an element value and of a predicate (WfT3Kind ELEM / BOOL).
#define BUSTER_WF_T3_F_ARITH UINT8_C(0x01)
#define BUSTER_WF_T3_F_TABLE UINT8_C(0x02)
#define BUSTER_WF_T3_F_BOUND UINT8_C(0x04)
#define BUSTER_WF_T3_F_DATA UINT8_C(0x08)

#define BUSTER_WF_T3_ELEM_BUCKETS 4u
#define BUSTER_WF_T3_NAME_MAX 64u
#define BUSTER_WF_T3_SEC_MAX 8u

static const char* const wf_t3_verdict_names[WF_T3_VERDICT_COUNT] = {
    "scan",
    "latch",
    "phi",
    "step",
    "effect",
    "switch",
    "stream",
    "elem",
    "cond",
    "counted",
    "live_out",
    "call",
};

static const char* const wf_t3_form_names[WF_T3_FORM_COUNT] = {
    "eq",
    "eq_set",
    "range",
    "table",
};

typedef struct WfT3Loop WfT3Loop;
struct WfT3Loop
{
    uint32_t header;
    uint32_t ordinal;
    uint32_t block_count;
    uint8_t verdict;
    uint8_t form;
    uint8_t elem_size;
    uint8_t pointer_iv;
    uint8_t bounded;
    uint8_t secondary;
    uint8_t pad0[2];
    uint32_t eq_leaves;
    uint32_t range_leaves;
    uint32_t table_leaves;
};

typedef struct WfT3Census WfT3Census;
struct WfT3Census
{
    uint64_t units;
    uint64_t functions;
    uint64_t irreducible_functions;
    uint64_t loops;
    uint64_t innermost;
    uint64_t verdicts[WF_T3_VERDICT_COUNT];
    // scans[form][bounded][log2 element size]
    uint64_t scans[WF_T3_FORM_COUNT][2][BUSTER_WF_T3_ELEM_BUCKETS];
};

typedef struct WfT3Work WfT3Work;
struct WfT3Work
{
    WfOptIrArena arena;
    uint32_t* rpo_order;
    uint32_t* rpo_num;
    uint32_t* idom;
    uint32_t* stack;
    uint32_t* stack_succ;
    uint32_t* loop_stamp;
    uint32_t* header_of;
    uint32_t* inst_block;
    uint8_t* kind;
    uint8_t* flags;
    uint32_t* scale;
    uint32_t* queue;
    uint32_t* body;
    uint32_t* uses;
    uint32_t stamp;
};

static bool wf_t3_work_init(WfT3Work* work)
{
    memset(work, 0, sizeof(*work));
    return wf_opt_ir_arena_init(&work->arena, UINT64_C(256) << 20);
}

static void wf_t3_work_destroy(WfT3Work* work)
{
    wf_opt_ir_arena_destroy(&work->arena);
    memset(work, 0, sizeof(*work));
}

// Per-function scratch from one arena, reset per function by caller: every table is fully written before it is read.
static bool wf_t3_work_reserve(WfT3Work* work, uint32_t blocks, uint32_t insts)
{
    const size_t nb = (size_t)blocks + 1u;
    const size_t ni = (size_t)insts + 1u;
    work->rpo_order = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->rpo_num = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->idom = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->stack = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->stack_succ = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->loop_stamp = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, nb * 4u, 64u);
    work->header_of = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->queue = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->body = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, nb * 4u, 64u);
    work->inst_block = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, ni * 4u, 64u);
    work->kind = (uint8_t*)wf_opt_ir_arena_alloc(&work->arena, ni, 64u);
    work->flags = (uint8_t*)wf_opt_ir_arena_alloc(&work->arena, ni, 64u);
    work->scale = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, ni * 4u, 64u);
    work->uses = (uint32_t*)wf_opt_ir_arena_zalloc(&work->arena, ni * 4u, 64u);
    work->stamp = 0u;
    return work->rpo_order != NULL && work->rpo_num != NULL && work->idom != NULL && work->stack != NULL &&
           work->stack_succ != NULL && work->loop_stamp != NULL && work->header_of != NULL && work->queue != NULL &&
           work->body != NULL && work->inst_block != NULL && work->kind != NULL && work->flags != NULL &&
           work->scale != NULL && work->uses != NULL;
}

static void wf_t3_use(const WfOptFunc* fn, WfT3Work* work, uint32_t v)
{
    if (v < fn->inst_count)
    {
        work->uses[v] += 1u;
    }
}

// Use counts of every value: B1 builds SSA without pruning, so a header can carry a phi nothing reads (a block-scoped
// variable's previous value), which must not count as loop-carried state. Operand fields follow wf_ir_op_remap_tbl
// (c_wavefront_opt_ir.c); phi and call operands live in phi_args and call_args.
static void wf_t3_count_uses(const WfOptFunc* fn, WfT3Work* work)
{
    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
    {
        const WfOptInst* const in = &fn->insts[i];
        const uint8_t rm = wf_ir_op_remap_tbl[in->op < WF_IR_OP_COUNT ? in->op : 0u];
        if (in->op == WF_IR_OP_PHI2)
        {
            wf_t3_use(fn, work, in->op0);
            wf_t3_use(fn, work, in->op1);
        }
        else if (in->op == WF_IR_OP_PHI || (rm & 0x08u) != 0u || in->op == WF_IR_OP_CALL_IND)
        {
            const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
            const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
            const uint32_t* const args = in->op == WF_IR_OP_PHI ? fn->phi_args : fn->call_args;
            const uint32_t total = in->op == WF_IR_OP_PHI ? fn->phi_arg_count : fn->call_arg_count;
            if (in->op == WF_IR_OP_CALL_IND)
            {
                wf_t3_use(fn, work, in->op0);
            }
            for (uint32_t a = 0u; a < cnt && off + a < total; a += 1u)
            {
                wf_t3_use(fn, work, args[off + a]);
            }
        }
        else
        {
            if ((rm & 0x01u) != 0u)
            {
                wf_t3_use(fn, work, in->op0);
            }
            if ((rm & 0x02u) != 0u)
            {
                wf_t3_use(fn, work, in->op1);
                wf_t3_use(fn, work, in->op2);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// wf_t3_dominators: iterative DFS reverse postorder from bb0, then Cooper-Harvey-Kennedy idoms.
// ---------------------------------------------------------------------------

static uint32_t wf_t3_intersect(const WfT3Work* work, uint32_t a, uint32_t b)
{
    uint32_t x = a;
    uint32_t y = b;
    while (x != y)
    {
        while (work->rpo_num[x] > work->rpo_num[y])
        {
            x = work->idom[x];
        }
        while (work->rpo_num[y] > work->rpo_num[x])
        {
            y = work->idom[y];
        }
    }
    return x;
}

static uint32_t wf_t3_dominators(const WfOptFunc* fn, WfT3Work* work)
{
    const uint32_t nb = fn->block_count;
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        work->rpo_num[b] = UINT32_MAX;
        work->idom[b] = UINT32_MAX;
        work->header_of[b] = UINT32_MAX;
    }
    // Postorder by an explicit stack; rpo_num doubles as the visited mark (UINT32_MAX - 1 while on the stack).
    uint32_t post = 0u;
    uint32_t top = 0u;
    if (nb != 0u)
    {
        work->stack[0] = 0u;
        work->stack_succ[0] = 0u;
        work->rpo_num[0] = UINT32_MAX - 1u;
        top = 1u;
    }
    while (top != 0u)
    {
        const uint32_t b = work->stack[top - 1u];
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t s = work->stack_succ[top - 1u];
        if (s < blk->succ_count)
        {
            work->stack_succ[top - 1u] = s + 1u;
            const uint32_t d = fn->succs[blk->succ_off + s];
            if (d < nb && work->rpo_num[d] == UINT32_MAX)
            {
                work->rpo_num[d] = UINT32_MAX - 1u;
                work->stack[top] = d;
                work->stack_succ[top] = 0u;
                top += 1u;
            }
        }
        else
        {
            work->rpo_order[post] = b;
            post += 1u;
            top -= 1u;
        }
    }
    // Reverse the postorder in place and number it.
    for (uint32_t i = 0u; i < post / 2u; i += 1u)
    {
        const uint32_t t = work->rpo_order[i];
        work->rpo_order[i] = work->rpo_order[post - 1u - i];
        work->rpo_order[post - 1u - i] = t;
    }
    for (uint32_t i = 0u; i < post; i += 1u)
    {
        work->rpo_num[work->rpo_order[i]] = i;
    }
    if (post != 0u)
    {
        work->idom[work->rpo_order[0]] = work->rpo_order[0];
    }
    bool changed = post != 0u;
    while (changed)
    {
        changed = false;
        for (uint32_t i = 1u; i < post; i += 1u)
        {
            const uint32_t b = work->rpo_order[i];
            const WfOptBlock* const blk = &fn->blocks[b];
            uint32_t nd = UINT32_MAX;
            for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
            {
                const uint32_t q = fn->preds[blk->pred_off + p];
                if (q < nb && work->rpo_num[q] < post && work->idom[q] != UINT32_MAX)
                {
                    nd = nd == UINT32_MAX ? q : wf_t3_intersect(work, q, nd);
                }
            }
            if (nd != work->idom[b])
            {
                work->idom[b] = nd;
                changed = true;
            }
        }
    }
    return post;
}

static bool wf_t3_dominates(const WfT3Work* work, uint32_t a, uint32_t b)
{
    uint32_t x = b;
    while (x != a && work->rpo_num[x] > work->rpo_num[a] && work->idom[x] != x)
    {
        x = work->idom[x];
    }
    return x == a;
}

// ---------------------------------------------------------------------------
// Constants and operand access.
// ---------------------------------------------------------------------------

static uint32_t wf_t3_type_bytes(uint8_t ty)
{
    uint32_t bytes = 0u;
    switch (ty)
    {
        case WF_IR_TY_I8:
            bytes = 1u;
            break;
        case WF_IR_TY_I16:
            bytes = 2u;
            break;
        case WF_IR_TY_I32:
            bytes = 4u;
            break;
        case WF_IR_TY_I64:
        case WF_IR_TY_PTR:
            bytes = 8u;
            break;
        default:
            bytes = 0u;
            break;
    }
    return bytes;
}

// The signed value of an integer constant, looking through integer casts of it.
static bool wf_t3_const_value(const WfOptFunc* fn, uint32_t v, int64_t* out)
{
    bool ok = false;
    uint32_t cur = v;
    uint32_t steps = 0u;
    while (cur < fn->inst_count && steps < 4u &&
           (fn->insts[cur].op == WF_IR_OP_SEXT || fn->insts[cur].op == WF_IR_OP_ZEXT || fn->insts[cur].op == WF_IR_OP_TRUNC))
    {
        cur = fn->insts[cur].op0;
        steps += 1u;
    }
    if (cur < fn->inst_count && fn->insts[cur].op == WF_IR_OP_ICONST)
    {
        const uint32_t bits = wf_t3_type_bytes(fn->insts[cur].ty) * 8u;
        uint64_t raw = fn->aux[cur].imm_u64;
        if (bits != 0u && bits < 64u)
        {
            const uint64_t sign = UINT64_C(1) << (bits - 1u);
            raw &= (sign << 1) - 1u;
            raw = (raw ^ sign) - sign;
        }
        *out = (int64_t)raw;
        ok = bits != 0u || fn->insts[cur].ty == WF_IR_TY_I1;
    }
    return ok;
}

static bool wf_t3_in_loop(const WfT3Work* work, uint32_t v)
{
    return work->loop_stamp[work->inst_block[v]] == work->stamp;
}

// The kind of an operand: values defined outside the loop are invariant.
static uint8_t wf_t3_operand_kind(const WfOptFunc* fn, const WfT3Work* work, uint32_t v)
{
    uint8_t k = WF_T3_K_BAD;
    if (v < fn->inst_count)
    {
        k = wf_t3_in_loop(work, v) ? work->kind[v] : (uint8_t)WF_T3_K_INV;
    }
    return k;
}

static uint8_t wf_t3_operand_flags(const WfOptFunc* fn, const WfT3Work* work, uint32_t v)
{
    uint8_t f = 0u;
    if (v < fn->inst_count && wf_t3_in_loop(work, v))
    {
        f = work->flags[v];
    }
    return f;
}

// ---------------------------------------------------------------------------
// wf_t3_classify_loop: the IV, value kinds in reverse postorder, the verdict and the predicate form.
// ---------------------------------------------------------------------------

typedef struct WfT3Scan WfT3Scan;
struct WfT3Scan
{
    uint32_t iv;
    uint32_t iv_next;
    uint32_t stream_base;
    uint32_t stream_scale;
    uint32_t elem_size;
    int64_t step;
    bool pointer_iv;
    bool stream_set;
    // Secondary affine IVs (another counter or pointer stepping by a constant): T3 recomputes them from the exit
    // index, so they may be live after the loop but feed nothing inside it but their own step.
    uint32_t sec_count;
    uint32_t sec_next[BUSTER_WF_T3_SEC_MAX];
    uint32_t dead_phis;
};

static bool wf_t3_is_sec_next(const WfT3Scan* sc, uint32_t v)
{
    bool hit = false;
    for (uint32_t s = 0u; s < sc->sec_count && !hit; s += 1u)
    {
        hit = sc->sec_next[s] == v;
    }
    return hit;
}

static uint8_t wf_t3_classify_binary(const WfOptFunc* fn, WfT3Work* work, WfT3Scan* sc, uint32_t i, uint8_t* out_verdict)
{
    const WfOptInst* const in = &fn->insts[i];
    const uint8_t k0 = wf_t3_operand_kind(fn, work, in->op0);
    const uint8_t k1 = wf_t3_operand_kind(fn, work, in->op1);
    const uint8_t f01 = (uint8_t)(wf_t3_operand_flags(fn, work, in->op0) | wf_t3_operand_flags(fn, work, in->op1));
    uint8_t k = WF_T3_K_BAD;
    uint8_t f = 0u;
    int64_t c = 0;
    const bool divide = in->op == WF_IR_OP_SDIV || in->op == WF_IR_OP_UDIV || in->op == WF_IR_OP_SREM || in->op == WF_IR_OP_UREM;
    if (divide && !(wf_t3_const_value(fn, in->op1, &c) && c != 0 && c != -1))
    {
        *out_verdict = WF_T3_REFUSE_EFFECT;
    }
    if (k0 == WF_T3_K_INV && k1 == WF_T3_K_INV)
    {
        k = WF_T3_K_INV;
    }
    else if (i == sc->iv_next)
    {
        k = WF_T3_K_IV_NEXT;
    }
    else if (wf_t3_is_sec_next(sc, i))
    {
        k = WF_T3_K_SEC;
    }
    else if (in->op == WF_IR_OP_MUL && ((k0 == WF_T3_K_IV && wf_t3_const_value(fn, in->op1, &c)) ||
                                        (k1 == WF_T3_K_IV && wf_t3_const_value(fn, in->op0, &c))))
    {
        k = c > 0 ? (uint8_t)WF_T3_K_IV_SCALED : (uint8_t)WF_T3_K_BAD;
        work->scale[i] = (uint32_t)c;
    }
    else if (in->op == WF_IR_OP_SHL && k0 == WF_T3_K_IV && wf_t3_const_value(fn, in->op1, &c) && c >= 0 && c < 4)
    {
        k = WF_T3_K_IV_SCALED;
        work->scale[i] = UINT32_C(1) << (uint32_t)c;
    }
    else if ((k0 == WF_T3_K_ELEM || k0 == WF_T3_K_INV) && (k1 == WF_T3_K_ELEM || k1 == WF_T3_K_INV))
    {
        k = WF_T3_K_ELEM;
        f = (uint8_t)(f01 | BUSTER_WF_T3_F_ARITH);
    }
    else if (in->ty == WF_IR_TY_I1 && (k0 == WF_T3_K_BOOL || k0 == WF_T3_K_INV) && (k1 == WF_T3_K_BOOL || k1 == WF_T3_K_INV))
    {
        k = WF_T3_K_BOOL;
        f = f01;
    }
    work->flags[i] = f;
    return k;
}

static uint8_t wf_t3_classify_cast(const WfOptFunc* fn, WfT3Work* work, uint32_t i)
{
    const WfOptInst* const in = &fn->insts[i];
    const uint8_t k0 = wf_t3_operand_kind(fn, work, in->op0);
    uint8_t k = WF_T3_K_BAD;
    if (k0 == WF_T3_K_INV || k0 == WF_T3_K_IV || k0 == WF_T3_K_ELEM || k0 == WF_T3_K_BOOL)
    {
        k = k0;
    }
    work->flags[i] = wf_t3_operand_flags(fn, work, in->op0);
    return k;
}

static uint8_t wf_t3_classify_ptradd(const WfOptFunc* fn, WfT3Work* work, WfT3Scan* sc, uint32_t i)
{
    const WfOptInst* const in = &fn->insts[i];
    const uint8_t k0 = wf_t3_operand_kind(fn, work, in->op0);
    const uint8_t k1 = wf_t3_operand_kind(fn, work, in->op1);
    uint8_t k = WF_T3_K_BAD;
    int64_t c = 0;
    work->flags[i] = 0u;
    if (k0 == WF_T3_K_INV && k1 == WF_T3_K_INV)
    {
        k = WF_T3_K_INV;
    }
    else if (i == sc->iv_next)
    {
        k = WF_T3_K_IV_NEXT;
    }
    else if (wf_t3_is_sec_next(sc, i))
    {
        k = WF_T3_K_SEC;
    }
    else if (k0 == WF_T3_K_INV && (k1 == WF_T3_K_IV || k1 == WF_T3_K_IV_SCALED) && !sc->pointer_iv)
    {
        k = WF_T3_K_ADDR;
        work->scale[i] = k1 == WF_T3_K_IV ? 1u : work->scale[in->op1];
        // The stream's base is the invariant operand; the element address is base + IV * scale.
        work->flags[i] = 0u;
    }
    else if (k0 == WF_T3_K_IV && sc->pointer_iv && wf_t3_const_value(fn, in->op1, &c) && c == 0)
    {
        k = WF_T3_K_ADDR;
        work->scale[i] = (uint32_t)sc->step;
    }
    else if (k0 == WF_T3_K_INV && k1 == WF_T3_K_ELEM)
    {
        k = WF_T3_K_TADDR;
    }
    return k;
}

static uint8_t wf_t3_classify_load(const WfOptFunc* fn, WfT3Work* work, WfT3Scan* sc, uint32_t i, uint8_t* out_verdict)
{
    const WfOptInst* const in = &fn->insts[i];
    const uint8_t ka = wf_t3_operand_kind(fn, work, in->op0);
    const uint32_t bytes = wf_t3_type_bytes(in->ty);
    uint8_t k = WF_T3_K_BAD;
    work->flags[i] = 0u;
    if ((in->flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
    {
        *out_verdict = WF_T3_REFUSE_EFFECT;
    }
    else if (ka == WF_T3_K_INV)
    {
        k = WF_T3_K_INV;
    }
    else if (ka == WF_T3_K_TADDR)
    {
        k = WF_T3_K_ELEM;
        work->flags[i] = BUSTER_WF_T3_F_TABLE;
    }
    else if (ka == WF_T3_K_ADDR || (ka == WF_T3_K_IV && sc->pointer_iv))
    {
        // One stream: every element load has the same base and scale.
        const uint32_t base = ka == WF_T3_K_IV ? sc->iv : fn->insts[in->op0].op0;
        const uint32_t scale = ka == WF_T3_K_IV ? (uint32_t)sc->step : work->scale[in->op0];
        if (bytes == 0u)
        {
            *out_verdict = WF_T3_REFUSE_ELEM;
        }
        else if (sc->stream_set && (sc->stream_base != base || sc->stream_scale != scale || sc->elem_size != bytes))
        {
            *out_verdict = WF_T3_REFUSE_STREAM;
        }
        else
        {
            sc->stream_set = true;
            sc->stream_base = base;
            sc->stream_scale = scale;
            sc->elem_size = bytes;
            k = WF_T3_K_ELEM;
        }
    }
    else
    {
        *out_verdict = WF_T3_REFUSE_STREAM;
    }
    return k;
}

static uint8_t wf_t3_classify_icmp(const WfOptFunc* fn, WfT3Work* work, uint32_t i, WfT3Loop* out)
{
    const WfOptInst* const in = &fn->insts[i];
    const uint8_t k0 = wf_t3_operand_kind(fn, work, in->op0);
    const uint8_t k1 = wf_t3_operand_kind(fn, work, in->op1);
    const bool iv0 = k0 == WF_T3_K_IV || k0 == WF_T3_K_IV_NEXT;
    const bool iv1 = k1 == WF_T3_K_IV || k1 == WF_T3_K_IV_NEXT;
    const uint32_t pred = wf_ir_aux_lo(fn->aux[i].imm_u64);
    uint8_t k = WF_T3_K_BAD;
    work->flags[i] = 0u;
    if (k0 == WF_T3_K_INV && k1 == WF_T3_K_INV)
    {
        k = WF_T3_K_INV;
    }
    else if ((iv0 && k1 == WF_T3_K_INV) || (iv1 && k0 == WF_T3_K_INV))
    {
        k = WF_T3_K_BOOL;
        work->flags[i] = BUSTER_WF_T3_F_BOUND;
    }
    else if ((k0 == WF_T3_K_ELEM && k1 == WF_T3_K_INV) || (k1 == WF_T3_K_ELEM && k0 == WF_T3_K_INV))
    {
        const uint8_t ef = (uint8_t)(wf_t3_operand_flags(fn, work, in->op0) | wf_t3_operand_flags(fn, work, in->op1));
        k = WF_T3_K_BOOL;
        work->flags[i] = BUSTER_WF_T3_F_DATA;
        if ((ef & BUSTER_WF_T3_F_TABLE) != 0u)
        {
            out->table_leaves += 1u;
        }
        else if ((pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE) && (ef & BUSTER_WF_T3_F_ARITH) == 0u)
        {
            out->eq_leaves += 1u;
        }
        else
        {
            out->range_leaves += 1u;
        }
    }
    else if ((k0 == WF_T3_K_BOOL && k1 == WF_T3_K_INV) || (k1 == WF_T3_K_BOOL && k0 == WF_T3_K_INV))
    {
        k = WF_T3_K_BOOL;
        work->flags[i] = (uint8_t)(wf_t3_operand_flags(fn, work, in->op0) | wf_t3_operand_flags(fn, work, in->op1));
    }
    return k;
}

// A phi outside the header or a select merges predicates (B1 lowers && and || to phis of constants and compares).
static uint8_t wf_t3_classify_merge(const WfOptFunc* fn, WfT3Work* work, uint32_t i)
{
    const WfOptInst* const in = &fn->insts[i];
    uint32_t first = 0u;
    uint32_t count = 0u;
    uint32_t local[3];
    const uint32_t* vals = local;
    if (in->op == WF_IR_OP_PHI2)
    {
        local[0] = in->op0;
        local[1] = in->op1;
        count = 2u;
    }
    else if (in->op == WF_IR_OP_SELECT)
    {
        local[0] = in->op0;
        local[1] = in->op1;
        local[2] = in->op2;
        count = 3u;
    }
    else
    {
        first = wf_ir_aux_lo(fn->aux[i].imm_u64);
        count = wf_ir_aux_hi(fn->aux[i].imm_u64);
        vals = fn->phi_args;
        if (first > fn->phi_arg_count || count > fn->phi_arg_count - first)
        {
            count = 0u;
            vals = local;
            local[0] = BUSTER_WF_IR_VAL_NONE;
        }
    }
    bool all_inv = true;
    bool all_pred = count != 0u;
    uint8_t f = 0u;
    for (uint32_t a = 0u; a < count; a += 1u)
    {
        const uint32_t v = vals[first + a];
        const uint8_t ka = wf_t3_operand_kind(fn, work, v);
        all_inv = all_inv && ka == WF_T3_K_INV;
        all_pred = all_pred && (ka == WF_T3_K_INV || ka == WF_T3_K_BOOL);
        f = (uint8_t)(f | wf_t3_operand_flags(fn, work, v));
    }
    uint8_t k = WF_T3_K_BAD;
    if (all_inv && count != 0u)
    {
        k = WF_T3_K_INV;
    }
    else if (all_pred)
    {
        k = WF_T3_K_BOOL;
    }
    work->flags[i] = f;
    return k;
}

// Is header phi `phi` affine: its latch operand adds a nonzero constant to it (a pointer by ptradd)?
static bool wf_t3_affine_step(const WfOptFunc* fn, const WfT3Work* work, uint32_t phi, uint32_t latch_ord, uint32_t* out_next,
                              int64_t* out_step)
{
    const WfOptInst* const pi = &fn->insts[phi];
    const bool pointer = pi->ty == WF_IR_TY_PTR;
    const uint32_t next = latch_ord == 0u ? pi->op0 : pi->op1;
    int64_t c = 0;
    bool stepped = false;
    if (pi->op == WF_IR_OP_PHI2 && next < fn->inst_count && work->loop_stamp[work->inst_block[next]] == work->stamp)
    {
        const WfOptInst* const ni = &fn->insts[next];
        if (ni->op == WF_IR_OP_PTRADD && ni->op0 == phi && wf_t3_const_value(fn, ni->op1, &c))
        {
            stepped = pointer;
        }
        else if (ni->op == WF_IR_OP_ADD && ni->op0 == phi && wf_t3_const_value(fn, ni->op1, &c))
        {
            stepped = !pointer;
        }
        else if (ni->op == WF_IR_OP_ADD && ni->op1 == phi && wf_t3_const_value(fn, ni->op0, &c))
        {
            stepped = !pointer;
        }
        else if (ni->op == WF_IR_OP_SUB && ni->op0 == phi && wf_t3_const_value(fn, ni->op1, &c))
        {
            stepped = !pointer;
            c = -c;
        }
    }
    *out_next = next;
    *out_step = c;
    return stepped && c != 0;
}

// The header must be entered by one outside edge and one back edge, and carry only affine phis: candidate
// `primary` is the scan's IV, the others are secondary IVs.
static uint8_t wf_t3_find_iv(const WfOptFunc* fn, const WfT3Work* work, uint32_t h, uint32_t primary, WfT3Scan* sc)
{
    const WfOptBlock* const hb = &fn->blocks[h];
    uint8_t verdict = WF_T3_SCAN;
    uint32_t latch_ord = UINT32_MAX;
    uint32_t outside = 0u;
    for (uint32_t p = 0u; p < hb->pred_count; p += 1u)
    {
        const uint32_t q = fn->preds[hb->pred_off + p];
        if (work->loop_stamp[q] == work->stamp)
        {
            latch_ord = latch_ord == UINT32_MAX ? p : UINT32_MAX - 1u;
        }
        else
        {
            outside += 1u;
        }
    }
    if (outside != 1u || latch_ord >= UINT32_MAX - 1u)
    {
        verdict = WF_T3_REFUSE_LATCH;
    }
    else if (hb->phi_count == 0u || hb->phi_count > BUSTER_WF_T3_SEC_MAX + 1u)
    {
        verdict = WF_T3_REFUSE_PHI;
    }
    else
    {
        uint32_t live_phis = 0u;
        for (uint32_t k = 0u; k < hb->phi_count; k += 1u)
        {
            live_phis += k == primary || work->uses[hb->inst_off + k] != 0u ? 1u : 0u;
        }
        for (uint32_t k = 0u; k < hb->phi_count && verdict == WF_T3_SCAN; k += 1u)
        {
            const uint32_t phi = hb->inst_off + k;
            uint32_t next = BUSTER_WF_IR_VAL_NONE;
            int64_t c = 0;
            // A phi nothing reads carries nothing: it is neither the IV nor state.
            const bool live = k == primary || work->uses[phi] != 0u;
            if (!live)
            {
                sc->dead_phis += 1u;
            }
            else if (!wf_t3_affine_step(fn, work, phi, latch_ord, &next, &c))
            {
                // `step`: the one live phi does not step by a constant; `phi`: other state is carried too.
                verdict = live_phis == 1u ? (uint8_t)WF_T3_REFUSE_STEP : (uint8_t)WF_T3_REFUSE_PHI;
            }
            else if (k == primary)
            {
                sc->iv = phi;
                sc->iv_next = next;
                sc->step = c;
                sc->pointer_iv = fn->insts[phi].ty == WF_IR_TY_PTR;
            }
            else
            {
                sc->sec_next[sc->sec_count] = next;
                sc->sec_count += 1u;
            }
        }
    }
    return verdict;
}

static uint8_t wf_t3_classify_inst(const WfOptFunc* fn, WfT3Work* work, WfT3Scan* sc, uint32_t i, WfT3Loop* out,
                                   uint8_t* verdict)
{
    const WfOptInst* const in = &fn->insts[i];
    uint8_t k = WF_T3_K_BAD;
    work->flags[i] = 0u;
    switch (in->op)
    {
        case WF_IR_OP_ICONST:
        case WF_IR_OP_FCONST:
        case WF_IR_OP_SYMADDR:
        case WF_IR_OP_UNDEF:
        case WF_IR_OP_NOP:
            k = WF_T3_K_INV;
            break;
        case WF_IR_OP_PHI2:
        case WF_IR_OP_PHI:
        case WF_IR_OP_SELECT:
            if (i == sc->iv)
            {
                k = WF_T3_K_IV;
            }
            else if (work->inst_block[i] == work->body[0] && i < fn->blocks[work->body[0]].inst_off + fn->blocks[work->body[0]].phi_count)
            {
                k = WF_T3_K_SEC;
            }
            else
            {
                k = wf_t3_classify_merge(fn, work, i);
            }
            break;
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
            k = wf_t3_classify_binary(fn, work, sc, i, verdict);
            break;
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
        {
            const uint8_t k0 = wf_t3_operand_kind(fn, work, in->op0);
            k = k0 == WF_T3_K_INV || k0 == WF_T3_K_BOOL || k0 == WF_T3_K_ELEM ? k0 : (uint8_t)WF_T3_K_BAD;
            work->flags[i] = (uint8_t)(wf_t3_operand_flags(fn, work, in->op0) | (k0 == WF_T3_K_ELEM ? BUSTER_WF_T3_F_ARITH : 0u));
            break;
        }
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
        case WF_IR_OP_BITCAST:
            k = wf_t3_classify_cast(fn, work, i);
            break;
        case WF_IR_OP_PTRADD:
            k = wf_t3_classify_ptradd(fn, work, sc, i);
            break;
        case WF_IR_OP_LOAD:
            k = wf_t3_classify_load(fn, work, sc, i, verdict);
            break;
        case WF_IR_OP_ICMP:
            k = wf_t3_classify_icmp(fn, work, i, out);
            break;
        case WF_IR_OP_STORE:
        case WF_IR_OP_COPY_FWD:
        case WF_IR_OP_FILL_FWD:
        case WF_IR_OP_MEMCPY:
        case WF_IR_OP_MEMMOVE:
        case WF_IR_OP_MEMSET:
        case WF_IR_OP_AGG_STORE:
        case WF_IR_OP_ATOMIC_LOAD:
        case WF_IR_OP_ATOMIC_STORE:
        case WF_IR_OP_ATOMIC_RMW:
        case WF_IR_OP_ATOMIC_CAS:
        case WF_IR_OP_FENCE:
        case WF_IR_OP_CALL:
        case WF_IR_OP_CALL_IND:
        case WF_IR_OP_SYSCALL:
        case WF_IR_OP_INLINE_ASM:
        case WF_IR_OP_X86_SYS:
        case WF_IR_OP_VEC_LOAD:
        case WF_IR_OP_VEC_STORE:
        case WF_IR_OP_VEC_GATHER:
        case WF_IR_OP_VEC_MASK:
        case WF_IR_OP_VEC_SCATTER:
        case WF_IR_OP_VA_START:
        case WF_IR_OP_VA_ARG:
        case WF_IR_OP_VA_COPY:
        case WF_IR_OP_VA_END:
        case WF_IR_OP_ALLOCA:
            *verdict = WF_T3_REFUSE_EFFECT;
            break;
        case WF_IR_OP_BR_TABLE:
        case WF_IR_OP_INDIRECT_BR:
            *verdict = WF_T3_REFUSE_SWITCH;
            break;
        default:
            k = WF_T3_K_BAD;
            break;
    }
    return k;
}

// Is any use outside the loop of a value defined inside it something other than the IV, its next value or an
// invariant? Operand fields follow wf_ir_op_remap_tbl (c_wavefront_opt_ir.c).
static bool wf_t3_value_escapes(const WfOptFunc* fn, const WfT3Work* work, const WfT3Scan* sc, uint32_t v)
{
    bool escapes = false;
    if (v < fn->inst_count && wf_t3_in_loop(work, v) && v != sc->iv && v != sc->iv_next && work->kind[v] != WF_T3_K_INV &&
        work->kind[v] != WF_T3_K_SEC)
    {
        escapes = true;
    }
    return escapes;
}

static bool wf_t3_live_out(const WfOptFunc* fn, const WfT3Work* work, const WfT3Scan* sc)
{
    bool live = false;
    for (uint32_t b = 0u; b < fn->block_count && !live; b += 1u)
    {
        if (work->loop_stamp[b] == work->stamp)
        {
            continue;
        }
        const WfOptBlock* const blk = &fn->blocks[b];
        for (uint32_t j = 0u; j < blk->inst_count && !live; j += 1u)
        {
            const uint32_t i = blk->inst_off + j;
            const WfOptInst* const in = &fn->insts[i];
            const uint8_t rm = wf_ir_op_remap_tbl[in->op < WF_IR_OP_COUNT ? in->op : 0u];
            if (in->op == WF_IR_OP_PHI2)
            {
                live = wf_t3_value_escapes(fn, work, sc, in->op0) || wf_t3_value_escapes(fn, work, sc, in->op1);
            }
            else if (in->op == WF_IR_OP_PHI || (rm & 0x08u) != 0u || in->op == WF_IR_OP_CALL_IND)
            {
                const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(fn->aux[i].imm_u64);
                const uint32_t* const args = in->op == WF_IR_OP_PHI ? fn->phi_args : fn->call_args;
                const uint32_t total = in->op == WF_IR_OP_PHI ? fn->phi_arg_count : fn->call_arg_count;
                live = in->op == WF_IR_OP_CALL_IND && wf_t3_value_escapes(fn, work, sc, in->op0);
                for (uint32_t a = 0u; a < cnt && off + a < total && !live; a += 1u)
                {
                    live = wf_t3_value_escapes(fn, work, sc, args[off + a]);
                }
            }
            else
            {
                live = ((rm & 0x01u) != 0u && wf_t3_value_escapes(fn, work, sc, in->op0)) ||
                       ((rm & 0x02u) != 0u &&
                        (wf_t3_value_escapes(fn, work, sc, in->op1) || wf_t3_value_escapes(fn, work, sc, in->op2)));
            }
        }
    }
    return live;
}

// One classification of the loop with header phi `primary` as the IV; the leaf counts go to `out`.
static uint8_t wf_t3_classify_with(const WfOptFunc* fn, WfT3Work* work, uint32_t h, uint32_t body_count, uint32_t primary,
                                   WfT3Loop* out)
{
    WfT3Scan sc;
    memset(&sc, 0, sizeof(sc));
    out->eq_leaves = 0u;
    out->range_leaves = 0u;
    out->table_leaves = 0u;
    // A value read before its definition is classified (only possible in a malformed loop) reads as unknown.
    for (uint32_t bi = 0u; bi < body_count; bi += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[work->body[bi]];
        memset(work->kind + blk->inst_off, WF_T3_K_BAD, blk->inst_count);
        memset(work->flags + blk->inst_off, 0, blk->inst_count);
    }
    uint8_t verdict = wf_t3_find_iv(fn, work, h, primary, &sc);
    bool bounded = false;
    bool data = false;
    for (uint32_t bi = 0u; bi < body_count && verdict == WF_T3_SCAN; bi += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[work->body[bi]];
        for (uint32_t j = 0u; j < blk->inst_count && verdict == WF_T3_SCAN; j += 1u)
        {
            const uint32_t i = blk->inst_off + j;
            const WfOptInst* const in = &fn->insts[i];
            work->kind[i] = wf_t3_classify_inst(fn, work, &sc, i, out, &verdict);
            if (in->op == WF_IR_OP_COND_BR && verdict == WF_T3_SCAN)
            {
                const uint8_t kc = wf_t3_operand_kind(fn, work, in->op0);
                const uint8_t fc = wf_t3_operand_flags(fn, work, in->op0);
                if (kc != WF_T3_K_BOOL && kc != WF_T3_K_INV)
                {
                    verdict = WF_T3_REFUSE_COND;
                }
                bounded = bounded || (fc & BUSTER_WF_T3_F_BOUND) != 0u;
                data = data || (fc & BUSTER_WF_T3_F_DATA) != 0u;
            }
        }
    }
    if (verdict == WF_T3_SCAN && !data)
    {
        verdict = WF_T3_REFUSE_COUNTED;
    }
    if (verdict == WF_T3_SCAN)
    {
        // The element size divides 64 by construction (1, 2, 4 or 8 bytes); the IV must step one element forward.
        const int64_t want = sc.pointer_iv ? (int64_t)sc.elem_size : 1;
        if (!sc.stream_set || sc.step != want || sc.stream_scale != sc.elem_size)
        {
            verdict = WF_T3_REFUSE_ELEM;
        }
    }
    if (verdict == WF_T3_SCAN && wf_t3_live_out(fn, work, &sc))
    {
        verdict = WF_T3_REFUSE_LIVE_OUT;
    }
    out->elem_size = (uint8_t)sc.elem_size;
    out->pointer_iv = sc.pointer_iv ? 1u : 0u;
    out->bounded = bounded ? 1u : 0u;
    out->secondary = (uint8_t)sc.sec_count;
    return verdict;
}

// Side effects do not depend on which phi is the IV: a store, atomic, asm, va_* or alloca, a volatile load or a
// division by anything but a constant other than 0 and -1 refuses the loop (#4969 condition 3), a switch too. A loop
// whose only effect is a call reports `call`: inlining could still make a scan of it.
static uint8_t wf_t3_effects(const WfOptFunc* fn, const WfT3Work* work, uint32_t body_count)
{
    uint8_t verdict = WF_T3_SCAN;
    bool calls = false;
    for (uint32_t bi = 0u; bi < body_count && verdict == WF_T3_SCAN; bi += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[work->body[bi]];
        for (uint32_t j = 0u; j < blk->inst_count && verdict == WF_T3_SCAN; j += 1u)
        {
            const WfOptInst* const in = &fn->insts[blk->inst_off + j];
            int64_t c = 0;
            switch (in->op)
            {
                case WF_IR_OP_STORE:
                case WF_IR_OP_COPY_FWD:
                case WF_IR_OP_FILL_FWD:
                case WF_IR_OP_MEMCPY:
                case WF_IR_OP_MEMMOVE:
                case WF_IR_OP_MEMSET:
                case WF_IR_OP_AGG_STORE:
                case WF_IR_OP_ATOMIC_LOAD:
                case WF_IR_OP_ATOMIC_STORE:
                case WF_IR_OP_ATOMIC_RMW:
                case WF_IR_OP_ATOMIC_CAS:
                case WF_IR_OP_FENCE:
                case WF_IR_OP_INLINE_ASM:
                case WF_IR_OP_X86_SYS:
                case WF_IR_OP_VEC_LOAD:
                case WF_IR_OP_VEC_STORE:
                case WF_IR_OP_VEC_GATHER:
                case WF_IR_OP_VEC_MASK:
                case WF_IR_OP_VEC_SCATTER:
                case WF_IR_OP_VA_START:
                case WF_IR_OP_VA_ARG:
                case WF_IR_OP_VA_COPY:
                case WF_IR_OP_VA_END:
                case WF_IR_OP_ALLOCA:
                    verdict = WF_T3_REFUSE_EFFECT;
                    break;
                case WF_IR_OP_CALL:
                case WF_IR_OP_CALL_IND:
                case WF_IR_OP_SYSCALL:
                    calls = true;
                    break;
                case WF_IR_OP_LOAD:
                case WF_IR_OP_AGG_LOAD:
                case WF_IR_OP_X86_NUL:
                    verdict = (in->flags & BUSTER_WF_IR_F_VOLATILE) != 0u ? (uint8_t)WF_T3_REFUSE_EFFECT : (uint8_t)WF_T3_SCAN;
                    break;
                case WF_IR_OP_SDIV:
                case WF_IR_OP_UDIV:
                case WF_IR_OP_SREM:
                case WF_IR_OP_UREM:
                    verdict = wf_t3_const_value(fn, in->op1, &c) && c != 0 && c != -1 ? (uint8_t)WF_T3_SCAN : (uint8_t)WF_T3_REFUSE_EFFECT;
                    break;
                case WF_IR_OP_BR_TABLE:
                case WF_IR_OP_INDIRECT_BR:
                    verdict = WF_T3_REFUSE_SWITCH;
                    break;
                default:
                    break;
            }
        }
    }
    return verdict == WF_T3_SCAN && calls ? (uint8_t)WF_T3_REFUSE_CALL : verdict;
}

// Classify the loop whose blocks carry work->stamp (work->body: them in reverse postorder), trying each header phi
// as the IV. A loop no candidate takes reports the furthest stage any candidate reached (verdicts are in stage order).
static void wf_t3_classify_loop(const WfOptFunc* fn, WfT3Work* work, uint32_t h, uint32_t body_count, WfT3Loop* out)
{
    const uint32_t candidates = fn->blocks[h].phi_count != 0u ? fn->blocks[h].phi_count : 1u;
    const uint8_t effects = wf_t3_effects(fn, work, body_count);
    uint8_t best = effects;
    bool found = false;
    WfT3Loop best_row = *out;
    for (uint32_t c = 0u; c < candidates && !found && effects == WF_T3_SCAN; c += 1u)
    {
        WfT3Loop row = *out;
        const bool dead = c < fn->blocks[h].phi_count && work->uses[fn->blocks[h].inst_off + c] == 0u;
        const uint8_t v = dead ? (uint8_t)WF_T3_REFUSE_STEP : wf_t3_classify_with(fn, work, h, body_count, c, &row);
        found = v == WF_T3_SCAN;
        if (found || c == 0u || v > best)
        {
            best = v;
            best_row = row;
        }
    }
    *out = best_row;
    out->verdict = found ? (uint8_t)WF_T3_SCAN : best;
    if (out->table_leaves != 0u)
    {
        out->form = WF_T3_FORM_TABLE;
    }
    else if (out->range_leaves != 0u)
    {
        out->form = WF_T3_FORM_RANGE;
    }
    else if (out->eq_leaves > 1u)
    {
        out->form = WF_T3_FORM_EQ_SET;
    }
    else
    {
        out->form = WF_T3_FORM_EQ;
    }
}

// ---------------------------------------------------------------------------
// wf_t3_loops and wf_t3_census_module.
// ---------------------------------------------------------------------------

static uint32_t wf_t3_log2_elem(uint32_t bytes)
{
    uint32_t l = 0u;
    while ((UINT32_C(1) << l) < bytes && l + 1u < BUSTER_WF_T3_ELEM_BUCKETS)
    {
        l += 1u;
    }
    return l;
}

// Collect the natural loop of header h (blocks reaching a back edge's tail without passing h) under a new stamp.
// Returns the block count; work->body lists them in reverse postorder.
static uint32_t wf_t3_natural_loop(const WfOptFunc* fn, WfT3Work* work, uint32_t h, uint32_t post)
{
    work->stamp += 1u;
    const uint32_t stamp = work->stamp;
    const WfOptBlock* const hb = &fn->blocks[h];
    uint32_t qt = 0u;
    work->loop_stamp[h] = stamp;
    work->queue[qt] = h;
    qt += 1u;
    uint32_t qh = 1u;
    for (uint32_t p = 0u; p < hb->pred_count; p += 1u)
    {
        const uint32_t q = fn->preds[hb->pred_off + p];
        if (q < fn->block_count && work->rpo_num[q] < post && work->loop_stamp[q] != stamp && wf_t3_dominates(work, h, q))
        {
            work->loop_stamp[q] = stamp;
            work->queue[qt] = q;
            qt += 1u;
        }
    }
    while (qh < qt)
    {
        const uint32_t x = work->queue[qh];
        qh += 1u;
        const WfOptBlock* const xb = &fn->blocks[x];
        for (uint32_t p = 0u; p < xb->pred_count; p += 1u)
        {
            const uint32_t q = fn->preds[xb->pred_off + p];
            if (q < fn->block_count && work->rpo_num[q] < post && work->loop_stamp[q] != stamp)
            {
                work->loop_stamp[q] = stamp;
                work->queue[qt] = q;
                qt += 1u;
            }
        }
    }
    // Reverse postorder of the body: walk the RPO and keep stamped blocks.
    uint32_t n = 0u;
    for (uint32_t i = work->rpo_num[h]; i < post && n < qt; i += 1u)
    {
        const uint32_t b = work->rpo_order[i];
        if (work->loop_stamp[b] == stamp)
        {
            work->body[n] = b;
            n += 1u;
        }
    }
    return n;
}

static bool wf_t3_is_header(const WfOptFunc* fn, const WfT3Work* work, uint32_t h, uint32_t post)
{
    bool header = false;
    const WfOptBlock* const hb = &fn->blocks[h];
    for (uint32_t p = 0u; p < hb->pred_count && !header; p += 1u)
    {
        const uint32_t q = fn->preds[hb->pred_off + p];
        header = q < fn->block_count && work->rpo_num[q] < post && wf_t3_dominates(work, h, q);
    }
    return header;
}

static void wf_t3_report_row(FILE* tsv, const char* unit, const char* fn_name, const WfT3Loop* lp, bool innermost)
{
    if (tsv != NULL)
    {
        fprintf(tsv, "%s\t%s\t%u\t%u\t%u\t%s\t%s\t%u\t%s\t%s\t%u\t%u\t%u\t%u\n",
                unit, fn_name, lp->ordinal, lp->header, lp->block_count,
                innermost ? wf_t3_verdict_names[lp->verdict] : "outer",
                lp->verdict == WF_T3_SCAN && innermost ? wf_t3_form_names[lp->form] : "-",
                (unsigned)lp->elem_size, lp->pointer_iv != 0u ? "ptr" : "idx", lp->bounded != 0u ? "bounded" : "sentinel",
                lp->eq_leaves, lp->range_leaves, lp->table_leaves, (unsigned)lp->secondary);
    }
}

static void wf_t3_census_func(const WfOptModule* mod, uint32_t fi, WfT3Work* work, WfT3Census* census, FILE* tsv,
                              const char* unit)
{
    const WfOptFunc* fn = &mod->funcs[fi];
    char name[BUSTER_WF_T3_NAME_MAX];
    const WfOptSymbol* const sym = fn->sym_id < mod->sym_count ? &mod->syms[fn->sym_id] : NULL;
    const uint32_t name_len = sym != NULL && sym->name_len < BUSTER_WF_T3_NAME_MAX ? sym->name_len : 0u;
    if (name_len != 0u)
    {
        memcpy(name, mod->str_pool + sym->name_off, name_len);
    }
    name[name_len] = '\0';
    census->functions += 1u;
    if ((fn->flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) != 0u)
    {
        census->irreducible_functions += 1u;
    }
    else if (fn->loop_count != 0u && fn->block_count != 0u)
    {
        wf_opt_ir_arena_reset(&work->arena);
        WfOptFunc ssa_fn;
        bool ssa_ok = true;
        if (fn->home_count > 0u)
        {
            ssa_ok = wf_opt_homes_to_ssa(&work->arena, fn, &ssa_fn);
            if (ssa_ok)
            {
                fn = &ssa_fn;
            }
        }
        if (ssa_ok && wf_t3_work_reserve(work, fn->block_count, fn->inst_count))
        {
            for (uint32_t b = 0u; b < fn->block_count; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t j = 0u; j < blk->inst_count; j += 1u)
                {
                    work->inst_block[blk->inst_off + j] = b;
                }
            }
            wf_t3_count_uses(fn, work);
            const uint32_t post = wf_t3_dominators(fn, work);
            // Headers in block order: B1 creates a loop's header at its keyword, so the ordinal follows the source.
            uint32_t ordinal = 0u;
            for (uint32_t h = 0u; h < fn->block_count; h += 1u)
            {
                if (work->rpo_num[h] < post && wf_t3_is_header(fn, work, h, post))
                {
                    work->header_of[h] = ordinal;
                    ordinal += 1u;
                }
            }
            for (uint32_t h = 0u; h < fn->block_count; h += 1u)
            {
                if (work->header_of[h] == UINT32_MAX)
                {
                    continue;
                }
                WfT3Loop lp;
                memset(&lp, 0, sizeof(lp));
                lp.header = h;
                lp.ordinal = work->header_of[h];
                lp.block_count = wf_t3_natural_loop(fn, work, h, post);
                bool innermost = true;
                for (uint32_t bi = 0u; bi < lp.block_count && innermost; bi += 1u)
                {
                    innermost = work->body[bi] == h || work->header_of[work->body[bi]] == UINT32_MAX;
                }
                census->loops += 1u;
                if (innermost)
                {
                    census->innermost += 1u;
                    wf_t3_classify_loop(fn, work, h, lp.block_count, &lp);
                    census->verdicts[lp.verdict] += 1u;
                    if (lp.verdict == WF_T3_SCAN)
                    {
                        census->scans[lp.form][lp.bounded][wf_t3_log2_elem(lp.elem_size)] += 1u;
                    }
                }
                wf_t3_report_row(tsv, unit, name, &lp, innermost);
            }
        }
    }
}

static void wf_t3_census_module(const WfOptModule* mod, WfT3Work* work, WfT3Census* census, FILE* tsv, const char* unit)
{
    census->units += 1u;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        wf_t3_census_func(mod, fi, work, census, tsv, unit);
    }
}

static void wf_t3_print_census(FILE* out, const char* label, const WfT3Census* census)
{
    fprintf(out, "[t3 %s] units=%llu functions=%llu irreducible=%llu loops=%llu innermost=%llu scans=%llu\n", label,
            (unsigned long long)census->units, (unsigned long long)census->functions,
            (unsigned long long)census->irreducible_functions, (unsigned long long)census->loops,
            (unsigned long long)census->innermost, (unsigned long long)census->verdicts[WF_T3_SCAN]);
    fprintf(out, "  innermost by verdict:");
    for (uint32_t v = 0u; v < WF_T3_VERDICT_COUNT; v += 1u)
    {
        fprintf(out, " %s=%llu", wf_t3_verdict_names[v], (unsigned long long)census->verdicts[v]);
    }
    fprintf(out, "\n");
    for (uint32_t f = 0u; f < WF_T3_FORM_COUNT; f += 1u)
    {
        for (uint32_t b = 0u; b < 2u; b += 1u)
        {
            uint64_t row = 0u;
            for (uint32_t e = 0u; e < BUSTER_WF_T3_ELEM_BUCKETS; e += 1u)
            {
                row += census->scans[f][b][e];
            }
            if (row != 0u)
            {
                fprintf(out, "  scans %-6s %-8s %llu (1B=%llu 2B=%llu 4B=%llu 8B=%llu)\n", wf_t3_form_names[f],
                        b != 0u ? "bounded" : "sentinel", (unsigned long long)row,
                        (unsigned long long)census->scans[f][b][0], (unsigned long long)census->scans[f][b][1],
                        (unsigned long long)census->scans[f][b][2], (unsigned long long)census->scans[f][b][3]);
            }
        }
    }
}
