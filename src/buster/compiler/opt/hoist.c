// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What is the same in each turn of a loop, computed once in front of it (#7030): integer and floating point operations whose operands don't change in the loop,
// and loads that nothing in it can write to. Runs on B1's rows before B2, when short branches are gone already.
//
// The rows go to the end of the block that leads into the loop, which has no other way out. Loops are looked at from the outside in, so a row goes as far out as it
// can at once.
//   - A row that could fault runs there only if it would have run anyway. That is so in the loop's first block. The block behind the first one's test runs only
//     if there is a turn. So that test is copied in front of the loop, and the rows go behind the copy, to a block of their own. The
//     loop then starts behind its test, and has it at the end of each turn.
//   - Which rows are worth it: those that take an instruction. An address's distance and an index's scale go along with what needs them, and stay otherwise. A
//     constant is made again where it's needed.
//   - Each value holds a register for the whole loop. So a loop takes BUSTER_WF_HOIST_VALUES of them, and none if it calls a function, which leaves only
//     five registers, or if it has many variables already.
#pragma once

#include <buster/compiler/opt/values.c>

#define BUSTER_WF_HOIST_VALUES 6
#define BUSTER_WF_HOIST_HOMES 10  // variables that the loop changes
#define BUSTER_WF_HOIST_STORES 8  // that are compared with each load
#define BUSTER_WF_HOIST_TEST 6    // rows of a loop's test that are worth a copy
#define BUSTER_WF_HOIST_BLOCKS 64 // of a loop
#define BUSTER_WF_HOIST_LOOPS 256 // of a function

typedef struct WfHoistLoop WfHoistLoop;
struct WfHoistLoop
{
    uint32_t head;
    uint32_t from;    // the block in front
    uint32_t inside;  // the one that its test goes on to, if the test is copied
    uint32_t outside; // and the one behind the loop
    uint32_t front;   // the new block behind the copy, or FROM
    uint32_t last;    // the loop's block with the highest number
    bool guarded;
};

typedef struct WfHoist WfHoist;
struct WfHoist
{
    WfValues values; // for what loads and stores say about places: FN, and TAKE, where each row is itself
    const WfOptFunc* fn;
    uint32_t* state;   // of each row: for which loop it was looked at, and what came out
    uint32_t* seen;    // for each block, the last loop that it's in
    uint32_t* written; // for each home, the last loop that writes it
    uint32_t* to;      // for each row, 1 + the loop that it goes in front of, and the highest bit for the block behind the copy of the test
    uint32_t* body;    // the current loop's blocks
    uint32_t count;
    uint64_t budget; // rows that may still be searched for readers of tests
    WfHoistLoop* loops;
    uint32_t loop_count;
    uint32_t moved;
};

// State of a row: twice the number of the loop, and 1 if the row is the same in each turn. One that isn't of the loop has to stand before it, whose first row is START: code that
// nothing leads to can jump into a loop, and read what never was there.
static bool wf_hoist_same(const WfHoist* w, uint32_t v, uint32_t loop, uint32_t start)
{
    const uint32_t n = w->fn->inst_count;
    return v == BUSTER_WF_IR_VAL_NONE ? true : v >= n ? w->written[v - n] != loop : w->to[v] != 0 || v < start || w->state[v] == 2 * loop + 1;
}

