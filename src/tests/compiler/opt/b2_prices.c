// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What integers and pointers over calls cost (#6460), for wf_opt_b2_test: prices of small functions worked out by hand, and for any function
// K-RA's prices against its operations and against the stores and loads that it wrote.
// tests/compiler/opt/b2.c includes this file.
#pragma once

// In tests/compiler/opt/b2.c, behind this file.
static const WfOptB2FuncOut* b2_mask_compile(B2xSuite* s, const char* ir, size_t len, WfOptEmitOut* emit);
static void b2_mask_close(B2xSuite* s);

// What values cost, in quarters of an instruction times their blocks' weights: what their prices say, and what stands in the code.
typedef struct B2PriceSums B2PriceSums;
struct B2PriceSums
{
    uint32_t stores[2];
    uint32_t back[2]; // loads back into the register
};

// The weight of block B of OUT: ten times as much for each loop, and a quarter of that if it calls.
static uint32_t b2_price_weight(const WfOptB2FuncOut* out, uint32_t b)
{
    const uint32_t weight = (uint32_t)wf_b2_loop_weight(out->loop_depth[b]);
    bool calls = false;
    for (uint32_t k = out->bb_vmop_off[b]; k < out->bb_vmop_off[b] + out->bb_vmop_cnt[b]; k += 1u)
    {
        calls = calls || (wf_b2_soa_mop_info[out->vmops[k].op].haz & 0xFFFFu) != 0u;
    }
    return calls ? weight : weight * 4u;
}

// Whether operation M reads value V in a register if V is in a slot: neither a move into an argument or variable, nor an indirect callee, nor an operation
// that takes the slot as its second operand.
static bool b2_price_reads(const WfOptMop* m, uint32_t v)
{
    const bool reads = m->v_src0 == v || m->v_src1 == v || m->v_src2 == v;
    const bool moves = m->op == WF_MOP2_ARG_MOV || m->op == WF_MOP2_HOME_MOV || m->op == WF_MOP2_CALL_IND;
    const bool folds = m->v_src1 == v && m->v_src0 != v && (m->flags & (BUSTER_WF_VMOP_F_SPILL_FOLD | BUSTER_WF_VMOP_F_HAS_MEM)) == BUSTER_WF_VMOP_F_SPILL_FOLD;
    return reads && !moves && !folds;
}

// What a slot costs each value of function FN, one operation after the other.
static void b2_price_slots(const WfOptFunc* fn, const WfOptB2FuncOut* out, uint32_t* cost)
{
    memset(cost, 0, ((size_t)out->val_count + 1u) * sizeof(uint32_t));
    for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        const uint32_t weight = b2_price_weight(out, b);
        for (uint32_t k = out->bb_vmop_off[b]; k < out->bb_vmop_off[b] + out->bb_vmop_cnt[b]; k += 1u)
        {
            const WfOptMop* const m = &out->vmops[k];
            const uint32_t names[3] = { m->v_src0, m->v_src1 != m->v_src0 ? m->v_src1 : out->val_count, m->v_src2 != m->v_src0 && m->v_src2 != m->v_src1 ? m->v_src2 : out->val_count };
            for (uint32_t s = 0u; s < 3u; s += 1u)
            {
                cost[names[s]] += names[s] < out->val_count && b2_price_reads(m, names[s]) ? weight : 0u;
            }
            cost[m->v_dst] += weight;
        }
        for (uint32_t i = fn->blocks[b].inst_off; i < fn->blocks[b].inst_off + fn->blocks[b].phi_count; i += 1u)
        {
            cost[i] += wf_b2_bit_get(out->live_bits, i) ? weight : 0u;
        }
    }
}

// Whether a price says that the value got a register that calls destroy.
static bool b2_price_keeps(const WfOptB2Price* price)
{
    return price->keep != 0u && price->reg < 16u && (BUSTER_WF_B2_GPR_CALLER_MASK >> price->reg & 1u) != 0u && price->slot != BUSTER_WF_B2_SLOT_NONE;
}

