// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What is the same in each turn of a loop, computed once in front of it (#7030): integer and floating point operations whose operands don't change in the loop,
// and loads that nothing in it can write to. Runs on B1's rows before B2, when short branches are gone already.
//
// The rows go to the end of the block that leads into the loop, which has no other way out. Loops are looked at from the outside in, so a row goes as far out as it
// can at once.
//   - A row that could fault runs there only if it would have run anyway. That is so in the loop's first block. The block behind the first one's test runs only
//     if there is a turn. So that test is copied in front of the loop, and the rows go behind the copy, to a block of their own, which leads to the loop.
//     A row that couldn't fault goes there as well if it needs one that could.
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
#define BUSTER_WF_HOIST_FOUND 64  // rows of a loop that are the same in each turn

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
    WfValues* values;  // the masks, and for what loads and stores say about places TAKE, where each row that is still read is itself
    WfOptIrArena* arena;
    const WfOptFunc* fn;
    uint32_t* state;   // for each row that is worth moving, 1 + the last loop in whose turns it's always the same
    uint32_t end;      // the current loop's last row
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

// What an operation is for the pass: it stays, goes along with what needs it, is worth it, or is worth it but could fault.
#define BUSTER_WF_HOIST_ALONG 1
#define BUSTER_WF_HOIST_WORTH 2
#define BUSTER_WF_HOIST_FAULTS 4
#define BUSTER_WF_HOIST_OF(op)                                                                                                                                   \
    ((op) == WF_IR_OP_LOAD || ((op) >= WF_IR_OP_SDIV && (op) <= WF_IR_OP_UREM) ? BUSTER_WF_HOIST_WORTH | BUSTER_WF_HOIST_FAULTS                                 \
     : (op) == WF_IR_OP_ICONST || (op) == WF_IR_OP_SYMADDR || (op) == WF_IR_OP_PTRTOINT || (op) == WF_IR_OP_INTTOPTR || (op) == WF_IR_OP_TRUNC ? BUSTER_WF_HOIST_ALONG \
     : ((op) >= WF_IR_OP_ADD && (op) <= WF_IR_OP_NOT) || (op) == WF_IR_OP_ZEXT || (op) == WF_IR_OP_SEXT || (op) == WF_IR_OP_PTRADD || (op) == WF_IR_OP_SMULH ||  \
               (op) == WF_IR_OP_UMULH || ((op) >= WF_IR_OP_FADD && (op) <= WF_IR_OP_FNEG) || ((op) >= WF_IR_OP_FPTRUNC && (op) <= WF_IR_OP_UITOFP)                  \
         ? BUSTER_WF_HOIST_WORTH                                                                                                                                    \
         : 0)