// What an operation is for the pass: 0 stays, 1 goes along, 2 is worth it, 3 is worth it but could fault.
static uint32_t wf_hoist_kind(const WfOptFunc* fn, uint32_t i)
{
    const WfOptInst in = fn->insts[i];
    const bool held = (BUSTER_WF_VALUES_TYPES >> in.ty & 1) != 0 && (in.flags & BUSTER_WF_IR_F_FP_FENV) == 0;
    const bool constant = in.op1 < fn->inst_count && fn->insts[in.op1].op == WF_IR_OP_ICONST;
    uint32_t kind = 0;
    if (!held || (in.op == WF_IR_OP_LOAD && in.flags != 0))
    {
        // It stays.
    }
    else if (in.op == WF_IR_OP_LOAD || (in.op >= WF_IR_OP_SDIV && in.op <= WF_IR_OP_UREM))
    {
        kind = 3;
    }
    else if (in.op == WF_IR_OP_ICONST || in.op == WF_IR_OP_SYMADDR || in.op == WF_IR_OP_PTRTOINT || in.op == WF_IR_OP_INTTOPTR || in.op == WF_IR_OP_TRUNC ||
             (in.op == WF_IR_OP_PTRADD && constant) || (in.op == WF_IR_OP_SHL && constant && fn->aux[in.op1].imm_u64 <= 3))
    {
        kind = 1;
    }
    else if ((in.op >= WF_IR_OP_ADD && in.op <= WF_IR_OP_NOT) || in.op == WF_IR_OP_ZEXT || in.op == WF_IR_OP_SEXT || in.op == WF_IR_OP_PTRADD || in.op == WF_IR_OP_SMULH ||
             in.op == WF_IR_OP_UMULH || (in.op >= WF_IR_OP_FADD && in.op <= WF_IR_OP_FNEG) || (in.op >= WF_IR_OP_FPTRUNC && in.op <= WF_IR_OP_UITOFP))
    {
        kind = 2;
    }
    return kind;
}