// Checks the prices that K-RA has worked out for function FI, FN, against its operations, and those of the values that got registers which calls destroy
// against the code, for each register and slot. Their stores and the loads back into those registers are exactly what the price says. The load of a last read
// can be missing: operands that can change places may fold the slot after all. A function without prices may have none of these stores and loads.
static bool b2_check_prices(WfOptIrArena* arena, const WfOptFunc* fn, uint32_t fi, const WfOptB2FuncOut* out, WfOptB2VerifyErr* err)
{
    const uint32_t nval = out->val_count;
    const size_t used = arena->used;
    uint32_t* const cost = out->prices != NULL ? (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)nval + 1u) * sizeof(uint32_t), 64u) : NULL;
    B2PriceSums* const sums = out->prices != NULL ? (B2PriceSums*)wf_opt_ir_arena_zalloc(arena, ((size_t)out->spill_slot_count + 1u) * 16u * sizeof(B2PriceSums), 64u) : NULL;
    const char* bad = out->prices != NULL && (cost == NULL || sums == NULL) ? "no memory for the prices" : NULL;
    uint32_t at = 0u;
    uint64_t last[2] = { 0u, 0u }; // the loads of last reads
    bool split = false;
    if (out->prices != NULL && bad == NULL)
    {
        b2_price_slots(fn, out, cost);
        for (uint32_t v = 0u; v < nval && bad == NULL; v += 1u)
        {
            const WfOptB2Price* const price = &out->prices[v];
            if (price->known != 0u)
            {
                at = v;
                bad = price->in_slot != cost[v]                                      ? "a slot's price isn't what the operations say"
                      : price->keep != price->stores + price->back + price->last ? "the price in a register isn't what the way through each block says"
                                                                                  : NULL;
                if (b2_price_keeps(price))
                {
                    B2PriceSums* const sum = &sums[(size_t)price->slot * 16u + price->reg];
                    sum->stores[0] += price->stores;
                    sum->back[0] += price->back;
                    last[0] += price->last;
                }
            }
        }
        for (uint32_t ri = 0u; ri < out->rpo_count && bad == NULL; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const uint32_t weight = b2_price_weight(out, b);
            for (uint32_t k = out->bb_pmop_off[b]; k < out->bb_pmop_off[b] + out->bb_pmop_cnt[b]; k += 1u)
            {
                const WfOptPhysMop* const pm = &out->pmops[k];
                const WfOptPhysCert* const pc = &out->pcerts[k];
                const bool store = pm->op == WF_MOP2_SPILL_STORE;
                if (pc->kept == 1u)
                {
                    B2PriceSums* const sum = &sums[(size_t)pc->slot * 16u + (store ? pm->src0_reg : pm->dst_reg)];
                    sum->stores[1] += store ? weight : 0u;
                    sum->back[1] += store ? 0u : weight;
                }
                last[1] += pc->kept == 2u ? weight : 0u;
                // Zen 5 fuses a compare with the branch behind it, so a load for what comes behind the block stands in front of both, unless the compare is in front
                // of a call or of moves into variables.
                const uint32_t term = out->bb_vmop_off[b] + out->bb_vmop_cnt[b] - 1u;
                const bool splits = pc->kept == 1u && !store && pm[1].op == WF_MOP2_JCC && term > out->bb_vmop_off[b] && out->vmops[term - 1u].op != WF_MOP2_HOME_MOV &&
                                    (wf_b2_soa_mop_info[out->vmops[term - 1u].op].haz & 0xFFFFu) == 0u;
                at = splits ? k : at;
                split = split || splits;
            }
        }
        bad = bad == NULL && split ? "a load between a compare and its branch" : bad;
        for (uint32_t k = 0u; k < out->spill_slot_count * 16u && bad == NULL; k += 1u)
        {
            const B2PriceSums* const sum = &sums[k];
            at = k;
            bad = sum->stores[0] != sum->stores[1] ? "other stores than the price says" : sum->back[0] != sum->back[1] ? "other loads back into the register than the price says" : NULL;
        }
        bad = bad == NULL && last[1] > last[0] ? "more loads of last reads than the prices say" : bad;
    }
    for (uint32_t k = 0u; k < out->pmop_count && out->prices == NULL && bad == NULL; k += 1u)
    {
        at = k;
        bad = out->pcerts[k].kept != 0u ? "a store or load of a value over calls, but no prices" : NULL;
    }
    if (bad != NULL)
    {
        wf_b2v_fail(err, fi, 0u, at, "prices", bad);
    }
    arena->used = used;
    return bad == NULL;
}

// Checks the prices of all functions of S. Says how many values have one, how many of those got registers that calls destroy, and how many functions have none.
static bool b2_check_suite_prices(B2xSuite* s)
{
    uint32_t priced = 0u;
    uint32_t kept = 0u;
    uint32_t without = 0u;
    uint32_t bad = 0u;
    for (uint32_t fi = 0u; fi < s->mod.func_count; fi += 1u)
    {
        const WfOptFunc* const fn = &s->mod.funcs[fi];
        WfOptB2FuncOut out;
        WfOptB2VerifyErr err;
        memset(&out, 0, sizeof(out));
        memset(&err, 0, sizeof(err));
        err.ok = true;
        const bool made = wf_b2_soa_run_func(&s->code.work, &s->code.soa.funcs[fi], fi, WF_B2_K_ALL, true, &out);
        if (!made || !b2_check_prices(&s->scratch, fn, fi, &out, &err))
        {
            const WfOptSymbol* const sym = &s->mod.syms[fn->sym_id];
            bad += 1u;
            if (bad <= 10u)
            {
                printf("[exec] FAIL: prices of %.*s: %s (%u)\n", (int)sym->name_len, s->mod.str_pool + sym->name_off, made ? err.msg : "not compiled", err.item_idx);
            }
        }
        without += made && out.prices == NULL ? 1u : 0u;
        for (uint32_t v = 0u; v < out.val_count && out.prices != NULL; v += 1u)
        {
            priced += out.prices[v].keep != 0u ? 1u : 0u;
            kept += b2_price_keeps(&out.prices[v]) ? 1u : 0u;
        }
    }
    printf("[exec] prices: %u values over calls, %u in registers that calls destroy: %u functions with others than their operations say, %u without any\n", priced, kept, bad, without);
    return bad == 0u && kept != 0u;
}

