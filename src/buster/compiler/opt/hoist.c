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

typedef struct WfHoistSpan WfHoistSpan;
struct WfHoistSpan
{
    uint32_t first_bb;
    uint32_t last_bb;
    uint32_t start;
    uint32_t end;
    uint32_t shift_in;
    uint32_t delta;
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

// Row I of FN rewritten for the end of block FROM, whose writes to homes it would see.
static WfOptInst wf_hoist_inst_at(const WfOptFunc* fn, uint32_t from, uint32_t i)
{
    WfOptInst in = fn->insts[i];
    const uint8_t reads = wf_copy_operands[in.op];
    in.op0 = (reads & 2) != 0 ? wf_hoist_at(fn, from, in.op0) : in.op0;
    in.op1 = (reads & 4) != 0 ? wf_hoist_at(fn, from, in.op1) : in.op1;
    in.op2 = (reads & 8) != 0 ? wf_hoist_at(fn, from, in.op2) : in.op2;
    return in;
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

// Records map[i - first_lo] = i + shift for i in [from, to), 16 rows at a time.
static void wf_hoist_map_shift(uint32_t* map, uint32_t from, uint32_t to, uint32_t first_lo, uint32_t shift)
{
    const uint32_t n = to - from;
    __m512i v = _mm512_add_epi32(_mm512_set1_epi32((int)(from + shift)), _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
    for (uint32_t k = 0; k < n; k += 16)
    {
        _mm512_mask_storeu_epi32((void*)(map + (from - first_lo) + k), wf_copy_lanes(n - k), v);
        v = _mm512_add_epi32(v, _mm512_set1_epi32(16));
    }
}

// Copies a contiguous staying run [from, to) into dst_insts/dst_aux at *out_at and records map[(i - first_lo)] = dst_base + *out_at + k.
static void wf_hoist_copy_run(const WfOptFunc* src, WfOptInst* dst_insts, WfOptInstAux* dst_aux, uint32_t* out_at, uint32_t dst_base, uint32_t* map,
                              uint32_t first_lo, uint32_t from, uint32_t to)
{
    const uint32_t n = to - from;
    if (n != 0)
    {
        const uint32_t at = *out_at;
        memcpy(dst_insts + at, src->insts + from, (size_t)n * sizeof(*dst_insts));
        memcpy(dst_aux + at, src->aux + from, (size_t)n * sizeof(*dst_aux));
        wf_hoist_map_shift(map, from, to, first_lo, dst_base + at - from);
        *out_at = at + n;
    }
}

// Remaps COUNT words at V (restricted to lanes WANT in each 16-word group) whose old values lie in [first_lo, last_hi), or are homes when home_delta != 0.
static void wf_hoist_renumber_words(uint32_t* v, uint32_t count, __mmask16 want, const uint32_t* map, uint32_t first_lo, uint32_t span, uint32_t old_ni,
                                    uint32_t old_homes, uint32_t home_delta)
{
    const __m512i v_base = _mm512_set1_epi32((int)first_lo);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_old_ni = _mm512_set1_epi32((int)old_ni);
    const __m512i v_old_homes = _mm512_set1_epi32((int)old_homes);
    const __m512i v_hdelta = _mm512_set1_epi32((int)home_delta);
    const __m512i v_neg1 = _mm512_set1_epi32(-1);
    const __m512i v_clear_new = _mm512_set1_epi32((int)~BUSTER_WF_COPY_NEW);
    for (uint32_t k = 0; k < count; k += 16)
    {
        const __mmask16 live = (__mmask16)(wf_copy_lanes(count - k) & want);
        const __m512i words = _mm512_maskz_loadu_epi32(live, (const void*)(v + k));
        const __m512i rel = _mm512_sub_epi32(words, v_base);
        if (home_delta == 0)
        {
            const __mmask16 hit = _mm512_mask_cmplt_epu32_mask(live, rel, v_span);
            if (BUSTER_UNLIKELY(hit != 0))
            {
                const __m512i out = _mm512_mask_i32gather_epi32(words, hit, rel, (const void*)map, 4);
                _mm512_mask_storeu_epi32((void*)(v + k), hit, out);
            }
        }
        else
        {
            const __mmask16 cand = _mm512_mask_cmpge_epu32_mask(live, words, v_base);
            const __mmask16 hit = _mm512_mask_cmpneq_epi32_mask(cand, words, v_neg1);
            if (BUSTER_UNLIKELY(hit != 0))
            {
                const __mmask16 row = _mm512_mask_cmplt_epu32_mask(hit, rel, v_span);
                const __mmask16 ge_ni = _mm512_mask_cmpge_epu32_mask((__mmask16)(hit & ~row), words, v_old_ni);
                const __mmask16 home = _mm512_mask_cmplt_epu32_mask(ge_ni, words, v_old_homes);
                const __mmask16 made = (__mmask16)(hit & _mm512_movepi32_mask(words));
                const __mmask16 changed = (__mmask16)(row | home | made);
                if (changed != 0)
                {
                    __m512i out = _mm512_mask_i32gather_epi32(words, row, rel, (const void*)map, 4);
                    out = _mm512_mask_add_epi32(out, home, words, v_hdelta);
                    out = _mm512_mask_blend_epi32(made, out, _mm512_and_si512(words, v_clear_new));
                    _mm512_mask_storeu_epi32((void*)(v + k), changed, out);
                }
            }
        }
    }
}

// Updates only operand references that hit [first_lo, last_hi) (plus homes and copied-test rows when new_ni != old_ni).
static BUSTER_WF_PASS_OUTLINE void wf_hoist_renumber(WfOptFunc* fn, const uint32_t* map, uint32_t first_lo, uint32_t last_hi, uint32_t old_ni, uint32_t new_ni)
{
    const uint32_t span = last_hi - first_lo;
    const uint32_t home_delta = new_ni - old_ni;
    const uint32_t old_homes = old_ni + fn->home_count;
    const __m512i low = _mm512_load_si512((const void*)wf_copy_operands);
    const __m512i high = _mm512_load_si512((const void*)(wf_copy_operands + 64));
    const __m512i places = _mm512_broadcast_i32x4(_mm_setr_epi32(1, 2, 4, 8));
    const __m512i v_base = _mm512_set1_epi32((int)first_lo);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_old_ni = _mm512_set1_epi32((int)old_ni);
    const __m512i v_old_homes = _mm512_set1_epi32((int)old_homes);
    const __m512i v_hdelta = _mm512_set1_epi32((int)home_delta);
    const __m512i v_neg1 = _mm512_set1_epi32(-1);
    const __m512i v_clear_new = _mm512_set1_epi32((int)~BUSTER_WF_COPY_NEW);
    WfOptInst* const insts = fn->insts;
    for (uint32_t i = 0; i < new_ni; i += 4)
    {
        const __mmask16 live = wf_copy_lanes(4 * (new_ni - i));
        const __mmask16 op_lanes = (__mmask16)(live & 0xEEEE);
        const __m512i rows = _mm512_maskz_loadu_epi32(live, (const void*)(insts + i));
        const __m512i rel = _mm512_sub_epi32(rows, v_base);
        if (home_delta == 0)
        {
            const __mmask16 hit = _mm512_mask_cmplt_epu32_mask(op_lanes, rel, v_span);
            if (BUSTER_UNLIKELY(hit != 0))
            {
                const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, rows, high), _mm512_setzero_si512());
                const __mmask16 want = _mm512_mask_test_epi32_mask(hit, which, places);
                if (want != 0)
                {
                    const __m512i out = _mm512_mask_i32gather_epi32(rows, want, rel, (const void*)map, 4);
                    _mm512_mask_storeu_epi32((void*)(insts + i), want, out);
                }
            }
        }
        else
        {
            const __mmask16 cand = _mm512_mask_cmpge_epu32_mask(op_lanes, rows, v_base);
            const __mmask16 hit = _mm512_mask_cmpneq_epi32_mask(cand, rows, v_neg1);
            if (BUSTER_UNLIKELY(hit != 0))
            {
                const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, rows, high), _mm512_setzero_si512());
                const __mmask16 want = _mm512_mask_test_epi32_mask(hit, which, places);
                if (want != 0)
                {
                    const __mmask16 row = _mm512_mask_cmplt_epu32_mask(want, rel, v_span);
                    const __mmask16 ge_ni = _mm512_mask_cmpge_epu32_mask((__mmask16)(want & ~row), rows, v_old_ni);
                    const __mmask16 home = _mm512_mask_cmplt_epu32_mask(ge_ni, rows, v_old_homes);
                    const __mmask16 made = (__mmask16)(want & _mm512_movepi32_mask(rows));
                    const __mmask16 changed = (__mmask16)(row | home | made);
                    if (changed != 0)
                    {
                        __m512i out = _mm512_mask_i32gather_epi32(rows, row, rel, (const void*)map, 4);
                        out = _mm512_mask_add_epi32(out, home, rows, v_hdelta);
                        out = _mm512_mask_blend_epi32(made, out, _mm512_and_si512(rows, v_clear_new));
                        _mm512_mask_storeu_epi32((void*)(insts + i), changed, out);
                    }
                }
            }
        }
    }
    wf_hoist_renumber_words(fn->phi_args, fn->phi_arg_count, 0xFFFF, map, first_lo, span, old_ni, old_homes, home_delta);
    wf_hoist_renumber_words(fn->call_args, fn->call_arg_count, 0xFFFF, map, first_lo, span, old_ni, old_homes, home_delta);
    _Static_assert(sizeof(WfOptHomeWrite) == 8 && offsetof(WfOptHomeWrite, val) == 4, "every other word of the home writes is a value");
    wf_hoist_renumber_words((uint32_t*)(void*)fn->home_writes, 2 * fn->home_write_count, 0xAAAA, map, first_lo, span, old_ni, old_homes, home_delta);
}