// Finds the blocks of the loop with the header H, as number LOOP. False if it has another way in, is large, or there is no one block in front of it that leads only here.
static bool wf_hoist_blocks(WfHoist* w, uint32_t h, uint32_t loop, uint32_t* from)
{
    const WfOptFunc* const fn = w->fn;
    bool ok = true;
    uint32_t done = 1;
    w->count = 1;
    w->body[0] = h;
    w->seen[h] = loop;
    *from = UINT32_MAX;
    const WfOptBlock* const head = &fn->blocks[h];
    for (uint32_t p = head->pred_off; p < head->pred_off + head->pred_count && ok; p += 1)
    {
        const uint32_t b = fn->preds[p];
        if (b < h)
        {
            ok = *from == UINT32_MAX && fn->blocks[b].succ_count == 1;
            *from = b;
        }
        else if (w->seen[b] != loop)
        {
            ok = w->count < BUSTER_WF_HOIST_BLOCKS;
            w->body[ok ? w->count : 0] = b;
            w->count += ok ? 1 : 0;
            w->seen[b] = loop;
        }
    }
    for (; done < w->count && ok; done += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[w->body[done]];
        ok = (blk->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0;
        for (uint32_t p = blk->pred_off; p < blk->pred_off + blk->pred_count && ok; p += 1)
        {
            const uint32_t b = fn->preds[p];
            if (w->seen[b] != loop)
            {
                ok = b > h && w->count < BUSTER_WF_HOIST_BLOCKS;
                w->body[ok ? w->count : 0] = b;
                w->count += ok ? 1 : 0;
                w->seen[b] = loop;
            }
        }
    }
    return ok && *from != UINT32_MAX && (head->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0;
}

// Whether the test of loop L, whose blocks were found, may be copied in front of it. What the test computes may not be read elsewhere, since the loop then starts behind it.
static bool wf_hoist_guards(WfHoist* w, WfHoistLoop* l, uint32_t loop)
{
    const WfOptFunc* const fn = w->fn;
    const WfOptBlock* const head = &fn->blocks[l->head];
    const uint32_t first = head->inst_off;
    const uint32_t last = first + head->inst_count - 1;
    bool ok = fn->insts[last].op == WF_IR_OP_COND_BR && head->hw_count == 0 && head->phi_count == 0 && l->from != l->head;
    if (ok)
    {
        const uint32_t yes = fn->insts[last].op1;
        const uint32_t no = fn->insts[last].op2;
        const bool in = w->seen[yes] == loop;
        l->inside = in ? yes : no;
        l->outside = in ? no : yes;
        const WfOptBlock* const inside = &fn->blocks[l->inside];
        const WfOptBlock* const outside = &fn->blocks[l->outside];
        ok = in != (w->seen[no] == loop) && inside->pred_count == 1 && inside->phi_count == 0 && l->inside != l->head && outside->phi_count == 0 &&
             ((inside->flags | outside->flags) & BUSTER_WF_BB_ADDR_TAKEN) == 0;
    }
    uint32_t rows = 0;
    for (uint32_t i = first; i < last && ok; i += 1)
    {
        const WfOptInst in = fn->insts[i];
        const bool stays = w->to[i] == 0;
        rows += stays && in.op != WF_IR_OP_ICONST && in.op != WF_IR_OP_NOP ? 1 : 0;
        ok = !stays || (wf_ir_op_traits[in.op] & WF_IR_TR_PURE) != 0 || (in.op == WF_IR_OP_LOAD && in.flags == 0);
    }
    ok = ok && rows <= BUSTER_WF_HOIST_TEST;
    // The rows of the test that stay have no readers but the test itself.
    ok = ok && w->budget >= fn->inst_count;
    w->budget -= ok ? fn->inst_count : 0;
    for (uint32_t i = 0; i < fn->inst_count && ok; i += 1)
    {
        const WfOptInst in = fn->insts[i];
        const uint8_t reads = wf_copy_operands[in.op];
        if (i - first > last - first)
        {
            const bool x = (reads & 2) != 0 && in.op0 - first < last - first && w->to[in.op0] == 0;
            const bool y = (reads & 4) != 0 && in.op1 - first < last - first && w->to[in.op1] == 0;
            const bool z = (reads & 8) != 0 && in.op2 - first < last - first && w->to[in.op2] == 0;
            ok = !(x || y || z);
        }
    }
    for (uint32_t i = 0; i < fn->phi_arg_count && ok; i += 1)
    {
        ok = fn->phi_args[i] - first >= last - first || w->to[fn->phi_args[i]] != 0;
    }
    for (uint32_t i = 0; i < fn->call_arg_count && ok; i += 1)
    {
        ok = fn->call_args[i] - first >= last - first || w->to[fn->call_args[i]] != 0;
    }
    for (uint32_t i = 0; i < fn->home_write_count && ok; i += 1)
    {
        ok = fn->home_writes[i].val - first >= last - first || w->to[fn->home_writes[i].val] != 0;
    }
    return ok;
}

// Marks row I of a loop with the header H, and what it needs to go along with it. WHERE is what TO gets. What the header has goes in front of the copy of its test, which
// may read it as well.
static void wf_hoist_take(WfHoist* w, uint32_t h, uint32_t i, uint32_t where)
{
    const WfOptFunc* const fn = w->fn;
    const WfOptBlock* const head = &fn->blocks[h];
    uint32_t todo[32];
    uint32_t count = 1;
    todo[0] = i;
    while (count != 0)
    {
        count -= 1;
        const uint32_t v = todo[count];
        const WfOptInst in = fn->insts[v];
        const uint8_t reads = wf_copy_operands[in.op];
        w->to[v] = v - head->inst_off < head->inst_count ? where & ~BUSTER_WF_COPY_NEW : where;
        w->moved += 1;
        const uint32_t ops[3] = { (reads & 2) != 0 ? in.op0 : BUSTER_WF_IR_VAL_NONE, (reads & 4) != 0 ? in.op1 : BUSTER_WF_IR_VAL_NONE, (reads & 8) != 0 ? in.op2 : BUSTER_WF_IR_VAL_NONE };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            const uint32_t x = ops[k];
            if (x < fn->inst_count && w->to[x] == 0 && w->state[x] == 2 * ((where & ~BUSTER_WF_COPY_NEW) - 1) + 1 && count < 32)
            {
                todo[count] = x;
                count += 1;
            }
        }
    }
}

// How many rows row I takes along, itself included, up to 32.
static uint32_t wf_hoist_size(const WfHoist* w, uint32_t i, uint32_t loop)
{
    const WfOptFunc* const fn = w->fn;
    uint32_t todo[32];
    uint32_t count = 1;
    uint32_t size = 0;
    todo[0] = i;
    while (count != 0 && size < 32)
    {
        count -= 1;
        const WfOptInst in = fn->insts[todo[count]];
        const uint8_t reads = wf_copy_operands[in.op];
        size += 1;
        const uint32_t ops[3] = { (reads & 2) != 0 ? in.op0 : BUSTER_WF_IR_VAL_NONE, (reads & 4) != 0 ? in.op1 : BUSTER_WF_IR_VAL_NONE, (reads & 8) != 0 ? in.op2 : BUSTER_WF_IR_VAL_NONE };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            if (ops[k] < fn->inst_count && w->to[ops[k]] == 0 && w->state[ops[k]] == 2 * loop + 1)
            {
                size = count < 29 ? size : 32;
                todo[count < 29 ? count : 0] = ops[k];
                count += count < 29 ? 1 : 0;
            }
        }
    }
    return size;
}