static const uint8_t wf_hoist_ops[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = BUSTER_WF_HOIST_OF(WF_IR_OP_##name),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static uint32_t wf_hoist_kind(const WfOptFunc* fn, uint32_t i)
{
    const WfOptInst in = fn->insts[i];
    uint32_t kind = wf_hoist_ops[in.op];
    if ((kind & BUSTER_WF_HOIST_WORTH) != 0)
    {
        const bool held = (BUSTER_WF_VALUES_TYPES >> in.ty & 1) != 0 && (in.flags & BUSTER_WF_IR_F_FP_FENV) == 0 && !(in.op == WF_IR_OP_LOAD && in.flags != 0);
        const bool constant = in.op1 < fn->inst_count && fn->insts[in.op1].op == WF_IR_OP_ICONST;
        const bool folds = constant && (in.op == WF_IR_OP_PTRADD || (in.op == WF_IR_OP_SHL && fn->aux[in.op1].imm_u64 <= 3));
        kind = !held ? 0 : folds ? BUSTER_WF_HOIST_ALONG : kind;
    }
    return kind;
}

#define BUSTER_WF_HOIST_ALONGS 16 // values that one needs, at most

// Whether value V is the same in each turn of loop number LOOP, whose first row is START. Rows that are worth moving were looked at before, in order, and what goes along is looked
// at here. A row that isn't of the loop has to stand before it: code that nothing leads to can jump into a loop, and read what never was there.
static bool wf_hoist_same(const WfHoist* w, uint32_t v, uint32_t loop, uint32_t start)
{
    const WfOptFunc* const fn = w->fn;
    const uint32_t n = fn->inst_count;
    uint32_t todo[BUSTER_WF_HOIST_ALONGS];
    uint32_t count = 1;
    bool same = true;
    todo[0] = v;
    for (uint32_t k = 0; k < count && same; k += 1)
    {
        const uint32_t x = todo[k];
        if (x == BUSTER_WF_IR_VAL_NONE)
        {
            // No operand.
        }
        else if (x >= n)
        {
            same = w->written[x - n] != loop;
        }
        else if (x >= start && w->to[x] == 0 && w->state[x] != loop)
        {
            const WfOptInst in = fn->insts[x];
            const uint8_t reads = wf_copy_operands[in.op];
            same = x <= w->end && count + 2 <= BUSTER_WF_HOIST_ALONGS && wf_hoist_kind(fn, x) == BUSTER_WF_HOIST_ALONG;
            if (same)
            {
                todo[count] = (reads & 2) != 0 ? in.op0 : BUSTER_WF_IR_VAL_NONE;
                todo[count + 1] = (reads & 4) != 0 ? in.op1 : BUSTER_WF_IR_VAL_NONE;
                count += 2;
            }
        }
    }
    return same;
}

// Finds the blocks of the loop with the header H, as number LOOP. False if it has another way in, calls a function, is large, or there is no one block in front of it that leads only here.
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
    ok = ok && !wf_values_any(w->values->calls, head->inst_off, head->inst_off + head->inst_count);
    for (; done < w->count && ok; done += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[w->body[done]];
        ok = (blk->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0 && !wf_values_any(w->values->calls, blk->inst_off, blk->inst_off + blk->inst_count);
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

// Whether the test of loop L, whose blocks were found, may be copied in front of it. What the test computes may not be read behind the loop, since the copy leads there as well.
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
        const WfOptBlock* const outside = &fn->blocks[l->outside];
        ok = in != (w->seen[no] == loop) && outside->phi_count == 0 && (outside->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0;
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
    // Of the readers of the rows that stay, which stand behind them but for phis, each has to be in the loop.
    ok = ok && w->budget >= fn->inst_count;
    w->budget -= ok ? fn->inst_count : 0;
    const __m512i low = _mm512_load_si512((const void*)wf_copy_operands);
    const __m512i high = _mm512_load_si512((const void*)(wf_copy_operands + 64));
    const __m512i base = _mm512_set1_epi32((int)first);
    const __m512i count = _mm512_set1_epi32((int)(last - first));
    for (uint32_t i = last + 1; i < fn->inst_count && ok; i += 4)
    {
        const __mmask16 live = wf_copy_lanes(4 * (fn->inst_count - i));
        const __m512i in = _mm512_maskz_loadu_epi32(live, (const void*)(fn->insts + i));
        __mmask16 reads = _mm512_cmplt_epu32_mask(_mm512_sub_epi32(in, base), count) & live;
        if (BUSTER_UNLIKELY(reads != 0))
        {
            const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, in, high), _mm512_setzero_si512());
            reads = _mm512_mask_test_epi32_mask(reads, which, _mm512_broadcast_i32x4(_mm_setr_epi32(1, 2, 4, 8)));
            for (uint32_t some = reads; some != 0; some &= some - 1)
            {
                const uint32_t* const words = (const uint32_t*)(const void*)(fn->insts + i);
                const uint32_t word = (uint32_t)__builtin_ctz(some);
                ok = ok && (w->to[words[word]] != 0 || w->seen[wf_values_block(w->values->starts, w->values->before, i + word / 4)] == loop);
            }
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
    // Writes to homes that read one: as many of all as of the loop's.
    uint32_t written = 0;
    for (uint32_t i = 0; i < fn->home_write_count && ok; i += 1)
    {
        written += fn->home_writes[i].val - first < last - first ? 1 : 0;
    }
    for (uint32_t k = 0; k < w->count && written != 0; k += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[w->body[k]];
        for (uint32_t i = blk->hw_off; i < blk->hw_off + blk->hw_count; i += 1)
        {
            written -= fn->home_writes[i].val - first < last - first ? 1 : 0;
        }
    }
    return ok && written == 0;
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
            if (x < fn->inst_count && w->to[x] == 0 && x >= head->inst_off && count < 32)
            {
                todo[count] = x;
                count += 1;
            }
        }
    }
}

// How many rows row I takes along, itself included, up to 32. FAULTS says whether one of them could fault and stands behind the header, whose rows end at BEHIND: then none of
// them may be done unless the loop's first turn is.
static uint32_t wf_hoist_size(const WfHoist* w, uint32_t i, uint32_t start, uint32_t behind, bool* faults)
{
    const WfOptFunc* const fn = w->fn;
    uint32_t todo[32];
    uint32_t count = 1;
    uint32_t size = 0;
    todo[0] = i;
    *faults = false;
    while (count != 0 && size < 32)
    {
        count -= 1;
        const WfOptInst in = fn->insts[todo[count]];
        *faults = *faults || ((wf_hoist_ops[in.op] & BUSTER_WF_HOIST_FAULTS) != 0 && todo[count] >= behind);
        const uint8_t reads = wf_copy_operands[in.op];
        size += 1;
        const uint32_t ops[3] = { (reads & 2) != 0 ? in.op0 : BUSTER_WF_IR_VAL_NONE, (reads & 4) != 0 ? in.op1 : BUSTER_WF_IR_VAL_NONE, (reads & 8) != 0 ? in.op2 : BUSTER_WF_IR_VAL_NONE };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            if (ops[k] < fn->inst_count && w->to[ops[k]] == 0 && ops[k] >= start)
            {
                size = count < 29 ? size : 32;
                todo[count < 29 ? count : 0] = ops[k];
                count += count < 29 ? 1 : 0;
            }
        }
    }
    return size;
}

// Makes room for what is known about rows, when the first loop needs it. Most functions have none that does.
static bool wf_hoist_room(WfHoist* w)
{
    if (w->state == NULL)
    {
        const size_t n = w->fn->inst_count;
        w->state = wf_opt_ir_arena_zalloc(w->arena, (n * 2 + w->fn->home_count + 16) * sizeof(*w->state), 64);
        if (w->state != NULL)
        {
            w->to = w->state + n;
            w->written = w->to + n;
            wf_values_take(w->values);
        }
    }
    return w->state != NULL;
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
    bool ok = wf_hoist_blocks(w, h, loop + 1, &l.from) && wf_hoist_room(w);
    l.last = h;
    for (uint32_t k = 0; k < w->count && ok; k += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[w->body[k]];
        const uint32_t end = blk->inst_off + blk->inst_count;
        l.last = w->body[k] > l.last ? w->body[k] : l.last;
        for (uint32_t word = blk->inst_off >> 6; word < (end + 63) >> 6; word += 1)
        {
            uint64_t some = w->values->writes[word];
            some &= word == blk->inst_off >> 6 ? ~(uint64_t)0 << (blk->inst_off & 63) : ~(uint64_t)0;
            some &= word == end >> 6 ? ((uint64_t)1 << (end & 63)) - 1 : ~(uint64_t)0;
            for (; some != 0; some &= some - 1)
            {
                const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
                writes = writes || fn->insts[i].op != WF_IR_OP_STORE || store_count == BUSTER_WF_HOIST_STORES;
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
    uint32_t waiting[BUSTER_WF_HOIST_VALUES]; // rows that could fault, behind the test, and those that take one along
    uint32_t waits = 0;
    if (ok && homes <= BUSTER_WF_HOIST_HOMES)
    {
        const uint32_t inside = fn->insts[fn->blocks[h].inst_off + fn->blocks[h].inst_count - 1].op == WF_IR_OP_COND_BR && fn->blocks[h].succ_count == 2
                                    ? fn->succs[fn->blocks[h].succ_off + (w->seen[fn->succs[fn->blocks[h].succ_off]] == loop + 1 ? 0 : 1)]
                                    : UINT32_MAX;
        const uint32_t start = fn->blocks[h].inst_off;
        // In the order of the blocks' numbers, in which operands come first. Two rounds: what is the same, then which of it is worth it.
        uint32_t found[BUSTER_WF_HOIST_FOUND];
        uint32_t count = 0;
        w->end = fn->blocks[l.last].inst_off + fn->blocks[l.last].inst_count - 1;
        for (uint32_t b = h; b <= l.last; b += 1)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count && w->seen[b] == loop + 1; i += 1)
            {
                const uint32_t kind = (wf_hoist_ops[fn->insts[i].op] & BUSTER_WF_HOIST_WORTH) != 0 && w->to[i] == 0 ? wf_hoist_kind(fn, i) : 0;
                if ((kind & BUSTER_WF_HOIST_WORTH) != 0)
                {
                    const WfOptInst in = fn->insts[i];
                    const uint8_t reads = wf_copy_operands[in.op];
                    bool same = ((reads & 2) == 0 || wf_hoist_same(w, in.op0, loop + 1, start)) && ((reads & 4) == 0 || wf_hoist_same(w, in.op1, loop + 1, start)) &&
                                ((kind & BUSTER_WF_HOIST_FAULTS) == 0 || b == h || b == inside) && count < BUSTER_WF_HOIST_FOUND;
                    if (same && in.op == WF_IR_OP_LOAD)
                    {
                        const WfValuesPlace place = wf_values_place(wf_values_rows(w->values), in.op0);
                        same = !writes;
                        for (uint32_t s = 0; s < store_count && same; s += 1)
                        {
                            same = wf_values_apart(w->values, stores[s], i, place, true);
                        }
                    }
                    if (same)
                    {
                        w->state[i] = loop + 1;
                        found[count] = i;
                        count += 1;
                    }
                }
            }
        }
        // From the last row on, so that one comes before what it needs.
        for (uint32_t k = count; k-- > 0 && values + waits < BUSTER_WF_HOIST_VALUES;)
        {
            const uint32_t i = found[k];
            bool faults = false;
            if (w->to[i] == 0 && wf_hoist_size(w, i, start, start + fn->blocks[h].inst_count, &faults) < 32)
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
        edges += plan->loops[l].guarded ? 1 + fn->blocks[plan->loops[l].outside].pred_count + 1 + guards : 0;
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
                // Edges: FROM leads to the new block and out of the loop, and the new block to the loop's test, where it takes FROM's place.
                WfOptBlock* const from = &out->blocks[l->from];
                const WfOptBlock* const head = &out->blocks[l->head];
                const bool yes = out->insts[from->inst_off + from->inst_count - 1].op1 == l->front;
                uint32_t place = 0;
                while (out->preds[head->pred_off + place] != l->from)
                {
                    place += 1;
                }
                out->preds[head->pred_off + place] = l->front;
                out->aux[jump].imm_u64 = wf_ir_aux_pack(l->head, place);
                from->succ_off = out->succ_count;
                from->succ_count = 2;
                out->succs[out->succ_count + (yes ? 0 : 1)] = l->front;
                out->succs[out->succ_count + (yes ? 1 : 0)] = l->outside;
                front->succ_off = out->succ_count + 2;
                front->succ_count = 1;
                out->succs[front->succ_off] = l->head;
                out->succ_count += 3;
                wf_opt_term_set_edge_ord(out, l->from, yes ? 0 : 1, wf_hoist_pred(out, l->front, l->from));
                wf_opt_term_set_edge_ord(out, l->from, yes ? 1 : 0, wf_hoist_pred(out, l->outside, l->from));
            }
        }
        saved = ok ? wf_copy_take(arena, &w.copy, fn) : NULL;
    }
    return saved;
}

// Moves what is the same in each turn out of the loops of R's function, which is a copy then, and *SAVED what it was if it has no copy yet. Returns whether there
// was anything to move.
static bool wf_hoist_run(WfOptIrArena* arena, WfValues* r, WfOptFunc** saved)
{
    WfOptFunc* const fn = r->fn;
    const size_t mark = arena->used;
    const uint32_t nb = fn->block_count;
    WfOptFunc* before = NULL;
    if (fn->loop_count != 0 && (fn->flags & (BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR)) == 0)
    {
        const size_t words = ((size_t)nb + 63) / 64;
        WfHoistLoop* const loops = wf_opt_ir_arena_alloc(arena, ((size_t)nb + BUSTER_WF_HOIST_BLOCKS) * sizeof(uint32_t) + BUSTER_WF_HOIST_LOOPS * sizeof(WfHoistLoop), 64);
        if (loops != NULL)
        {
            WfHoist w = { .values = r, .arena = arena, .fn = fn, .budget = (uint64_t)fn->inst_count * 8 + 65536 };
            w.loops = loops;
            w.seen = (uint32_t*)(void*)(w.loops + BUSTER_WF_HOIST_LOOPS);
            w.body = w.seen + nb;
            memset(w.seen, 0, (size_t)nb * sizeof(*w.seen));
            for (size_t word = 0; word < words; word += 1)
            {
                for (uint64_t some = r->heads[word]; some != 0 && w.loop_count < BUSTER_WF_HOIST_LOOPS; some &= some - 1)
                {
                    wf_hoist_loop(&w, (uint32_t)(word << 6) + (uint32_t)_tzcnt_u64(some));
                }
            }
            if (w.moved != 0)
            {
                uint32_t front = nb;
                for (uint32_t l = 0; l < w.loop_count; l += 1)
                {
                    // A loop that wasn't looked at to the end has nothing to move.
                    w.loops[l].front = w.loops[l].guarded ? front : w.loops[l].front;
                    front += w.loops[l].guarded ? 1 : 0;
                }
                before = wf_hoist_copy(arena, fn, &w);
            }
        }
    }
    *saved = *saved == NULL ? before : *saved;
    arena->used = before == NULL ? mark : arena->used;
    return before != NULL;
}