// Rewrites one merged affected span [c->start, c->end) across blocks [c->first_bb, c->last_bb] into out_insts/out_aux.
// Reads pristine FN->insts, FN->aux, FN->home_writes and FN->blocks[b..c->last_bb] (blocks < b are never read again,
// and loop_end[] caps each loop's row scan strictly within this span).
static BUSTER_WF_PASS_OUTLINE void wf_hoist_emit_span(const WfOptFunc* fn, const WfHoist* plan, const WfHoistSpan* c, const uint32_t* loop_end,
                                                      const uint32_t* at, const uint32_t* pad, uint32_t* hmap, WfOptInst* out_insts, WfOptInstAux* out_aux,
                                                      WfOptBlock* out_blocks, uint32_t* map, uint32_t first_lo)
{
    const WfOptBlock* const src_blocks = fn->blocks;
    const WfOptInst* const src_insts = fn->insts;
    const WfOptInstAux* const src_aux = fn->aux;
    const WfHoistLoop* const loops = plan->loops;
    const uint32_t* const to = plan->to;
    const uint32_t dst_base = c->start + c->shift_in;
    const WfOptInst nop_inst = {
        .op = WF_IR_OP_NOP,
        .ty = WF_IR_TY_VOID,
        .op0 = BUSTER_WF_IR_VAL_NONE,
        .op1 = BUSTER_WF_IR_VAL_NONE,
        .op2 = BUSTER_WF_IR_VAL_NONE,
    };
    const WfOptInstAux zero_aux = { 0 };
    uint32_t out_at = 0;
    for (uint32_t b = c->first_bb; b <= c->last_bb; b += 1)
    {
        const uint32_t old_off = src_blocks[b].inst_off;
        const uint32_t old_cnt = src_blocks[b].inst_count;
        const uint32_t old_end = old_off + old_cnt;
        const uint32_t new_off = b == c->first_bb ? old_off + c->shift_in : dst_base + out_at;
        const uint32_t i_begin = b == c->first_bb ? c->start : old_off;
        const uint32_t i_limit = b == c->last_bb ? c->end : old_end;
        const uint32_t loop_tag = at[b];
        const uint32_t block_pad = pad != NULL ? pad[b] : 0;
        const uint32_t term_idx = old_cnt != 0 ? old_end - 1 : old_end;
        const uint32_t body_end = (loop_tag != 0 || block_pad != 0) && term_idx < i_limit ? term_idx : i_limit;
        uint32_t done = i_begin;
        for (uint32_t i = i_begin; i < body_end; i += 1)
        {
            if (to[i] != 0)
            {
                wf_hoist_copy_run(fn, out_insts, out_aux, &out_at, dst_base, map, first_lo, done, i);
                done = i + 1;
            }
        }
        wf_hoist_copy_run(fn, out_insts, out_aux, &out_at, dst_base, map, first_lo, done, body_end);
        for (uint32_t p = 0; p < block_pad; p += 1)
        {
            out_insts[out_at] = nop_inst;
            out_aux[out_at] = zero_aux;
            out_at += 1;
        }
        if (loop_tag != 0)
        {
            const uint32_t l_idx = loop_tag - 1;
            const WfHoistLoop* const l = &loops[l_idx];
            const uint32_t where = l_idx + 2;
            const uint32_t h_start = src_blocks[l->head].inst_off;
            const uint32_t h_end = loop_end[l_idx];
            for (uint32_t i = h_start; i < h_end; i += 1)
            {
                if (to[i] == where)
                {
                    out_insts[out_at] = wf_hoist_inst_at(fn, b, i);
                    out_aux[out_at] = src_aux[i];
                    map[i - first_lo] = dst_base + out_at;
                    out_at += 1;
                }
            }
            if (l->guarded)
            {
                const uint32_t h_cnt = src_blocks[l->head].inst_count;
                for (uint32_t k = 0; k < h_cnt; k += 1)
                {
                    const uint32_t src_i = h_start + k;
                    if (to[src_i] == 0)
                    {
                        WfOptInst in = src_insts[src_i];
                        const uint8_t reads = wf_copy_operands[in.op];
                        uint32_t* const ops[3] = { &in.op0, &in.op1, &in.op2 };
                        for (uint32_t o = 0; o < 3; o += 1)
                        {
                            if ((reads >> (o + 1) & 1) != 0)
                            {
                                const uint32_t v = *ops[o];
                                *ops[o] = v - h_start < h_cnt && to[v] == 0 ? hmap[v - h_start] | BUSTER_WF_COPY_NEW : wf_hoist_at(fn, b, v);
                            }
                        }
                        if (k + 1 == h_cnt)
                        {
                            in.op1 = in.op1 == l->inside ? l->front : in.op1;
                            in.op2 = in.op2 == l->inside ? l->front : in.op2;
                        }
                        hmap[k] = dst_base + out_at;
                        out_insts[out_at] = in;
                        out_aux[out_at] = src_aux[src_i];
                        out_at += 1;
                    }
                }
                map[term_idx - first_lo] = dst_base;
                done = i_limit;
            }
            else
            {
                done = body_end;
            }
        }
        else
        {
            done = body_end;
        }
        wf_hoist_copy_run(fn, out_insts, out_aux, &out_at, dst_base, map, first_lo, done, i_limit);
        out_blocks[b].inst_off = new_off;
        out_blocks[b].inst_count = (b == c->last_bb ? old_end + c->shift_in + c->delta : dst_base + out_at) - new_off;
    }
}