// Which value of a function its hand-worked price is for: the result of its only multiplication, or a variable.
typedef struct B2PriceCase B2PriceCase;
struct B2PriceCase
{
    const char* name;
    uint32_t others; // so many other values live from the first block to the last one
    uint32_t home;   // the variable, or UINT32_MAX
    uint32_t stores;
    uint32_t back;
    uint32_t last;
    uint32_t in_slot;
    const char* homes; // their types
    const char* first; // the end of the first block, behind parameters %0 and %1 of type i64 and %2 of type i1, and constants 0 and 1 in %3 and %4
    const char* rest;  // the other blocks, in which $ is the sum of all others and the last operand
};

// In quarters of an instruction: 1 in a block that calls, 4 in one that doesn't, and ten times as much for each loop.
static const B2PriceCase b2_price_cases[] = {
    // Over calls at depths 0, 1 and 2, the cheapest block first. One that stopped at the first call would say 1.
    { "loops", 0u, UINT32_MAX, 111u, 111u, 0u, 4u, NULL, "  %10:i64 = mul %0, %1\n  br bb1\n",
      "bb1:\n  call @g()\n  br bb2\nbb2:\n  %11:i64 = phi2 %3, %16\n  call @g()\n  br bb3\nbb3:\n  %12:i64 = phi2 %3, %13\n  call @g()\n  %13:i64 = add %12, %4\n"
      "  %14:i1 = icmp ult %13, %1\n  cond_br %14, bb3, bb4\nbb4:\n  %16:i64 = add %11, %4\n  %17:i1 = icmp ult %16, %1\n  cond_br %17, bb2, bb5\nbb5:\n  %18:i64 = sub $, %10\n  ret %18\n" },
    // In one block over two calls and read behind each, in a function of one block and in one of three.
    { "one block", 0u, UINT32_MAX, 1u, 0u, 2u, 3u, NULL,
      "  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%0)\n  %12:i64 = sub %10, %11\n  %13:i64 = call @h(%12)\n  %14:i64 = sub %10, %13\n  ret %14\n", "" },
    { "one of three", 0u, UINT32_MAX, 1u, 0u, 2u, 3u, NULL, "  cond_br %2, bb1, bb2\n",
      "bb1:\n  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%0)\n  %12:i64 = sub %10, %11\n  %13:i64 = call @h(%12)\n  %14:i64 = sub %10, %13\n  ret %14\nbb2:\n  ret $\n" },
    // Read twice behind a call it comes back to its register, and a second operand that an operation can take from the slot costs nothing.
    { "read twice", 0u, UINT32_MAX, 1u, 1u, 0u, 3u, NULL,
      "  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%0)\n  %12:i64 = sub %10, %11\n  %13:i64 = sub %10, %12\n  ret %13\n", "" },
    { "folds", 0u, UINT32_MAX, 1u, 0u, 0u, 1u, NULL, "  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%0)\n  %12:i64 = sub %11, %10\n  ret %12\n", "" },
    { "an argument", 0u, UINT32_MAX, 1u, 0u, 0u, 1u, NULL, "  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%0)\n  %12:i64 = call @h(%10)\n  ret %12\n", "" },
    // Two variables trade values behind a call, whichever move comes first: both need their slots, and what they get is in their registers.
    { "trade, first", 0u, 0u, 1u, 0u, 0u, 9u, "i64, i64", "  home_write %h0 = %0\n  home_write %h1 = %1\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h0 = %h1\n  home_write %h1 = %h0\n  br bb2\nbb2:\n  %10:i64 = sub %h0, %h1\n  ret %10\n" },
    { "trade, second", 0u, 1u, 1u, 0u, 0u, 5u, "i64, i64", "  home_write %h0 = %0\n  home_write %h1 = %1\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h0 = %h1\n  home_write %h1 = %h0\n  br bb2\nbb2:\n  %10:i64 = sub %1, %h1\n  %11:i64 = sub %10, %h0\n  ret %11\n" },
    { "trade, turned, first", 0u, 0u, 1u, 0u, 0u, 5u, "i64, i64", "  home_write %h0 = %0\n  home_write %h1 = %1\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h1 = %h0\n  home_write %h0 = %h1\n  br bb2\nbb2:\n  %10:i64 = sub %1, %h1\n  %11:i64 = sub %10, %h0\n  ret %11\n" },
    { "trade, turned, second", 0u, 1u, 1u, 0u, 0u, 5u, "i64, i64", "  home_write %h0 = %0\n  home_write %h1 = %1\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h1 = %h0\n  home_write %h0 = %h1\n  br bb2\nbb2:\n  %10:i64 = sub %1, %h1\n  %11:i64 = sub %10, %h0\n  ret %11\n" },
    // One variable takes a second one's value, and that a third one's: the second and the third need their slots.
    { "chain, second", 0u, 1u, 1u, 0u, 0u, 5u, "i64, i64, i64", "  %10:i64 = xor %0, %1\n  home_write %h0 = %0\n  home_write %h1 = %1\n  home_write %h2 = %10\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h0 = %h1\n  home_write %h1 = %h2\n  br bb2\nbb2:\n  %11:i64 = sub %1, %h1\n  %12:i64 = sub %11, %h0\n  ret %12\n" },
    { "chain, third", 0u, 2u, 1u, 0u, 0u, 4u, "i64, i64, i64", "  %10:i64 = xor %0, %1\n  home_write %h0 = %0\n  home_write %h1 = %1\n  home_write %h2 = %10\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h0 = %h1\n  home_write %h1 = %h2\n  br bb2\nbb2:\n  %11:i64 = sub %1, %h1\n  %12:i64 = sub %11, %h0\n  ret %12\n" },
    { "chain, turned, second", 0u, 1u, 1u, 0u, 0u, 5u, "i64, i64, i64", "  %10:i64 = xor %0, %1\n  home_write %h0 = %0\n  home_write %h1 = %1\n  home_write %h2 = %10\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h1 = %h2\n  home_write %h0 = %h1\n  br bb2\nbb2:\n  %11:i64 = sub %1, %h1\n  %12:i64 = sub %11, %h0\n  ret %12\n" },
    { "chain, turned, third", 0u, 2u, 1u, 0u, 0u, 4u, "i64, i64, i64", "  %10:i64 = xor %0, %1\n  home_write %h0 = %0\n  home_write %h1 = %1\n  home_write %h2 = %10\n  br bb1\n",
      "bb1:\n  call @g()\n  home_write %h1 = %h2\n  home_write %h0 = %h1\n  br bb2\nbb2:\n  %11:i64 = sub %1, %h1\n  %12:i64 = sub %11, %h0\n  ret %12\n" },
    // Behind the call only a phi in the next block takes it: as its first or second operand, among few values and among more than a row's word holds.
    { "phi, first", 0u, UINT32_MAX, 1u, 1u, 0u, 1u, NULL, "  cond_br %2, bb1, bb2\n",
      "bb1:\n  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%1)\n  br bb3\nbb2:\n  br bb3\nbb3:\n  %12:i64 = phi2 %10, %1\n  %13:i64 = sub %12, $\n  ret %13\n" },
    { "phi, second", 0u, UINT32_MAX, 1u, 1u, 0u, 1u, NULL, "  cond_br %2, bb1, bb2\n",
      "bb1:\n  br bb3\nbb2:\n  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%1)\n  br bb3\nbb3:\n  %12:i64 = phi2 %1, %10\n  %13:i64 = sub %12, $\n  ret %13\n" },
    { "phi, first of many", 80u, UINT32_MAX, 1u, 1u, 0u, 1u, NULL, "  cond_br %2, bb1, bb2\n",
      "bb1:\n  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%1)\n  br bb3\nbb2:\n  br bb3\nbb3:\n  %12:i64 = phi2 %10, %1\n  %13:i64 = sub %12, $\n  ret %13\n" },
    { "phi, second of many", 80u, UINT32_MAX, 1u, 1u, 0u, 1u, NULL, "  cond_br %2, bb1, bb2\n",
      "bb1:\n  br bb3\nbb2:\n  %10:i64 = mul %0, %1\n  %11:i64 = call @h(%1)\n  br bb3\nbb3:\n  %12:i64 = phi2 %1, %10\n  %13:i64 = sub %12, $\n  ret %13\n" },
    // And a phi of its own block, on the edge back.
    { "own phi", 0u, UINT32_MAX, 10u, 10u, 0u, 10u, NULL, "  br bb1\n",
      "bb1:\n  %10:i64 = phi2 %0, %11\n  %11:i64 = mul %10, %1\n  %12:i64 = call @h(%1)\n  %13:i1 = icmp ult %12, %1\n  cond_br %13, bb1, bb2\nbb2:\n  %14:i64 = sub %10, $\n  ret %14\n" },
    { "own phi of many", 80u, UINT32_MAX, 10u, 10u, 0u, 10u, NULL, "  br bb1\n",
      "bb1:\n  %10:i64 = phi2 %0, %11\n  %11:i64 = mul %10, %1\n  %12:i64 = call @h(%1)\n  %13:i1 = icmp ult %12, %1\n  cond_br %13, bb1, bb2\nbb2:\n  %14:i64 = sub %10, $\n  ret %14\n" },
};