// Looks at the loop with the header H, and marks what goes in front of it.
static void wf_hoist_loop(WfHoist* w, uint32_t h)
{
    const WfOptFunc* const fn = w->fn;
    const uint32_t loop = w->loop_count;
    WfHoistLoop l = { .head = h, .front = UINT32_MAX };
    uint32_t stores[BUSTER_WF_HOIST_STORES];
    uint32_t store_count = 0;
    uint32_t homes = 0;
    bool writes = false; // more than STORES says
    bool calls = false;
    bool ok = wf_hoist_blocks(w, h, loop + 1, &l.from);
    l.last = h;
    for (uint32_t k = 0; k < w->count && ok; k += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[w->body[k]];
        l.last = w->body[k] > l.last ? w->body[k] : l.last;
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1)
        {
            const uint8_t op = fn->insts[i].op;
            w->state[i] = 2 * loop + 2;
            if ((wf_values_ops[op] & BUSTER_WF_VALUES_WRITES) != 0)
            {
                calls = calls || (wf_ir_op_traits[op] & WF_IR_TR_NONLEAF_CALL) != 0 || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET;
                writes = writes || op != WF_IR_OP_STORE || store_count == BUSTER_WF_HOIST_STORES;
                stores[store_count < BUSTER_WF_HOIST_STORES ? store_count : 0] = i;
                store_count += writes ? 0 : 1;
            }
        }
        for (uint32_t x = blk->hw_off; x < blk->hw_off + blk->hw_count; x += 1)
        {
            homes += w->written[fn->home_writes[x].home] != loop + 1 ? 1 : 0;
            w->written[fn->home_writes[x].home] = loop + 1;
        }
    }
    uint32_t values = 0;
    uint32_t waiting[BUSTER_WF_HOIST_VALUES]; // rows that could fault, behind the test
    uint32_t waits = 0;
    if (ok && !calls && homes <= BUSTER_WF_HOIST_HOMES)
    {
        const uint32_t inside = fn->insts[fn->blocks[h].inst_off + fn->blocks[h].inst_count - 1].op == WF_IR_OP_COND_BR && fn->blocks[h].succ_count == 2
                                    ? fn->succs[fn->blocks[h].succ_off + (w->seen[fn->succs[fn->blocks[h].succ_off]] == loop + 1 ? 0 : 1)]
                                    : UINT32_MAX;
        const uint32_t start = fn->blocks[h].inst_off;
        // In the order of the blocks' numbers, in which operands come first. Two rounds: what is the same, then which of it is worth it.
        for (uint32_t b = h; b <= l.last; b += 1)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && w->seen[b] == loop + 1; i += 1)
            {
                const WfOptInst in = fn->insts[i];
                const uint8_t reads = wf_copy_operands[in.op];
                const uint32_t kind = w->to[i] == 0 ? wf_hoist_kind(fn, i) : 0;
                bool same = kind != 0 && ((reads & 2) == 0 || wf_hoist_same(w, in.op0, loop + 1, start)) && ((reads & 4) == 0 || wf_hoist_same(w, in.op1, loop + 1, start)) &&
                            ((reads & 8) == 0 || wf_hoist_same(w, in.op2, loop + 1, start));
                if (same && kind == 3)
                {
                    same = b == h || b == inside;
                    const WfValuesPlace place = in.op == WF_IR_OP_LOAD ? wf_values_place(wf_values_rows(&w->values), in.op0) : (WfValuesPlace){ 0 };
                    for (uint32_t s = 0; s < store_count && same && in.op == WF_IR_OP_LOAD; s += 1)
                    {
                        same = wf_values_apart(&w->values, stores[s], i, place, true);
                    }
                    same = same && !(writes && in.op == WF_IR_OP_LOAD);
                }
                w->state[i] = same ? 2 * (loop + 1) + 1 : w->state[i];
            }
        }
        for (uint32_t b = h; b <= l.last; b += 1)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            // From the last row on, so that one comes before what it needs.
            for (uint32_t i = blk->inst_off + blk->inst_count; i-- > blk->inst_off && w->seen[b] == loop + 1;)
            {
                if (w->to[i] == 0 && w->state[i] == 2 * (loop + 1) + 1 && values + waits < BUSTER_WF_HOIST_VALUES)
                {
                    const uint32_t kind = wf_hoist_kind(fn, i);
                    const bool faults = kind == 3 && b != h;
                    if (kind >= 2 && wf_hoist_size(w, i, loop + 1) < 32)
                    {
                        if (faults)
                        {
                            waiting[waits] = i;
                            waits += 1;
                        }
                        else
                        {
                            wf_hoist_take(w, h, i, loop + 2);
                            values += 1;
                        }
                    }
                }
            }
        }
        l.front = values != 0 ? l.from : UINT32_MAX;
        if (waits != 0 && wf_hoist_guards(w, &l, loop + 1))
        {
            l.guarded = true;
            for (uint32_t k = 0; k < waits; k += 1)
            {
                if (w->to[waiting[k]] == 0)
                {
                    wf_hoist_take(w, h, waiting[k], (loop + 2) | BUSTER_WF_COPY_NEW);
                }
            }
        }
    }
    w->loops[loop] = l;
    w->loop_count += 1;
}