// Applies PLAN to FN by moving only affected loop ranges (in place when unshared and headroom permits, else into a new copy).
// All allocations happen before mutating FN so arena exhaustion leaves FN and *SAVED intact.
static BUSTER_WF_PASS_OUTLINE bool wf_hoist_apply(WfOptIrArena* arena, WfOptFunc* fn, WfHoist* plan, WfOptFunc** saved, bool* shared, WfOptModule* mod, bool* keep_arena)
{
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const WfOptBlock* const src_blocks = fn->blocks;
    const WfOptInst* const src_insts = fn->insts;
    const WfOptInstAux* const src_aux = fn->aux;
    const WfHoistLoop* const loops = plan->loops;
    const uint32_t loop_count = plan->loop_count;
    const uint32_t* const to = plan->to;
    WfHoistSpan raw[BUSTER_WF_HOIST_LOOPS];
    WfHoistSpan spans[BUSTER_WF_HOIST_LOOPS];
    uint32_t loop_end[BUSTER_WF_HOIST_LOOPS];
    uint32_t raw_count = 0;
    uint32_t guards = 0;
    uint32_t edges = 0;
    uint32_t guard_rows = 0;
    uint32_t max_head = 0;
    uint32_t pad_bbs[BUSTER_WF_HOIST_LOOPS];
    uint32_t pad_cnts[BUSTER_WF_HOIST_LOOPS];
    uint32_t pad_entries = 0;
    for (uint32_t l = 0; l < loop_count; l += 1)
    {
        const WfHoistLoop* const lp = &loops[l];
        loop_end[l] = 0;
        if (lp->front != UINT32_MAX)
        {
            const uint32_t early_tag = l + 2;
            const uint32_t guard_tag = (l + 2) | BUSTER_WF_COPY_NEW;
            uint32_t moved_early = 0;
            uint32_t moved_guard = 0;
            uint32_t last_bb = lp->head;
            uint32_t last_row = src_blocks[lp->head].inst_off;
            for (uint32_t b = lp->head; b <= lp->last; b += 1)
            {
                const uint32_t b0 = src_blocks[b].inst_off;
                const uint32_t b1 = b0 + src_blocks[b].inst_count;
                for (uint32_t i = b0; i < b1; i += 1)
                {
                    if (to[i] == early_tag)
                    {
                        moved_early += 1;
                        last_bb = b;
                        last_row = i + 1;
                    }
                    else if (to[i] == guard_tag)
                    {
                        moved_guard += 1;
                        last_bb = b;
                        last_row = i + 1;
                    }
                }
            }
            if (moved_early + moved_guard != 0)
            {
                loop_end[l] = last_row;
                uint32_t pos_delta = 0;
                if (lp->guarded)
                {
                    const uint32_t h0 = src_blocks[lp->head].inst_off;
                    const uint32_t h_cnt = src_blocks[lp->head].inst_count;
                    uint32_t test_rows = 0;
                    for (uint32_t k = 0; k < h_cnt; k += 1)
                    {
                        test_rows += to[h0 + k] == 0 ? 1 : 0;
                    }
                    guards += 1;
                    edges += 1 + src_blocks[lp->outside].pred_count + 1 + guards;
                    guard_rows += moved_guard + 1;
                    max_head = h_cnt > max_head ? h_cnt : max_head;
                    if (test_rows - 1 > moved_guard)
                    {
                        pos_delta = (test_rows - 1) - moved_guard;
                    }
                    else if (moved_guard > test_rows - 1)
                    {
                        pad_bbs[pad_entries] = last_bb;
                        pad_cnts[pad_entries] = moved_guard - (test_rows - 1);
                        pad_entries += 1;
                    }
                }
                raw[raw_count] = (WfHoistSpan){
                    .first_bb = lp->from,
                    .last_bb = last_bb,
                    .start = src_blocks[lp->from].inst_off + src_blocks[lp->from].inst_count - 1,
                    .end = last_row,
                    .shift_in = 0,
                    .delta = pos_delta,
                };
                raw_count += 1;
            }
        }
    }
    // Insertion-sort active loop spans by first_bb, then merge overlapping or same-endpoint block spans.
    for (uint32_t i = 1; i < raw_count; i += 1)
    {
        const WfHoistSpan key = raw[i];
        uint32_t j = i;
        while (j > 0 && raw[j - 1].first_bb > key.first_bb)
        {
            raw[j] = raw[j - 1];
            j -= 1;
        }
        raw[j] = key;
    }
    uint32_t span_count = 0;
    for (uint32_t i = 0; i < raw_count; i += 1)
    {
        if (span_count != 0 && raw[i].first_bb <= spans[span_count - 1].last_bb)
        {
            WfHoistSpan* const cur = &spans[span_count - 1];
            cur->last_bb = raw[i].last_bb > cur->last_bb ? raw[i].last_bb : cur->last_bb;
            cur->end = raw[i].end > cur->end ? raw[i].end : cur->end;
            cur->delta += raw[i].delta;
        }
        else
        {
            spans[span_count] = raw[i];
            span_count += 1;
        }
    }
    uint32_t* pad = NULL;
    bool ok = span_count != 0;
    if (ok && pad_entries != 0)
    {
        pad = wf_opt_ir_arena_zalloc(arena, ((size_t)nb + 1) * sizeof(*pad), 64);
        ok = pad != NULL;
        for (uint32_t k = 0; k < pad_entries && ok; k += 1)
        {
            pad[pad_bbs[k]] += pad_cnts[k];
        }
    }
    uint32_t total_pos = 0;
    uint32_t max_out_len = 0;
    for (uint32_t c = 0; c < span_count && ok; c += 1)
    {
        spans[c].shift_in = total_pos;
        if (pad != NULL && pad[spans[c].last_bb] != 0)
        {
            spans[c].end = src_blocks[spans[c].last_bb].inst_off + src_blocks[spans[c].last_bb].inst_count - 1;
        }
        const uint32_t out_len = (spans[c].end - spans[c].start) + spans[c].delta;
        max_out_len = out_len > max_out_len ? out_len : max_out_len;
        total_pos += spans[c].delta;
    }
    const uint32_t extra = total_pos + guard_rows;
    ok = ok && extra < BUSTER_WF_COPY_NEW && ni < BUSTER_WF_COPY_NEW - extra && fn->home_count < BUSTER_WF_COPY_NEW - (ni + extra);
    const uint32_t new_ni = ok ? ni + extra : ni;
    const bool was_shared = *shared;
    const bool at_mod_tail = !was_shared && *saved == NULL && mod != NULL && mod->insts_buf != NULL && mod->aux_buf != NULL &&
                             src_insts + ni == mod->insts_buf + mod->insts_used && src_aux + ni == mod->aux_buf + mod->insts_used &&
                             extra <= mod->insts_cap - mod->insts_used;
    const bool in_place = !was_shared && (guards == 0 || at_mod_tail);
    WfOptInst* dst_insts = fn->insts;
    WfOptInstAux* dst_aux = fn->aux;
    WfOptInst* tmp_insts = NULL;
    WfOptInstAux* tmp_aux = NULL;
    WfOptBlock* out_blocks = fn->blocks;
    uint32_t* out_preds = fn->preds;
    uint32_t* out_succs = fn->succs;
    uint32_t* out_phi_args = fn->phi_args;
    uint32_t* out_call_args = fn->call_args;
    WfOptHomeWrite* out_hw = fn->home_writes;
    WfOptFunc* saved_copy = NULL;
    uint32_t* hmap = NULL;
    if (ok && was_shared)
    {
        bool full = false;
        saved_copy = wf_private_array(arena, fn, 1, sizeof(*fn), &full);
        if (fn->phi_arg_count != 0)
        {
            out_phi_args = wf_private_array(arena, fn->phi_args, fn->phi_arg_count, sizeof(*fn->phi_args), &full);
        }
        if (fn->call_arg_count != 0)
        {
            out_call_args = wf_private_array(arena, fn->call_args, fn->call_arg_count, sizeof(*fn->call_args), &full);
        }
        if (fn->home_write_count != 0)
        {
            out_hw = wf_private_array(arena, fn->home_writes, fn->home_write_count, sizeof(*fn->home_writes), &full);
        }
        ok = !full;
    }
    if (ok && !in_place)
    {
        dst_insts = wf_opt_ir_arena_alloc(arena, ((size_t)new_ni + 1) * sizeof(*dst_insts), 64);
        dst_aux = wf_opt_ir_arena_alloc(arena, ((size_t)new_ni + 1) * sizeof(*dst_aux), 64);
        ok = dst_insts != NULL && dst_aux != NULL;
    }
    else if (ok && max_out_len != 0)
    {
        tmp_insts = wf_opt_ir_arena_alloc(arena, (size_t)max_out_len * sizeof(*tmp_insts), 64);
        tmp_aux = wf_opt_ir_arena_alloc(arena, (size_t)max_out_len * sizeof(*tmp_aux), 64);
        ok = tmp_insts != NULL && tmp_aux != NULL;
    }
    if (ok && (was_shared || guards != 0))
    {
        out_blocks = wf_opt_ir_arena_alloc(arena, ((size_t)nb + guards + 1) * sizeof(*out_blocks), 64);
        ok = out_blocks != NULL;
        if (ok)
        {
            memcpy(out_blocks, src_blocks, (size_t)nb * sizeof(*out_blocks));
        }
    }
    if (ok && guards != 0)
    {
        out_preds = wf_opt_ir_arena_alloc(arena, ((size_t)fn->pred_count + edges + 1) * sizeof(*out_preds), 64);
        out_succs = wf_opt_ir_arena_alloc(arena, ((size_t)fn->succ_count + 3 * guards + 1) * sizeof(*out_succs), 64);
        hmap = wf_opt_ir_arena_alloc(arena, ((size_t)max_head + 1) * sizeof(*hmap), 64);
        ok = out_preds != NULL && out_succs != NULL && hmap != NULL;
        if (ok)
        {
            if (fn->pred_count != 0)
            {
                memcpy(out_preds, fn->preds, (size_t)fn->pred_count * sizeof(*out_preds));
            }
            if (fn->succ_count != 0)
            {
                memcpy(out_succs, fn->succs, (size_t)fn->succ_count * sizeof(*out_succs));
            }
        }
    }
    if (ok)
    {
        // All allocations succeeded; reuse plan->seen as at[] and plan->state as map[].
        uint32_t* const at = plan->seen;
        uint32_t* const map = plan->state;
        const uint32_t first_lo = spans[0].start;
        const uint32_t last_hi = total_pos != 0 ? ni : spans[span_count - 1].end;
        const uint32_t bb_lo = spans[0].first_bb;
        const uint32_t bb_hi = spans[span_count - 1].last_bb;
        memset(at + bb_lo, 0, (size_t)(bb_hi - bb_lo + 1) * sizeof(*at));
        for (uint32_t l = 0; l < loop_count; l += 1)
        {
            if (loops[l].front != UINT32_MAX && loop_end[l] != 0)
            {
                at[loops[l].from] = l + 1;
            }
        }
        // 1. Emit new guarded front blocks at [ni + total_pos, new_ni) while FN->insts is still pristine.
        uint32_t front_at = ni + total_pos;
        uint32_t front_bb = nb;
        for (uint32_t k = 0; k < loop_count && guards != 0; k += 1)
        {
            const WfHoistLoop* const lp = &loops[k];
            if (lp->guarded)
            {
                const uint32_t where = (k + 2) | BUSTER_WF_COPY_NEW;
                const uint32_t h_start = src_blocks[lp->head].inst_off;
                const uint32_t h_end = loop_end[k];
                const uint32_t f_start = front_at;
                for (uint32_t i = h_start; i < h_end; i += 1)
                {
                    if (to[i] == where)
                    {
                        dst_insts[front_at] = src_insts[i];
                        dst_aux[front_at] = src_aux[i];
                        map[i - first_lo] = front_at;
                        front_at += 1;
                    }
                }
                dst_insts[front_at] = (WfOptInst){
                    .op = WF_IR_OP_BR,
                    .ty = WF_IR_TY_VOID,
                    .op0 = BUSTER_WF_IR_VAL_NONE,
                    .op1 = BUSTER_WF_IR_VAL_NONE,
                    .op2 = BUSTER_WF_IR_VAL_NONE,
                };
                dst_aux[front_at] = (WfOptInstAux){ 0 };
                front_at += 1;
                out_blocks[front_bb] = (WfOptBlock){
                    .inst_off = f_start,
                    .inst_count = front_at - f_start,
                    .loop_depth = src_blocks[lp->from].loop_depth,
                    .flags = src_blocks[lp->from].flags,
                };
                front_bb += 1;
            }
        }
        // 2. Shift or copy trailing gap [spans[span_count - 1].end, ni) when total_pos != 0 or writing into a fresh buffer.
        const uint32_t tail_start = spans[span_count - 1].end;
        const uint32_t tail_n = ni - tail_start;
        if (tail_n != 0 && (total_pos != 0 || !in_place))
        {
            memmove(dst_insts + tail_start + total_pos, src_insts + tail_start, (size_t)tail_n * sizeof(*dst_insts));
            memmove(dst_aux + tail_start + total_pos, src_aux + tail_start, (size_t)tail_n * sizeof(*dst_aux));
        }
        if (total_pos != 0)
        {
            wf_hoist_map_shift(map, tail_start, ni, first_lo, total_pos);
            for (uint32_t b = spans[span_count - 1].last_bb + 1; b < nb; b += 1)
            {
                out_blocks[b].inst_off += total_pos;
            }
        }
        // 3. Process spans and inter-span gaps from right to left so nothing clobbers unread source rows.
        for (uint32_t c = span_count; c-- > 0;)
        {
            const WfHoistSpan* const sp = &spans[c];
            const uint32_t out_len = (sp->end - sp->start) + sp->delta;
            WfOptInst* const target_insts = in_place ? tmp_insts : dst_insts + sp->start + sp->shift_in;
            WfOptInstAux* const target_aux = in_place ? tmp_aux : dst_aux + sp->start + sp->shift_in;
            wf_hoist_emit_span(fn, plan, sp, loop_end, at, pad, hmap, target_insts, target_aux, out_blocks, map, first_lo);
            if (in_place)
            {
                memcpy(dst_insts + sp->start + sp->shift_in, tmp_insts, (size_t)out_len * sizeof(*dst_insts));
                memcpy(dst_aux + sp->start + sp->shift_in, tmp_aux, (size_t)out_len * sizeof(*dst_aux));
            }
            if (c != 0)
            {
                const uint32_t gap_start = spans[c - 1].end;
                const uint32_t gap_end = sp->start;
                const uint32_t gap_n = gap_end - gap_start;
                const uint32_t shift = sp->shift_in;
                if (gap_n != 0 && (shift != 0 || !in_place))
                {
                    memmove(dst_insts + gap_start + shift, src_insts + gap_start, (size_t)gap_n * sizeof(*dst_insts));
                    memmove(dst_aux + gap_start + shift, src_aux + gap_start, (size_t)gap_n * sizeof(*dst_aux));
                }
                wf_hoist_map_shift(map, gap_start, gap_end, first_lo, shift);
                if (shift != 0)
                {
                    for (uint32_t b = spans[c - 1].last_bb + 1; b < sp->first_bb; b += 1)
                    {
                        out_blocks[b].inst_off += shift;
                    }
                }
            }
        }
        // 4. Copy the untouched prefix [0, first_lo) only when writing into a fresh buffer.
        if (!in_place && first_lo != 0)
        {
            memcpy(dst_insts, src_insts, (size_t)first_lo * sizeof(*dst_insts));
            memcpy(dst_aux, src_aux, (size_t)first_lo * sizeof(*dst_aux));
        }
        // 5. Commit updated metadata and wire CFG edges for guarded loops.
        if (was_shared)
        {
            *saved = *saved == NULL ? saved_copy : *saved;
            *shared = false;
            fn->phi_args = out_phi_args;
            fn->call_args = out_call_args;
            fn->home_writes = out_hw;
        }
        fn->insts = dst_insts;
        fn->aux = dst_aux;
        fn->inst_count = new_ni;
        if (!in_place || guards != 0)
        {
            fn->inst_cap = new_ni;
        }
        if (at_mod_tail && extra != 0)
        {
            mod->insts_used += extra;
        }
        fn->blocks = out_blocks;
        if (guards != 0)
        {
            fn->block_count = nb + guards;
            fn->block_cap = nb + guards;
            fn->preds = out_preds;
            fn->pred_cap = fn->pred_count + edges;
            fn->succs = out_succs;
            fn->succ_cap = fn->succ_count + 3 * guards;
            for (uint32_t k = 0; k < loop_count; k += 1)
            {
                const WfHoistLoop* const lp = &loops[k];
                if (lp->guarded)
                {
                    WfOptBlock* const from = &fn->blocks[lp->from];
                    const WfOptBlock* const head = &fn->blocks[lp->head];
                    WfOptBlock* const front = &fn->blocks[lp->front];
                    const uint32_t jump = front->inst_off + front->inst_count - 1;
                    const bool yes = fn->insts[from->inst_off + from->inst_count - 1].op1 == lp->front;
                    uint32_t place = 0;
                    while (fn->preds[head->pred_off + place] != lp->from)
                    {
                        place += 1;
                    }
                    fn->preds[head->pred_off + place] = lp->front;
                    fn->aux[jump].imm_u64 = wf_ir_aux_pack(lp->head, place);
                    from->succ_off = fn->succ_count;
                    from->succ_count = 2;
                    fn->succs[fn->succ_count + (yes ? 0 : 1)] = lp->front;
                    fn->succs[fn->succ_count + (yes ? 1 : 0)] = lp->outside;
                    front->succ_off = fn->succ_count + 2;
                    front->succ_count = 1;
                    fn->succs[front->succ_off] = lp->head;
                    fn->succ_count += 3;
                    wf_opt_term_set_edge_ord(fn, lp->from, yes ? 0 : 1, wf_hoist_pred(fn, lp->front, lp->from));
                    wf_opt_term_set_edge_ord(fn, lp->from, yes ? 1 : 0, wf_hoist_pred(fn, lp->outside, lp->from));
                }
            }
        }
        // 6. Range-filtered operand renumbering.
        wf_hoist_renumber(fn, map, first_lo, last_hi, ni, new_ni);
        *keep_arena = was_shared || guards != 0;
    }
    return ok;
}

// Moves what is the same in each turn out of the loops of R's function, in place when not *SHARED (else saving the original in *SAVED).
// Returns whether anything moved.
static bool wf_hoist_run(WfOptIrArena* arena, WfValues* r, WfOptFunc** saved, bool* shared, WfOptModule* mod)
{
    WfOptFunc* const fn = r->fn;
    const size_t mark = arena->used;
    const uint32_t nb = fn->block_count;
    bool changed = false;
    bool keep_arena = false;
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
                changed = wf_hoist_apply(arena, fn, &w, saved, shared, mod, &keep_arena);
            }
        }
    }
    arena->used = !changed || !keep_arena ? mark : arena->used;
    return changed;
}