// Puts C's function at IR, which has CAP bytes: its other values are made in its first block and summed up where its text says $. Returns its length.
static size_t b2_price_text(const B2PriceCase* c, char* ir, size_t cap)
{
    size_t at = (size_t)snprintf(ir, cap, "extern fn @g() -> void\nextern fn @h(i64) -> i64\nfn @f(i64, i64, i1) -> i64 [auto] {\n%s%s%s", c->homes != NULL ? "  homes [" : "", c->homes != NULL ? c->homes : "",
                                 c->homes != NULL ? "]\n" : "");
    at += (size_t)snprintf(ir + at, cap - at, "bb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i1 = param 2\n  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n");
    for (uint32_t k = 0u; k < c->others; k += 1u)
    {
        at += (size_t)snprintf(ir + at, cap - at, "  %%%u:i64 = sub %%%u, %%1\n", 100u + k, k == 0u ? 0u : 99u + k);
    }
    at += (size_t)snprintf(ir + at, cap - at, "%s", c->first);
    // The sum goes in front of the operation that takes it.
    const char* const sum = strchr(c->rest, '$');
    const char* line = sum;
    while (line != NULL && line[-1] != '\n')
    {
        line -= 1;
    }
    at += (size_t)snprintf(ir + at, cap - at, "%.*s", line != NULL ? (int)(line - c->rest) : (int)strlen(c->rest), c->rest);
    for (uint32_t k = 0u; line != NULL && k < c->others; k += 1u)
    {
        at += (size_t)snprintf(ir + at, cap - at, "  %%%u:i64 = xor %%%u, %%%u\n", 300u + k, k == 0u ? 1u : 299u + k, 100u + k);
    }
    if (line != NULL)
    {
        at += (size_t)snprintf(ir + at, cap - at, "%.*s%%%u%s}\n", (int)(sum - line), line, c->others == 0u ? 1u : 299u + c->others, sum + 1);
    }
    else
    {
        at += (size_t)snprintf(ir + at, cap - at, "}\n");
    }
    return at;
}