typedef struct WfHoistCopy WfHoistCopy;
struct WfHoistCopy
{
    WfCopy copy;
    const WfHoist* plan;
};

// The value that V, which is the same in each turn of the loop behind block FROM, has at the end of FROM's rows: what FROM writes to it, if it's a home.
static uint32_t wf_hoist_at(const WfOptFunc* fn, uint32_t from, uint32_t v)
{
    const WfOptBlock* const blk = &fn->blocks[from];
    uint32_t out = v;
    for (uint32_t h = blk->hw_off; v >= fn->inst_count && v != BUSTER_WF_IR_VAL_NONE && h < blk->hw_off + blk->hw_count; h += 1)
    {
        out = fn->home_writes[h].home + fn->inst_count == v ? fn->home_writes[h].val : out;
    }
    return out;
}

// Writes row I of the source for the end of block FROM, whose writes to homes the row would see, or for a block behind it if not EARLY.
static uint32_t wf_hoist_emit(WfHoistCopy* w, uint32_t i, uint32_t from, bool early)
{
    const WfOptFunc* const fn = w->copy.src;
    WfOptInst in = fn->insts[i];
    const uint8_t reads = wf_copy_operands[in.op];
    in.op0 = early && (reads & 2) != 0 ? wf_hoist_at(fn, from, in.op0) : in.op0;
    in.op1 = early && (reads & 4) != 0 ? wf_hoist_at(fn, from, in.op1) : in.op1;
    in.op2 = early && (reads & 8) != 0 ? wf_hoist_at(fn, from, in.op2) : in.op2;
    return wf_rewrite_emit(&w->copy.out, in, fn->aux[i]);
}

