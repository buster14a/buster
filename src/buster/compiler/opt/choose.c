// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Short branches as conditional moves (#7020). A block that ends with a test, an arm or two that do nothing but compute a few integers, and the block
// where they meet become one block that computes both sides and selects. Runs on B1's rows before B2, after the values that are there already have
// been found: `if (a[i] > m) m = a[i];` has no load in its arm then. By now the inliner has judged the function by its size.
//
// B1's rows of an arm stand right behind those of the block that tests, and the block where the arms meet behind them. So nothing moves but the arms' rows,
// by a few places: the test's branch and the arms' jumps leave room for the selections. The blocks that are gone have no rows, and no edge leads to them.
//   - A home that an arm writes gets a selection, whose other side is what the home would have held: what the testing block writes to it, or what it has.
//   - Rows of an arm and of the block behind read what the testing block writes to a home, if it does, since they stand before the writes now.
//   - A phi where the arms meet is a selection itself, or a bit of logic for a truth value.
// The sum of what an arm computes is its price. Loads, divisions and all else that could fault, and what has an effect, stays behind its branch.
#pragma once

#include <buster/compiler/opt/values.c>

#define BUSTER_WF_CHOOSE_PRICE 2   // operations that the arms may have together
#define BUSTER_WF_CHOOSE_ODD 6     // the same where the test is whether a number is odd, which no processor can foresee for most numbers
#define BUSTER_WF_CHOOSE_NEVER 64  // what is more than any price
#define BUSTER_WF_CHOOSE_SELECTS 2 // values that differ
#define BUSTER_WF_CHOOSE_ROWS BUSTER_WF_VALUES_ARM // of an arm, with those that nobody reads
#define BUSTER_WF_CHOOSE_WRITES 16 // homes that the blocks write together

// The types of values that a conditional move takes.
#define BUSTER_WF_CHOOSE_TYPES \
    ((uint32_t)1 << WF_IR_TY_I1 | (uint32_t)1 << WF_IR_TY_I8 | (uint32_t)1 << WF_IR_TY_I16 | (uint32_t)1 << WF_IR_TY_I32 | (uint32_t)1 << WF_IR_TY_I64 | (uint32_t)1 << WF_IR_TY_PTR)

typedef struct WfChooseArm WfChooseArm;
struct WfChooseArm
{
    uint32_t block;  // or UINT32_MAX for the way without one
    uint32_t live;   // a bit for each row that something reads
    uint32_t price;
};

typedef struct WfChoose WfChoose;
struct WfChoose
{
    WfOptIrArena* arena;
    const WfValues* rows;
    WfOptFunc* fn;
    WfOptFunc** saved;
    bool* shared;
    bool full;
    uint32_t count;
};

typedef struct WfChooseWrites WfChooseWrites;
struct WfChooseWrites
{
    WfOptHomeWrite at[BUSTER_WF_CHOOSE_WRITES];
    uint32_t count;
};

// What an operation costs to do for nothing, or more than any arm may cost if it can't be.
static uint32_t wf_choose_price(const WfOptFunc* fn, WfOptInst in)
{
    uint32_t price = BUSTER_WF_CHOOSE_NEVER;
    const bool fixed = in.op1 < fn->inst_count && fn->insts[in.op1].op == WF_IR_OP_ICONST;
    switch (in.op)
    {
        case WF_IR_OP_NOP:
        case WF_IR_OP_ICONST:
        case WF_IR_OP_SYMADDR:
        case WF_IR_OP_UNDEF:
            price = 0;
            break;
        case WF_IR_OP_BITCAST:
            price = (BUSTER_WF_CHOOSE_TYPES >> wf_rewrite_ty(fn, in.op0) & 1) != 0 ? 0 : price;
            break;
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_AND:
        case WF_IR_OP_OR:
        case WF_IR_OP_XOR:
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
        case WF_IR_OP_PTRADD:
        case WF_IR_OP_SELECT:
            price = 1;
            break;
        case WF_IR_OP_SHL:
        case WF_IR_OP_LSHR:
        case WF_IR_OP_ASHR:
            price = fixed ? 1 : price;
            break;
        case WF_IR_OP_MUL:
            price = fixed && (fn->aux[in.op1].imm_u64 == 3 || fn->aux[in.op1].imm_u64 == 5 || fn->aux[in.op1].imm_u64 == 9) ? 1 : price; // a lea
            break;
        case WF_IR_OP_ICMP:
            price = (BUSTER_WF_CHOOSE_TYPES >> wf_rewrite_ty(fn, in.op0) & 1) != 0 ? 1 : price;
            break;
        default:
            break;
    }
    return (BUSTER_WF_CHOOSE_TYPES >> in.ty & 1) != 0 || in.op == WF_IR_OP_NOP ? price : BUSTER_WF_CHOOSE_NEVER;
}