// How many of COUNT values from row FROM on got registers that calls keep, that they destroy, and slots.
static void b2_price_places(const WfOptB2FuncOut* out, uint32_t from, uint32_t count, uint32_t places[3])
{
    places[0] = 0u;
    places[1] = 0u;
    places[2] = 0u;
    for (uint32_t v = from; v < from + count; v += 1u)
    {
        const uint8_t reg = out->prices[v].reg;
        places[reg >= 16u ? 2u : (BUSTER_WF_B2_GPR_CALLEE_MASK >> reg & 1u) != 0u ? 0u : 1u] += 1u;
    }
}

// Two functions that have CHEAP values first and then DEAR ones, all of them over calls, as text at IR. In front of the return every value is read once. In front of
// that the first function reads all twice, and then the dear ones behind another call, and the second one reads the dear ones in its loop.
static const uint32_t b2_choice_cheap[2] = { 5u, 14u };
static const uint32_t b2_choice_dear[2] = { 3u, 7u };

static size_t b2_choice_text(uint32_t which, char* ir, size_t room)
{
    const uint32_t cheap = b2_choice_cheap[which];
    const uint32_t dear = b2_choice_dear[which];
    size_t at = (size_t)snprintf(ir, room, "extern fn @g() -> void\nfn @f(i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n");
    for (uint32_t k = 0u; k < cheap + dear; k += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = sub %%%u, %%1\n", 2u + k, k == 0u ? 0u : 1u + k);
    }
    uint32_t next = 100u;
    uint32_t sum = 0u;
    at += (size_t)snprintf(ir + at, room - at, which == 0u ? "  call @g()\n" : "  br bb1\nbb1:\n  call @g()\n  %%50:i64 = iconst 0\n  %%51:i64 = iconst 1\n  %%52:i64 = iconst 9\n  br bb2\nbb2:\n"
                                                                                     "  %%53:i64 = phi2 %%50, %%54\n  %%55:i64 = phi2 %%50, %%56\n");
    for (uint32_t turn = 0u; turn < 3u; turn += 1u)
    {
        const uint32_t from = which == 0u ? (turn == 0u ? 0u : cheap) : turn < 2u ? cheap : 0u;
        const uint32_t times = which == 0u && turn < 2u ? 2u : 1u;
        sum = which == 0u ? (turn == 0u ? 2u : sum) : turn == 0u ? 55u : turn == 1u ? sum : 56u;
        for (uint32_t k = from; k < cheap + dear && !(which == 0u && turn == 2u); k += 1u)
        {
            for (uint32_t t = 0u; t < times; t += 1u)
            {
                at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = sub %%%u, %%%u\n", next, 2u + k, sum);
                sum = next;
                next += 1u;
            }
        }
        if (which == 0u && turn == 0u)
        {
            at += (size_t)snprintf(ir + at, room - at, "  call @g()\n");
        }
        else if (which == 1u && turn == 1u)
        {
            at += (size_t)snprintf(ir + at, room - at, "  %%56:i64 = xor %%%u, %%55\n  %%54:i64 = add %%53, %%51\n  %%57:i1 = icmp ult %%54, %%52\n  cond_br %%57, bb2, bb3\nbb3:\n", sum);
        }
    }
    at += (size_t)snprintf(ir + at, room - at, "  ret %%%u\n}\n", sum);
    return at;
}