// Writes the rows of loop L that go to WHERE, in their order.
static void wf_hoist_rows(WfHoistCopy* w, const WfHoistLoop* l, uint32_t where, bool early)
{
    const WfOptFunc* const fn = w->copy.src;
    for (uint32_t i = fn->blocks[l->head].inst_off; i < fn->blocks[l->last].inst_off + fn->blocks[l->last].inst_count; i += 1)
    {
        if (w->plan->to[i] == where)
        {
            w->copy.map[i] = wf_hoist_emit(w, i, l->from, early);
        }
    }
}

// Adds block B to those that lead to block TO, whose list moves to the end of all lists, and returns its place there.
static uint32_t wf_hoist_pred(WfOptFunc* fn, uint32_t to, uint32_t b)
{
    WfOptBlock* const blk = &fn->blocks[to];
    memmove(fn->preds + fn->pred_count, fn->preds + blk->pred_off, (size_t)blk->pred_count * sizeof(*fn->preds));
    blk->pred_off = fn->pred_count;
    fn->preds[blk->pred_off + blk->pred_count] = b;
    blk->pred_count += 1;
    fn->pred_count += blk->pred_count;
    return blk->pred_count - 1;
}

// Makes the copy of FN with the rows where they go.
static WfOptFunc* wf_hoist_copy(WfOptIrArena* arena, WfOptFunc* fn, const WfHoist* plan)
{
    WfHoistCopy w = { .copy.src = fn, .plan = plan };
    WfOptFunc* saved = NULL;
    uint32_t guards = 0;
    uint32_t room = 16;
    uint32_t edges = 0;
    for (uint32_t l = 0; l < plan->loop_count; l += 1)
    {
        guards += plan->loops[l].guarded ? 1 : 0;
        room += plan->loops[l].guarded ? fn->blocks[plan->loops[l].head].inst_count + 4 : 0;
        edges += plan->loops[l].guarded ? 2 + fn->blocks[plan->loops[l].inside].pred_count + 1 + fn->blocks[plan->loops[l].outside].pred_count + 1 + 2 * guards : 0;
    }
    bool ok = wf_copy_room(arena, &w.copy, room, guards, 0);
    WfOptFunc* const out = &w.copy.out.fn;
    if (ok && guards != 0)
    {
        bool full = false;
        out->pred_cap = fn->pred_count + edges;
        out->succ_cap = fn->succ_count + 3 * guards;
        out->preds = wf_opt_ir_arena_alloc(arena, ((size_t)out->pred_cap + 1) * sizeof(*out->preds), 64);
        out->succs = wf_opt_ir_arena_alloc(arena, ((size_t)out->succ_cap + 1) * sizeof(*out->succs), 64);
        out->switch_cases = wf_private_array(arena, fn->switch_cases, fn->switch_case_count, sizeof(*fn->switch_cases), &full);
        ok = out->preds != NULL && out->succs != NULL && !full;
        if (ok)
        {
            memcpy(out->preds, fn->preds, (size_t)fn->pred_count * sizeof(*out->preds));
            memcpy(out->succs, fn->succs, (size_t)fn->succ_count * sizeof(*out->succs));
        }
    }
    if (ok)
    {
        uint32_t* const at = wf_opt_ir_arena_alloc(arena, ((size_t)fn->block_count + 1) * sizeof(*at), 64); // 1 + the loop behind each block
        ok = at != NULL;
        if (ok)
        {
            memset(at, 0, (size_t)fn->block_count * sizeof(*at));
            for (uint32_t l = 0; l < plan->loop_count; l += 1)
            {
                if (plan->loops[l].front != UINT32_MAX)
                {
                    at[plan->loops[l].from] = l + 1;
                }
            }
        }
        for (uint32_t b = 0; b < fn->block_count && ok; b += 1)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t start = out->inst_count;
            const uint32_t last = blk->inst_off + blk->inst_count - 1;
            uint32_t done = blk->inst_off;
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1)
            {
                if (plan->to[i] != 0)
                {
                    wf_copy_rows(&w.copy, done, i);
                    done = i + 1;
                }
            }
            const WfHoistLoop* const l = at[b] != 0 ? &plan->loops[at[b] - 1] : NULL;
            if (l != NULL)
            {
                wf_copy_rows(&w.copy, done, last);
                done = last;
                wf_hoist_rows(&w, l, (uint32_t)(l - plan->loops) + 2, true);
                if (l->guarded)
                {
                    // The test's rows again, whose numbers only they have.
                    const WfOptBlock* const head = &fn->blocks[l->head];
                    const uint32_t first = head->inst_off;
                    const uint32_t n = head->inst_count;
                    const uint32_t base = out->inst_count;
                    for (uint32_t k = 0; k < n; k += 1)
                    {
                        WfOptInst in = fn->insts[first + k];
                        const uint8_t reads = wf_copy_operands[in.op];
                        uint32_t* const ops[3] = { &in.op0, &in.op1, &in.op2 };
                        for (uint32_t o = 0; o < 3; o += 1)
                        {
                            if ((reads >> (o + 1) & 1) != 0)
                            {
                                const uint32_t v = *ops[o];
                                *ops[o] = v - first < n && plan->to[v] == 0 ? (base + v - first) | BUSTER_WF_COPY_NEW : wf_hoist_at(fn, l->from, v);
                            }
                        }
                        const bool gone = plan->to[first + k] != 0;
                        in = gone ? (WfOptInst){ .op = WF_IR_OP_NOP, .ty = WF_IR_TY_VOID, .op0 = BUSTER_WF_IR_VAL_NONE, .op1 = BUSTER_WF_IR_VAL_NONE, .op2 = BUSTER_WF_IR_VAL_NONE } : in;
                        in.op1 = k == n - 1 && in.op1 == l->inside ? l->front : in.op1;
                        in.op2 = k == n - 1 && in.op2 == l->inside ? l->front : in.op2;
                        wf_rewrite_emit(&w.copy.out, in, gone ? (WfOptInstAux){ 0 } : fn->aux[first + k]);
                    }
                    done = last + 1;
                }
            }
            wf_copy_rows(&w.copy, done, last + 1);
            out->blocks[b].inst_off = start;
            out->blocks[b].inst_count = out->inst_count - start;
        }
        for (uint32_t k = 0; k < plan->loop_count && ok; k += 1)
        {
            const WfHoistLoop* const l = &plan->loops[k];
            if (l->guarded)
            {
                WfOptBlock* const front = &out->blocks[out->block_count];
                *front = (WfOptBlock){ .inst_off = out->inst_count, .loop_depth = fn->blocks[l->from].loop_depth, .flags = fn->blocks[l->from].flags };
                out->block_count += 1;
                wf_hoist_rows(&w, l, (k + 2) | BUSTER_WF_COPY_NEW, false);
                const uint32_t jump = out->inst_count;
                wf_rewrite_op(&w.copy.out, WF_IR_OP_BR, WF_IR_TY_VOID, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0);
                front->inst_count = out->inst_count - front->inst_off;
                // Edges: FROM no longer leads to the test but to the new block and out of the loop, and the new block to the one behind the test.
                WfOptBlock* const from = &out->blocks[l->from];
                WfOptBlock* const head = &out->blocks[l->head];
                const bool yes = out->insts[from->inst_off + from->inst_count - 1].op1 == l->front;
                uint32_t gone = 0;
                while (out->preds[head->pred_off + gone] != l->from)
                {
                    gone += 1;
                }
                const uint32_t old = head->pred_count - 1;
                const uint32_t other = out->preds[head->pred_off + old];
                out->preds[head->pred_off + gone] = other;
                head->pred_count = old;
                for (uint32_t s = 0; gone != old && s < out->blocks[other].succ_count; s += 1)
                {
                    uint32_t ord = 0;
                    if (wf_opt_term_succ_at(out, other, s, &ord) == l->head && ord == old)
                    {
                        wf_opt_term_set_edge_ord(out, other, s, gone);
                    }
                }
                from->succ_off = out->succ_count;
                from->succ_count = 2;
                out->succs[out->succ_count + (yes ? 0 : 1)] = l->front;
                out->succs[out->succ_count + (yes ? 1 : 0)] = l->outside;
                front->succ_off = out->succ_count + 2;
                front->succ_count = 1;
                out->succs[front->succ_off] = l->inside;
                out->succ_count += 3;
                const uint32_t in = wf_hoist_pred(out, l->front, l->from);
                wf_opt_term_set_edge_ord(out, l->from, yes ? 0 : 1, in);
                wf_opt_term_set_edge_ord(out, l->from, yes ? 1 : 0, wf_hoist_pred(out, l->outside, l->from));
                out->aux[jump].imm_u64 = wf_ir_aux_pack(l->inside, wf_hoist_pred(out, l->inside, l->front));
            }
        }
        saved = ok ? wf_copy_take(arena, &w.copy, fn) : NULL;
    }
    return saved;
}