// Whether block B may be an arm: nothing else leads to it, and it goes on to one place.
static bool wf_choose_is_arm(const WfOptFunc* fn, uint32_t b)
{
    const WfOptBlock* const blk = &fn->blocks[b];
    return blk->pred_count == 1 && blk->succ_count == 1 && blk->phi_count == 0 && blk->inst_count <= BUSTER_WF_CHOOSE_ROWS && (blk->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0 &&
           fn->insts[blk->inst_off + blk->inst_count - 1].op == WF_IR_OP_BR;
}

// Finds the rows of arm A that count: what it writes to homes, the values of the phis of block J, where it is the predecessor number ORD, and what those read.
static void wf_choose_live(const WfOptFunc* fn, WfChooseArm* a, uint32_t j, uint32_t ord)
{
    const WfOptBlock* const blk = &fn->blocks[a->block];
    const uint32_t first = blk->inst_off;
    const uint32_t n = blk->inst_count - 1;
    a->live = 0;
    a->price = 0;
    for (uint32_t h = blk->hw_off; h < blk->hw_off + blk->hw_count; h += 1)
    {
        const uint32_t k = fn->home_writes[h].val - first;
        a->live |= k < n ? (uint32_t)1 << k : 0;
    }
    for (uint32_t p = fn->blocks[j].inst_off; p < fn->blocks[j].inst_off + fn->blocks[j].phi_count; p += 1)
    {
        const uint32_t k = (ord == 0 ? fn->insts[p].op0 : fn->insts[p].op1) - first;
        a->live |= k < n ? (uint32_t)1 << k : 0;
    }
    for (uint32_t k = n; k-- > 0;)
    {
        const WfOptInst in = fn->insts[first + k];
        // A row that nobody reads is left out, if it's only there for its value.
        const bool value = (wf_ir_op_traits[in.op] & WF_IR_TR_PURE) != 0 || (in.op == WF_IR_OP_LOAD && (in.flags & BUSTER_WF_IR_F_VOLATILE) == 0);
        a->price += value ? 0 : BUSTER_WF_CHOOSE_NEVER;
        if ((a->live >> k & 1) != 0)
        {
            const uint8_t reads = wf_copy_operands[in.op];
            const uint32_t x = in.op0 - first;
            const uint32_t y = in.op1 - first;
            const uint32_t z = in.op2 - first;
            a->live |= (reads & 2) != 0 && x < n ? (uint32_t)1 << x : 0;
            a->live |= (reads & 4) != 0 && y < n ? (uint32_t)1 << y : 0;
            a->live |= (reads & 8) != 0 && z < n ? (uint32_t)1 << z : 0;
            a->price += wf_choose_price(fn, in);
        }
    }
}

static uint32_t wf_choose_find(const WfChooseWrites* w, uint32_t home)
{
    uint32_t k = 0;
    while (k < w->count && w->at[k].home != home)
    {
        k += 1;
    }
    return k;
}

static void wf_choose_write(WfChooseWrites* w, uint32_t home, uint32_t val)
{
    const uint32_t k = wf_choose_find(w, home);
    w->at[k] = (WfOptHomeWrite){ home, val };
    w->count += k == w->count ? 1 : 0;
}

// What V is behind the writes W: what they write to it, if it's a home.
static uint32_t wf_choose_read(const WfOptFunc* fn, const WfChooseWrites* w, uint32_t v)
{
    const uint32_t h = v - fn->inst_count;
    const uint32_t k = h < fn->home_count ? wf_choose_find(w, h) : w->count;
    return k < w->count ? w->at[k].val : v;
}

static WfOptInst wf_choose_reads(const WfOptFunc* fn, const WfChooseWrites* w, WfOptInst in)
{
    const uint8_t reads = wf_copy_operands[in.op];
    in.op0 = (reads & 2) != 0 ? wf_choose_read(fn, w, in.op0) : in.op0;
    in.op1 = (reads & 4) != 0 ? wf_choose_read(fn, w, in.op1) : in.op1;
    in.op2 = (reads & 8) != 0 ? wf_choose_read(fn, w, in.op2) : in.op2;
    return in;
}

static bool wf_choose_const(const WfOptFunc* fn, uint32_t v, uint64_t n)
{
    return v < fn->inst_count && fn->insts[v].op == WF_IR_OP_ICONST && fn->aux[v].imm_u64 == n;
}

// Whether V says whether some value is odd, or even.
static bool wf_choose_is_odd(const WfOptFunc* fn, uint32_t v)
{
    const WfOptInst in = v < fn->inst_count ? fn->insts[v] : (WfOptInst){ .op = WF_IR_OP_NOP };
    const uint32_t bits = in.op == WF_IR_OP_ICMP && wf_ir_aux_lo(fn->aux[v].imm_u64) <= WF_IR_ICMP_NE && wf_choose_const(fn, in.op1, 0) ? in.op0 : fn->inst_count;
    return bits < fn->inst_count && fn->insts[bits].op == WF_IR_OP_AND && (wf_choose_const(fn, fn->insts[bits].op1, 1) || wf_choose_const(fn, fn->insts[bits].op0, 1));
}

// Whether V says that two floating point values are equal, or that they aren't. That takes two flags, and so a jump even for a truth value.
static bool wf_choose_two_flags(const WfOptFunc* fn, uint32_t v)
{
    const uint32_t kind = v < fn->inst_count && fn->insts[v].op == WF_IR_OP_FCMP ? wf_ir_aux_lo(fn->aux[v].imm_u64) & BUSTER_WF_IR_FCMP_PRED_MASK : WF_IR_FCMP_COUNT;
    return kind == WF_IR_FCMP_OEQ || kind == WF_IR_FCMP_UNE;
}

// The row that is YES if TEST holds and else NO, which differ. A truth value beside a constant is a bit of logic.
static WfOptInst wf_choose_select(const WfOptFunc* fn, uint8_t ty, uint32_t test, uint32_t yes, uint32_t no)
{
    WfOptInst in = { .op = WF_IR_OP_SELECT, .ty = ty, .op0 = test, .op1 = yes, .op2 = no };
    if (ty == WF_IR_TY_I1 && wf_choose_const(fn, no, 0))
    {
        in = (WfOptInst){ .op = WF_IR_OP_AND, .ty = ty, .op0 = test, .op1 = yes, .op2 = BUSTER_WF_IR_VAL_NONE };
    }
    else if (ty == WF_IR_TY_I1 && wf_choose_const(fn, yes, 1))
    {
        in = (WfOptInst){ .op = WF_IR_OP_OR, .ty = ty, .op0 = test, .op1 = no, .op2 = BUSTER_WF_IR_VAL_NONE };
    }
    else if (ty != WF_IR_TY_I1 && ty != WF_IR_TY_PTR && wf_choose_const(fn, yes, 1) && wf_choose_const(fn, no, 0))
    {
        in = (WfOptInst){ .op = WF_IR_OP_ZEXT, .ty = ty, .op0 = test, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE };
    }
    return in;
}

// Makes one block of B, which ends with a test, the ARMS for its two ways and, if nothing else leads to it, J where they meet.
static void wf_choose_merge(WfChoose* w, uint32_t b, const WfChooseArm* arms, uint32_t j, bool whole)
{
    WfOptFunc* const fn = w->fn;
    WfOptBlock* const blk = &fn->blocks[b];
    WfOptBlock* const join = &fn->blocks[j];
    const uint32_t test = fn->insts[blk->inst_off + blk->inst_count - 1].op0;
    uint32_t at = blk->inst_off + blk->inst_count - 1;
    uint32_t end = at + 1;
    WfChooseWrites before = { .count = 0 };
    WfChooseWrites sides[2];
    WfOptInst rows[2 * BUSTER_WF_CHOOSE_ROWS];
    WfOptInstAux aux[2 * BUSTER_WF_CHOOSE_ROWS];
    uint32_t moved[2][BUSTER_WF_CHOOSE_ROWS];
    uint32_t count = 0;
    for (uint32_t h = blk->hw_off; h < blk->hw_off + blk->hw_count; h += 1)
    {
        wf_choose_write(&before, fn->home_writes[h].home, fn->home_writes[h].val);
    }
    uint32_t phis[2][BUSTER_WF_CHOOSE_SELECTS];
    uint32_t writes[2] = { UINT32_MAX, UINT32_MAX };
    const uint32_t joined = join->hw_off;
    for (uint32_t s = 0; s < 2; s += 1)
    {
        const uint32_t arm = arms[s].block;
        writes[s] = arm != UINT32_MAX && fn->blocks[arm].hw_count != 0 ? fn->blocks[arm].hw_off : writes[s];
        const WfOptBlock* const from = &fn->blocks[arm != UINT32_MAX ? arm : b];
        const uint32_t first = arm != UINT32_MAX ? from->inst_off : UINT32_MAX;
        const uint32_t n = arm != UINT32_MAX ? from->inst_count - 1 : 0;
        for (uint32_t k = 0; k < n; k += 1)
        {
            if ((arms[s].live >> k & 1) != 0)
            {
                WfOptInst in = wf_choose_reads(fn, &before, fn->insts[first + k]);
                const uint8_t reads = wf_copy_operands[in.op];
                in.op0 = (reads & 2) != 0 && in.op0 - first < n ? moved[s][in.op0 - first] : in.op0;
                in.op1 = (reads & 4) != 0 && in.op1 - first < n ? moved[s][in.op1 - first] : in.op1;
                in.op2 = (reads & 8) != 0 && in.op2 - first < n ? moved[s][in.op2 - first] : in.op2;
                // It may not be asked for now, and then it may overflow.
                in.flags = (wf_ir_op_traits[in.op] & WF_IR_TR_INT_WRAP) != 0 ? BUSTER_WF_IR_F_WRAP : 0;
                rows[count] = in;
                aux[count] = fn->aux[first + k];
                moved[s][k] = at + count;
                count += 1;
            }
        }
        sides[s] = before;
        for (uint32_t h = from->hw_off; arm != UINT32_MAX && h < from->hw_off + from->hw_count; h += 1)
        {
            const uint32_t val = fn->home_writes[h].val;
            wf_choose_write(&sides[s], fn->home_writes[h].home, val - first < n ? moved[s][val - first] : wf_choose_read(fn, &before, val));
        }
        // The arms' order among J's predecessors is that of their numbers.
        for (uint32_t p = 0; p < join->phi_count; p += 1)
        {
            const uint32_t pred = arm != UINT32_MAX ? arm : b;
            const uint32_t val = fn->preds[join->pred_off] == pred ? fn->insts[join->inst_off + p].op0 : fn->insts[join->inst_off + p].op1;
            phis[s][p] = val - first < n ? moved[s][val - first] : wf_choose_read(fn, &sides[s], val);
        }
        end += arm != UINT32_MAX ? n + 1 : 0;
    }
    memcpy(fn->insts + at, rows, count * sizeof(*rows));
    memcpy(fn->aux + at, aux, count * sizeof(*aux));
    at += count;
    // A home that only one side writes keeps on the other what it has.
    WfChooseWrites after = { .count = 0 };
    for (uint32_t s = 0; s < 2; s += 1)
    {
        for (uint32_t k = 0; k < sides[s].count; k += 1)
        {
            const uint32_t home = sides[s].at[k].home;
            if (wf_choose_find(&after, home) == after.count)
            {
                const uint32_t yes = wf_choose_read(fn, &sides[0], fn->inst_count + home);
                const uint32_t no = wf_choose_read(fn, &sides[1], fn->inst_count + home);
                uint32_t val = yes;
                if (yes != no)
                {
                    fn->insts[at] = wf_choose_select(fn, fn->home_tys[home], test, yes, no);
                    fn->aux[at] = (WfOptInstAux){ 0 };
                    val = at;
                    at += 1;
                }
                wf_choose_write(&after, home, val);
            }
        }
    }
    for (uint32_t s = 0; s < 2; s += 1)
    {
        if (arms[s].block != UINT32_MAX)
        {
            WfOptBlock* const gone = &fn->blocks[arms[s].block];
            gone->pred_count = 0;
            gone->succ_count = 0;
            gone->hw_count = 0;
            gone->inst_count = 0;
        }
    }
    if (whole)
    {
        for (uint32_t k = at; k < end; k += 1)
        {
            fn->insts[k] = (WfOptInst){ .op = WF_IR_OP_NOP, .ty = WF_IR_TY_VOID, .op0 = BUSTER_WF_IR_VAL_NONE, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE };
            fn->aux[k] = (WfOptInstAux){ 0 };
        }
        const uint32_t last = join->inst_off + join->inst_count;
        for (uint32_t k = join->inst_off; k < last; k += 1)
        {
            const uint32_t p = k - join->inst_off;
            if (p < join->phi_count)
            {
                const uint32_t yes = phis[0][p];
                const uint32_t no = phis[1][p];
                const uint8_t ty = fn->insts[k].ty;
                fn->insts[k] = yes != no ? wf_choose_select(fn, ty, test, yes, no)
                                         : (WfOptInst){ .op = WF_IR_OP_BITCAST, .ty = ty, .op0 = yes, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE };
                fn->aux[k] = (WfOptInstAux){ 0 };
            }
            else if (after.count != 0)
            {
                const WfOptInst in = fn->insts[k];
                const bool calls = in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND || in.op == WF_IR_OP_SYSCALL;
                const uint32_t from = wf_ir_aux_lo(fn->aux[k].imm_u64);
                for (uint32_t c = from; calls && c < from + wf_ir_aux_hi(fn->aux[k].imm_u64); c += 1)
                {
                    fn->call_args[c] = wf_choose_read(fn, &after, fn->call_args[c]);
                }
                fn->insts[k] = wf_choose_reads(fn, &after, in);
            }
        }
        const WfChooseWrites here = after;
        for (uint32_t h = join->hw_off; h < join->hw_off + join->hw_count; h += 1)
        {
            wf_choose_write(&after, fn->home_writes[h].home, wf_choose_read(fn, &here, fn->home_writes[h].val));
        }
        blk->inst_count = last - blk->inst_off;
        blk->succ_off = join->succ_off;
        blk->succ_count = join->succ_count;
        for (uint32_t s = 0; s < join->succ_count; s += 1)
        {
            const WfOptBlock* const to = &fn->blocks[fn->succs[join->succ_off + s]];
            for (uint32_t p = to->pred_off; p < to->pred_off + to->pred_count; p += 1)
            {
                fn->preds[p] = fn->preds[p] == j ? b : fn->preds[p];
            }
        }
        join->pred_count = 0;
        join->succ_count = 0;
        join->phi_count = 0;
        join->hw_count = 0;
        join->inst_count = 0;
    }
    else
    {
        for (uint32_t k = at; k + 1 < end; k += 1)
        {
            fn->insts[k] = (WfOptInst){ .op = WF_IR_OP_NOP, .ty = WF_IR_TY_VOID, .op0 = BUSTER_WF_IR_VAL_NONE, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE };
            fn->aux[k] = (WfOptInstAux){ 0 };
        }
        blk->inst_count = end - blk->inst_off;
        // J loses one of its two predecessors here. The last one takes its place.
        uint32_t kept = UINT32_MAX;
        for (uint32_t p = 0; p < join->pred_count; p += 1)
        {
            const uint32_t pred = fn->preds[join->pred_off + p];
            if (pred == b || pred == arms[0].block || pred == arms[1].block)
            {
                if (kept == UINT32_MAX)
                {
                    kept = p;
                    fn->preds[join->pred_off + p] = b;
                }
                else
                {
                    const uint32_t old = join->pred_count - 1;
                    const uint32_t other = fn->preds[join->pred_off + old];
                    fn->preds[join->pred_off + p] = other;
                    for (uint32_t s = 0; p != old && s < fn->blocks[other].succ_count; s += 1)
                    {
                        uint32_t ord = 0;
                        if (wf_opt_term_succ_at(fn, other, s, &ord) == j && ord == old)
                        {
                            wf_opt_term_set_edge_ord(fn, other, s, p);
                        }
                    }
                    join->pred_count = old;
                    break;
                }
            }
        }
        fn->insts[end - 1] = (WfOptInst){ .op = WF_IR_OP_BR, .ty = WF_IR_TY_VOID, .op0 = BUSTER_WF_IR_VAL_NONE, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE };
        fn->aux[end - 1] = (WfOptInstAux){ .imm_u64 = wf_ir_aux_pack(j, kept) };
        blk->succ_count = 1;
        fn->succs[blk->succ_off] = j;
    }
    // The writes of the blocks stand one behind the other. A block that has none has no place among them.
    uint32_t h = blk->hw_count != 0 ? blk->hw_off : UINT32_MAX;
    for (uint32_t s = 0; s < 2 && blk->hw_count == 0; s += 1)
    {
        h = writes[s] < h ? writes[s] : h;
    }
    h = h == UINT32_MAX ? joined : h;
    blk->hw_off = after.count != 0 ? h : 0;
    for (uint32_t k = 0; k < after.count; k += 1)
    {
        fn->home_writes[h] = after.at[k];
        h += 1;
    }
    blk->hw_count = after.count;
}

// Looks at block B, and turns its branch into selections if that is likely to pay.
static void wf_choose_block(WfChoose* w, uint32_t b)
{
    const WfOptFunc* const fn = w->fn;
    const WfOptBlock* const blk = &fn->blocks[b];
    const WfOptInst in = fn->insts[blk->inst_off + blk->inst_count - 1];
    const uint32_t yes = in.op1;
    const uint32_t no = in.op2;
    const bool first = yes > b && wf_choose_is_arm(fn, yes);
    const bool second = no > b && wf_choose_is_arm(fn, no);
    const uint32_t to = first ? fn->succs[fn->blocks[yes].succ_off] : UINT32_MAX;
    const uint32_t too = second ? fn->succs[fn->blocks[no].succ_off] : UINT32_MAX;
    WfChooseArm arms[2] = { { UINT32_MAX, 0, 0 }, { UINT32_MAX, 0, 0 } };
    uint32_t j = UINT32_MAX;
    if (yes == no)
    {
        // Both ways are one.
    }
    else if (first && to == no)
    {
        arms[0].block = yes;
        j = no;
    }
    else if (second && too == yes)
    {
        arms[1].block = no;
        j = yes;
    }
    else if (first && second && to == too)
    {
        arms[0].block = yes;
        arms[1].block = no;
        j = to;
    }
    if (j != UINT32_MAX && j > b)
    {
        const WfOptBlock* const join = &fn->blocks[j];
        uint32_t end = blk->inst_off + blk->inst_count;
        uint32_t writes = blk->hw_off + blk->hw_count;
        uint32_t homes = blk->hw_count;
        bool good = true;
        uint32_t price = 0;
        uint32_t rows = 1;
        for (uint32_t k = 0; k < 2; k += 1)
        {
            // In the order of their rows.
            const uint32_t s = arms[1].block < arms[0].block ? 1 - k : k;
            if (arms[s].block != UINT32_MAX)
            {
                const WfOptBlock* const arm = &fn->blocks[arms[s].block];
                good = good && arm->inst_off == end && (arm->hw_count == 0 || homes == 0 || arm->hw_off == writes);
                end += arm->inst_count;
                writes = arm->hw_count != 0 ? arm->hw_off + arm->hw_count : writes;
                homes += arm->hw_count;
                rows += arm->inst_count;
            }
        }
        // Behind a jump out of an arm can be code that nothing leads to, and that reads what the arm has computed.
        uint32_t next = arms[0].block != UINT32_MAX && (arms[1].block == UINT32_MAX || arms[0].block > arms[1].block) ? arms[0].block + 1 : arms[1].block + 1;
        while (next < fn->block_count && fn->blocks[next].inst_count == 0)
        {
            next += 1;
        }
        good = good && (next == fn->block_count || next == j || fn->blocks[next].pred_count != 0) && !wf_choose_two_flags(fn, in.op0);
        const bool whole = join->pred_count == 2 && join->inst_off == end && (join->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0 && (join->hw_count == 0 || homes == 0 || join->hw_off == writes);
        homes += whole ? join->hw_count : 0;
        good = good && homes <= BUSTER_WF_CHOOSE_WRITES && (whole || join->phi_count == 0) && join->phi_count <= BUSTER_WF_CHOOSE_SELECTS;
        uint32_t live = 0;
        for (uint32_t s = 0; s < 2 && good; s += 1)
        {
            if (arms[s].block != UINT32_MAX)
            {
                wf_choose_live(fn, &arms[s], j, fn->preds[join->pred_off] == arms[s].block ? 0 : 1);
                price += arms[s].price;
                live += (uint32_t)_mm_popcnt_u32(arms[s].live);
            }
        }
        uint32_t selects = 0;
        for (uint32_t p = 0; p < join->phi_count && good; p += 1)
        {
            const WfOptInst phi = fn->insts[join->inst_off + p];
            good = phi.op == WF_IR_OP_PHI2 && (BUSTER_WF_CHOOSE_TYPES >> phi.ty & 1) != 0;
            selects += 1;
        }
        uint32_t written = 0;
        for (uint32_t s = 0; s < 2 && good; s += 1)
        {
            const WfOptBlock* const arm = &fn->blocks[arms[s].block != UINT32_MAX ? arms[s].block : b];
            for (uint32_t h = arm->hw_off; arms[s].block != UINT32_MAX && h < arm->hw_off + arm->hw_count; h += 1)
            {
                good = good && (BUSTER_WF_CHOOSE_TYPES >> fn->home_tys[fn->home_writes[h].home] & 1) != 0;
                written += 1; // one that both arms write counts twice, and leaves room
            }
        }
        // The home's selections need rows of their own, and a jump to J one more.
        good = good && price <= (wf_choose_is_odd(fn, in.op0) ? BUSTER_WF_CHOOSE_ODD : BUSTER_WF_CHOOSE_PRICE) && selects + written <= BUSTER_WF_CHOOSE_SELECTS && live + written + (whole ? 0 : 1) <= rows;
        if (good)
        {
            w->fn = wf_private(w->arena, w->fn, w->saved, w->shared, &w->full);
            if (!w->full)
            {
                wf_choose_merge(w, b, arms, j, whole);
                w->count += 1;
            }
        }
    }
}

// Turns the short branches of R's function into selections, in a copy if *SHARED (wf_private). Returns whether there was one.
static bool wf_choose_run(WfOptIrArena* arena, const WfValues* r, WfOptFunc** saved, bool* shared)
{
    WfOptFunc* const fn = r->fn;
    WfChoose w = { .arena = arena, .rows = r, .fn = fn, .saved = saved, .shared = shared };
    // From the last arm on, since a branch's arms and where they meet come behind it: those inside are done first.
    for (uint32_t word = (fn->block_count + 63) / 64; word-- > 0;)
    {
        uint64_t left = r->arms[word];
        while (left != 0 && !w.full)
        {
            const uint32_t x = (word << 6) + 63 - (uint32_t)_lzcnt_u64(left);
            left &= ~((uint64_t)1 << (x & 63));
            const WfOptBlock* const arm = &fn->blocks[x];
            const uint32_t b = fn->preds[arm->pred_off];
            const WfOptBlock* const blk = &fn->blocks[b];
            if (blk->succ_count == 2 && fn->insts[blk->inst_off + blk->inst_count - 1].op == WF_IR_OP_COND_BR)
            {
                const uint32_t other = fn->succs[blk->succ_off] == x ? fn->succs[blk->succ_off + 1] : fn->succs[blk->succ_off];
                const uint32_t to = fn->succs[arm->succ_off];
                // Of two arms the first one asks, when what is inside of both is done.
                const uint32_t count = w.count;
                if (to == other || (x < other && wf_choose_is_arm(fn, other) && fn->succs[fn->blocks[other].succ_off] == to))
                {
                    wf_choose_block(&w, b);
                }
                if (w.count != count && b != 0 && wf_choose_is_arm(fn, b) && fn->preds[blk->pred_off] < b && !wf_values_any(r->writes, blk->inst_off, blk->inst_off + blk->inst_count))
                {
                    r->arms[b >> 6] |= (uint64_t)1 << (b & 63);
                    left |= b >> 6 == word ? (uint64_t)1 << (b & 63) : 0;
                }
            }
        }
    }
    uint32_t at = 0;
    for (uint32_t b = 0; b < fn->block_count && w.count != 0; b += 1)
    {
        fn->blocks[b].inst_off = at; // those that are gone stand where the next one does
        at += fn->blocks[b].inst_count;
    }
    return w.count != 0;
}