// Whether the values that would lose most get the registers. Two functions have CHEAP values first and then DEAR ones, all of them over calls:
//   - Five that take the registers that calls keep, and three that lose more without one. The three get those, and each value that gives its register up gets one
//     that calls destroy: eight values, and no slot.
//   - Fourteen that a slot costs little, for all fourteen registers, and seven that a loop reads, more than there are registers that calls keep. The loop needs
//     eleven registers: for those seven, its two variables, a difference and the next one. So eleven of the fourteen get slots, and none of the seven.
static bool b2_run_call_choices(bool quiet)
{
    const char* bad = NULL;
    for (uint32_t which = 0u; which < 2u && bad == NULL; which += 1u)
    {
        const uint32_t cheap = b2_choice_cheap[which];
        const uint32_t dear = b2_choice_dear[which];
        char ir[8192];
        B2xSuite s;
        WfOptB2FuncOut out;
        WfOptB2VerifyErr err;
        WfOptIrArena arena;
        memset(&out, 0, sizeof(out));
        memset(&err, 0, sizeof(err));
        err.ok = true;
        const bool made = wf_opt_ir_arena_init(&arena, UINT64_C(16) << 20) && b2_mask_compile(&s, ir, b2_choice_text(which, ir, sizeof(ir)), NULL) != NULL &&
                          wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &out) && out.prices != NULL &&
                          b2_check_prices(&arena, &s.mod.funcs[0], 0u, &out, &err);
        uint32_t places[2][3] = { { 0u } };
        if (made)
        {
            b2_price_places(&out, 2u, cheap, places[0]);
            b2_price_places(&out, 2u + cheap, dear, places[1]);
        }
        const bool right = which == 0u ? places[1][0] == 3u && places[0][2] == 0u && places[0][1] == 3u : places[1][2] == 0u && places[0][2] == 11u;
        bad = !made ? "not compiled, or another price than the operations say" : right ? NULL : which == 0u ? "a value that gave its register up went to a slot" : "a value that a loop reads went to a slot, or more of the others than it needs registers";
        if (bad != NULL)
        {
            fprintf(stderr, "SELF-TEST FAIL [prices]: %s; %u, %u and %u of the cheap ones and %u, %u and %u of the dear ones got a register that calls keep, one that they destroy, and a slot %s\n", bad,
                    places[0][0], places[0][1], places[0][2], places[1][0], places[1][1], places[1][2], err.ok ? "" : err.msg);
        }
        b2_mask_close(&s);
        wf_opt_ir_arena_destroy(&arena);
    }
    if (bad == NULL && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: the values over calls that would lose most get registers, and one that gives its register up gets another where one is free\n");
    }
    return bad == NULL;
}

// Whether COUNT elements of SIZE bytes at A and at B are the same. There can be none, and then nothing at A or B.
static bool b2_price_same(const void* a, const void* b, size_t count, size_t size)
{
    return count == 0u || (a != NULL && b != NULL && memcmp(a, b, count * size) == 0);
}

// A function in which nothing takes more memory than recording the prices, as text at IR: 24 values over 60 blocks that only call. Each is read once behind them, so none
// is worth a register that calls destroy, and K-RA needs no list of stores and loads.
static size_t b2_price_long_text(char* ir, size_t room)
{
    size_t at = (size_t)snprintf(ir, room, "extern fn @g() -> void\nfn @f(i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n");
    for (uint32_t k = 0u; k < 24u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = sub %%%u, %%1\n", 2u + k, k == 0u ? 0u : 1u + k);
    }
    for (uint32_t b = 1u; b <= 60u; b += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  br bb%u\nbb%u:\n  call @g()\n", b, b);
    }
    for (uint32_t k = 1u; k < 24u; k += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = sub %%%u, %%%u\n", 100u + k, 2u + k, k == 1u ? 2u : 99u + k);
    }
    at += (size_t)snprintf(ir + at, room - at, "  ret %%123\n}\n");
    return at;
}