// Moves what is the same in each turn out of FN's loops. Returns FN as it was, since it has a copy now, or NULL if there is nothing to move.
static WfOptFunc* wf_hoist_run(WfOptIrArena* arena, WfOptFunc* fn, bool shared, bool* changed)
{
    (void)shared;
    WfOptFunc* saved = NULL;
    const size_t mark = arena->used;
    const uint32_t n = fn->inst_count;
    const uint32_t nb = fn->block_count;
    *changed = false;
    if (fn->loop_count != 0 && (fn->flags & (BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR)) == 0)
    {
        WfHoist* const w = wf_opt_ir_arena_alloc(arena, sizeof(*w), 64);
        uint32_t* const words = wf_opt_ir_arena_zalloc(arena, ((size_t)n * 3 + nb + fn->home_count + BUSTER_WF_HOIST_BLOCKS + 64) * sizeof(*words), 64);
        WfHoistLoop* const loops = wf_opt_ir_arena_alloc(arena, BUSTER_WF_HOIST_LOOPS * sizeof(*loops), 64);
        if (w != NULL && words != NULL && loops != NULL)
        {
            w->fn = fn;
            w->state = words;
            w->to = words + n;
            w->values.fn = fn;
            w->values.take = words + 2 * (size_t)n;
            w->seen = words + 3 * (size_t)n;
            w->written = w->seen + nb;
            w->body = w->written + fn->home_count;
            w->loops = loops;
            w->loop_count = 0;
            w->moved = 0;
            w->budget = (uint64_t)n * 8 + 65536;
            for (uint32_t i = 0; i < n; i += 1)
            {
                w->values.take[i] = i;
            }
            for (uint32_t h = 1; h < nb && w->loop_count < BUSTER_WF_HOIST_LOOPS; h += 1)
            {
                const WfOptBlock* const blk = &fn->blocks[h];
                bool back = false;
                for (uint32_t p = blk->pred_off; p < blk->pred_off + blk->pred_count; p += 1)
                {
                    back = back || fn->preds[p] >= h;
                }
                if (back)
                {
                    wf_hoist_loop(w, h);
                }
            }
            if (w->moved != 0)
            {
                uint32_t front = nb;
                for (uint32_t l = 0; l < w->loop_count; l += 1)
                {
                    // A loop that wasn't looked at to the end has nothing to move.
                    w->loops[l].front = w->loops[l].guarded ? front : w->loops[l].front;
                    front += w->loops[l].guarded ? 1 : 0;
                }
                saved = wf_hoist_copy(arena, fn, w);
            }
        }
    }
    *changed = saved != NULL;
    arena->used = saved == NULL ? mark : arena->used;
    return saved;
}