// Whether less memory only ever makes K-RA fail. A function without prices passes their check, so K-RA may not leave them out because it can't record them. Each
// function of this file gets every limit of memory up to what it takes, and either fails or has the prices and operations that it has without one.
static bool b2_run_price_memory(bool quiet)
{
    char ir[16384];
    const uint32_t functions = 3u + (uint32_t)(sizeof(b2_price_cases) / sizeof(b2_price_cases[0]));
    uint32_t failed = 0u;
    uint32_t whole = 0u;
    bool ok = true;
    for (uint32_t which = 0u; which < functions && ok; which += 1u)
    {
        B2xSuite s;
        WfOptB2FuncOut full;
        WfOptIrArena arena;
        memset(&s, 0, sizeof(s));
        memset(&full, 0, sizeof(full));
        const size_t size = which < 2u    ? b2_choice_text(which, ir, sizeof(ir))
                            : which == 2u ? b2_price_long_text(ir, sizeof(ir))
                                          : b2_price_text(&b2_price_cases[which - 3u], ir, sizeof(ir));
        ok = wf_opt_ir_arena_init(&arena, UINT64_C(16) << 20) && b2_mask_compile(&s, ir, size, NULL) != NULL &&
             wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &full) && full.prices != NULL;
        WfOptB2Price* const prices = ok ? (WfOptB2Price*)wf_opt_ir_arena_alloc(&arena, (size_t)full.val_count * sizeof(WfOptB2Price), 64u) : NULL;
        WfOptPhysMop* const mops = ok ? (WfOptPhysMop*)wf_opt_ir_arena_alloc(&arena, ((size_t)full.pmop_count + full.edge_mop_count) * sizeof(WfOptPhysMop), 64u) : NULL;
        ok = prices != NULL && mops != NULL;
        if (ok)
        {
            memcpy(prices, full.prices, (size_t)full.val_count * sizeof(WfOptB2Price));
            memcpy(mops, full.pmops, (size_t)full.pmop_count * sizeof(WfOptPhysMop));
            memcpy(mops + full.pmop_count, full.edge_mops, (size_t)full.edge_mop_count * sizeof(WfOptPhysMop));
        }
        WfOptIrArena* const work = &s.code.work.arena;
        const size_t cap = work->cap;
        for (size_t limit = 64u; limit <= work->high_water && ok; limit += 64u)
        {
            WfOptB2FuncOut out;
            memset(&out, 0, sizeof(out));
            work->cap = limit;
            const bool made = wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &out);
            failed += made ? 0u : 1u;
            whole += made ? 1u : 0u;
            ok = !made || (out.pmop_count == full.pmop_count && out.edge_mop_count == full.edge_mop_count && b2_price_same(out.prices, prices, full.val_count, sizeof(WfOptB2Price)) &&
                           b2_price_same(out.pmops, mops, full.pmop_count, sizeof(WfOptPhysMop)) && b2_price_same(out.edge_mops, mops + full.pmop_count, full.edge_mop_count, sizeof(WfOptPhysMop)));
            if (!ok)
            {
                fprintf(stderr, "SELF-TEST FAIL [prices]: function %u has %s with only %zu of %zu bytes\n", which, out.prices == NULL ? "no prices" : "other prices or operations", limit, work->high_water);
            }
        }
        work->cap = cap;
        b2_mask_close(&s);
        wf_opt_ir_arena_destroy(&arena);
    }
    if (ok && (failed == 0u || whole == 0u))
    {
        fprintf(stderr, "SELF-TEST FAIL [prices]: %u limits of memory made K-RA fail, and %u didn't\n", failed, whole);
        ok = false;
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: with less memory K-RA fails (%u limits) or gives the same prices and operations (%u): %u functions\n", failed, whole, functions);
    }
    return ok;
}

// Whether prices are right in a function of a size that few of the corpora have: 2100 values over calls, so that rows take more than one vector and the values with a
// number share bits. Two loops, one in the other, call and read every 7th and every 11th of them. Behind both each is read once.
static bool b2_run_many_prices(bool quiet)
{
    const uint32_t values = 2100u;
    const size_t room = (size_t)1u << 19;
    B2xSuite s;
    WfOptB2FuncOut out;
    WfOptB2VerifyErr err;
    WfOptIrArena arena;
    memset(&s, 0, sizeof(s));
    memset(&out, 0, sizeof(out));
    memset(&err, 0, sizeof(err));
    err.ok = true;
    char* const ir = wf_opt_ir_arena_init(&arena, UINT64_C(64) << 20) ? (char*)wf_opt_ir_arena_alloc(&arena, room, 64u) : NULL;
    bool ok = ir != NULL;
    size_t at = ok ? (size_t)snprintf(ir, room, "extern fn @g() -> void\nfn @f(i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n") : 0u;
    uint32_t next = 2u;
    for (uint32_t k = 0u; k < values && ok; k += 1u, next += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = sub %%%u, %%1\n", next, k == 0u ? 0u : next - 1u);
    }
    // Numbers behind the values: 0, 1 and 9, then the two loops' counters and their next values.
    const uint32_t zero = 5000u;
    at += ok ? (size_t)snprintf(ir + at, room - at, "  %%5000:i64 = iconst 0\n  %%5001:i64 = iconst 1\n  %%5002:i64 = iconst 9\n  br bb1\nbb1:\n  %%5003:i64 = phi2 %%5000, %%5004\n  call @g()\n") : 0u;
    uint32_t sum = zero;
    next = 6000u;
    for (uint32_t k = 0u; k < values && ok; k += 11u, next += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = xor %%%u, %%%u\n", next, 2u + k, sum);
        sum = next;
    }
    at += ok ? (size_t)snprintf(ir + at, room - at, "  store %%1, %%%u align 1 alias 0\n  br bb2\nbb2:\n  %%5005:i64 = phi2 %%5000, %%5006\n", sum) : 0u;
    sum = zero;
    for (uint32_t k = 0u; k < values && ok; k += 7u, next += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = xor %%%u, %%%u\n", next, 2u + k, sum);
        sum = next;
    }
    at += ok ? (size_t)snprintf(ir + at, room - at, "  store %%1, %%%u align 1 alias 0\n  call @g()\n  %%5006:i64 = add %%5005, %%5001\n  %%5007:i1 = icmp ult %%5006, %%5002\n  cond_br %%5007, bb2, bb3\nbb3:\n"
                                                     "  %%5004:i64 = add %%5003, %%5001\n  %%5008:i1 = icmp ult %%5004, %%5002\n  cond_br %%5008, bb1, bb4\nbb4:\n", sum) : 0u;
    sum = zero;
    for (uint32_t k = 0u; k < values && ok; k += 1u, next += 1u)
    {
        at += (size_t)snprintf(ir + at, room - at, "  %%%u:i64 = xor %%%u, %%%u\n", next, 2u + k, sum);
        sum = next;
    }
    at += ok ? (size_t)snprintf(ir + at, room - at, "  ret %%%u\n}\n", sum) : 0u;
    ok = ok && at < room && b2_mask_compile(&s, ir, at, NULL) != NULL && wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &out) && out.prices != NULL;
    uint32_t over = 0u;
    for (uint32_t v = 0u; v < out.val_count && ok; v += 1u)
    {
        over += out.prices[v].keep != 0u ? 1u : 0u;
    }
    const bool checked = ok && over >= values && b2_check_prices(&arena, &s.mod.funcs[0], 0u, &out, &err);
    if (!checked)
    {
        fprintf(stderr, "SELF-TEST FAIL [prices]: many values: %s; %u of %u are over calls\n", !ok ? "not compiled" : err.ok ? "too few have a price" : err.msg, over, values);
    }
    else if (!quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: %u values over calls in two loops have the prices that their operations say\n", over);
    }
    b2_mask_close(&s);
    wf_opt_ir_arena_destroy(&arena);
    return checked;
}

// Whether K-RA works out what was worked out by hand.
static bool b2_run_call_prices(bool quiet)
{
    char ir[16384];
    uint32_t right = 0u;
    const uint32_t count = (uint32_t)(sizeof(b2_price_cases) / sizeof(b2_price_cases[0]));
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        const B2PriceCase* const c = &b2_price_cases[k];
        B2xSuite s;
        WfOptB2FuncOut out;
        WfOptB2VerifyErr err;
        memset(&out, 0, sizeof(out));
        memset(&err, 0, sizeof(err));
        err.ok = true;
        WfOptIrArena arena;
        const bool made = wf_opt_ir_arena_init(&arena, UINT64_C(16) << 20) && b2_mask_compile(&s, ir, b2_price_text(c, ir, sizeof(ir)), NULL) != NULL &&
                          wf_b2_soa_run_func(&s.code.work, &s.code.soa.funcs[0], 0u, WF_B2_K_ALL, true, &out) && out.prices != NULL;
        uint32_t v = c->home != UINT32_MAX && made ? out.inst_count + c->home : UINT32_MAX;
        for (uint32_t i = 0u; made && i < out.inst_count && c->home == UINT32_MAX; i += 1u)
        {
            v = s.mod.funcs[0].insts[i].op == WF_IR_OP_MUL ? i : v;
        }
        const WfOptB2Price none = { 0 };
        const WfOptB2Price* const price = made && v != UINT32_MAX ? &out.prices[v] : &none;
        const bool same = price->stores == c->stores && price->back == c->back && price->last == c->last && price->in_slot == c->in_slot && price->keep == c->stores + c->back + c->last;
        const bool checked = made && b2_check_prices(&arena, &s.mod.funcs[0], 0u, &out, &err);
        if (!same || !checked)
        {
            fprintf(stderr, "SELF-TEST FAIL [prices]: %s: %u stores, %u loads back, %u of last reads, together %u, and %u in a slot, by hand %u, %u, %u and %u; %s\n", c->name, price->stores, price->back,
                    price->last, price->keep, price->in_slot, c->stores, c->back, c->last, c->in_slot, made ? checked ? "checked" : err.msg : "not compiled");
        }
        right += same && checked ? 1u : 0u;
        b2_mask_close(&s);
        wf_opt_ir_arena_destroy(&arena);
    }
    if (right == count && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: %u prices of values over calls are what they are by hand: over loops, in one block, for variables that trade values, and where only a phi takes the value\n", count);
    }
    return right == count;
}
