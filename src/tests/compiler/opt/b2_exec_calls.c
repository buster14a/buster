// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values over calls (#6460): generated functions for wf_opt_b2_test --exec, in which K-RA leaves integers and pointers in registers
// that calls destroy, stores them in the blocks that need that, and loads them back. A call on a rare path isn't worth a push, so up
// to nine values stay in such registers over it. The ones in tests/compiler/opt/b2_exec_cases.c rarely get there.
// tests/compiler/opt/b2_exec_cases.c includes this file.
#pragma once

// COUNT values made of %0 and %1, in rows from FROM on. Returns the next row.
static uint32_t b2x_put_values(B2xGen* g, uint32_t count, uint32_t from)
{
    static const char* const ops[4] = { "sub", "xor", "add", "mul" };
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", from + k, ops[k % 4u], k == 0u ? 0u : from + k - 1u, (k + 1u) % 2u);
    }
    return from + count;
}

// A call with nine arguments, of COUNT values from FIRST on, and SUM among them. Row ID is its result.
static void b2x_put_ints_call(B2xGen* g, uint32_t id, uint32_t sum, uint32_t first, uint32_t count)
{
    b2x_put(g, "  %%%u:i64 = call @h_ints(%%%u", id, sum);
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        b2x_put(g, ", %%%u", count == 0u ? k % 2u : first + (k * 5u + 3u) % count);
    }
    b2x_put(g, ")\n");
}

// Folds COUNT values from FIRST on into %SUM, in rows from *NEXT on. Returns the last one.
static uint32_t b2x_put_sum(B2xGen* g, uint32_t sum, uint32_t first, uint32_t count, uint32_t* next)
{
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%3\n  %%%u:i64 = xor %%%u, %%%u\n", *next, sum, *next + 1u, *next, first + k);
        sum = *next + 1u;
        *next += 2u;
    }
    return sum;
}

// How the values are read behind a call.
enum B2xReads
{
    B2X_READS_NONE,
    B2X_READS_SECOND,   // as second operands, which can be a slot
    B2X_READS_FIRST,    // as first operands, which can't
    B2X_READS_TWICE,
    B2X_READS_ARGUMENT, // by the next call alone
    B2X_READS_COMMUTE,  // as first operands of an operation whose operands can change places
    B2X_READS_COUNT,
};

// Reads of COUNT values from FIRST on behind CALLS calls, of which the first stands in front of all and the others between them. Returns
// the row that depends on them. If nothing reads the values, that is one of them, and the last call, which stores to %4, is the last row.
static uint32_t b2x_put_reads(B2xGen* g, uint32_t reads, uint32_t calls, uint32_t sum, uint32_t first, uint32_t count, uint32_t* next)
{
    for (uint32_t c = 0u; c < calls; c += 1u)
    {
        if (reads == B2X_READS_NONE && c + 1u == calls)
        {
            b2x_put(g, "  %%%u:i32 = trunc %%%u\n  call @h_store(%%4, %%%u)\n", *next, sum, *next);
        }
        else
        {
            b2x_put_ints_call(g, *next, sum, first, reads == B2X_READS_ARGUMENT && c != 0u ? count : 0u);
            sum = *next;
        }
        *next += 1u;
        for (uint32_t turn = 0u; turn < (reads == B2X_READS_TWICE ? 2u : 1u); turn += 1u)
        {
            for (uint32_t k = c; k < count && reads != B2X_READS_NONE && reads != B2X_READS_ARGUMENT; k += calls)
            {
                const bool front = reads == B2X_READS_FIRST || reads == B2X_READS_COMMUTE;
                b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", *next, reads == B2X_READS_COMMUTE ? "add" : "sub", front ? first + k : sum, front ? sum : first + k);
                sum = *next;
                *next += 1u;
            }
        }
    }
    if (reads == B2X_READS_ARGUMENT)
    {
        b2x_put(g, "  %%%u:i64 = sub %%%u, %%1\n", *next, sum);
        sum = *next;
        *next += 1u;
    }
    return reads == B2X_READS_NONE ? first + count / 2u : sum;
}

// One arm of a branch calls, and the other reads the same values without a call. The values end in both arms, or live on behind them.
// Whichever arm comes first, the other one must find each value where the branch left it.
static void b2x_gen_call_arms(B2xGen* g)
{
    static const uint32_t counts[4] = { 3u, 6u, 9u, 13u };
    for (uint32_t which = 0u; which < 4u * B2X_READS_COUNT * 2u * 2u * 2u; which += 1u)
    {
        const uint32_t count = counts[which % 4u];
        const uint32_t reads = which / 4u % B2X_READS_COUNT;
        const uint32_t rest = which / (4u * B2X_READS_COUNT);
        const uint32_t calls = 1u + (rest & 1u);
        const uint32_t arm = 1u + (rest >> 1 & 1u); // the block that calls
        const bool on = (rest >> 2 & 1u) != 0u;
        char name[64];
        snprintf(name, sizeof(name), "over_arm%u_%s_%u_%u_%u", arm, on ? "on" : "end", count, reads, calls);
        b2x_def(g, B2X_FEW, "$a", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:ptr = symaddr @slot\n", BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        uint32_t next = b2x_put_values(g, count, 10u);
        b2x_put(g, "  cond_br %%2, bb1, bb2\n");
        uint32_t sums[2] = { 0u, 0u };
        for (uint32_t b = 1u; b <= 2u; b += 1u)
        {
            b2x_put(g, "bb%u:\n", b);
            sums[b - 1u] = b == arm ? b2x_put_reads(g, reads, calls, 0u, 10u, count, &next) : b2x_put_sum(g, 1u, 10u, count, &next);
            b2x_put(g, "  br bb3\n");
        }
        b2x_put(g, "bb3:\n  %%%u:i64 = phi2 %%%u, %%%u\n", next, sums[0], sums[1]);
        next += 1u;
        const uint32_t sum = on ? b2x_put_sum(g, next - 1u, 10u, count, &next) : next - 1u;
        b2x_put(g, "  ret %%%u\n}\n", sum);
    }
}

// The same in a single block, whose values no other block names.
static void b2x_gen_call_blocks(B2xGen* g)
{
    static const uint32_t counts[3] = { 4u, 8u, 13u };
    for (uint32_t which = 0u; which < 3u * B2X_READS_COUNT * 3u; which += 1u)
    {
        const uint32_t count = counts[which % 3u];
        const uint32_t reads = which / 3u % B2X_READS_COUNT;
        const uint32_t calls = 1u + which / (3u * B2X_READS_COUNT);
        char name[64];
        snprintf(name, sizeof(name), "over_block_%u_%u_%u", count, reads, calls);
        b2x_def(g, B2X_FEW, "$a", "i64, i64", "i64", "  %3:i64 = iconst 31\n  %4:ptr = symaddr @slot\n", BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        uint32_t next = b2x_put_values(g, count, 10u);
        const uint32_t sum = b2x_put_reads(g, reads, calls, 0u, 10u, count, &next);
        b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, sum, 10u, count, &next));
    }
}

// Calls under none, one and two loops, whose blocks weigh the least where they come first.
static void b2x_gen_call_loops(B2xGen* g)
{
    static const uint32_t counts[3] = { 4u, 8u, 13u };
    for (uint32_t which = 0u; which < 3u; which += 1u)
    {
        const uint32_t count = counts[which];
        char name[64];
        snprintf(name, sizeof(name), "over_loops_%u", count);
        b2x_def(g, B2X_FEW, "$a", "i64, i64", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 0\n  %5:i64 = iconst 1\n  %6:i64 = iconst 3\n", BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        uint32_t next = b2x_put_values(g, count, 10u);
        b2x_put(g, "  br bb1\nbb1:\n");
        b2x_put_ints_call(g, 100u, 0u, 10u, 0u);
        b2x_put(g, "  br bb2\nbb2:\n  %%101:i64 = phi2 %%100, %%110\n  %%102:i64 = phi2 %%4, %%111\n");
        b2x_put_ints_call(g, 103u, 101u, 10u, 0u);
        b2x_put(g, "  br bb3\nbb3:\n  %%104:i64 = phi2 %%103, %%107\n  %%105:i64 = phi2 %%4, %%108\n");
        b2x_put_ints_call(g, 106u, 104u, 10u, 0u);
        b2x_put(g, "  %%107:i64 = sub %%106, %%%u\n  %%108:i64 = add %%105, %%5\n  %%109:i1 = icmp ult %%108, %%6\n  cond_br %%109, bb3, bb4\nbb4:\n", 10u + count / 2u);
        b2x_put(g, "  %%110:i64 = xor %%107, %%%u\n  %%111:i64 = add %%102, %%5\n  %%112:i1 = icmp ult %%111, %%6\n  cond_br %%112, bb2, bb5\nbb5:\n", 10u + count / 3u);
        next = 120u;
        b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 110u, 10u, count, &next));
    }
}

// Loop variables that trade their values behind a call: two of them, and three that move on, in both orders. In the twins with homes
// these are parallel moves, and each source needs its slot, whichever move comes first. Five turns are neither none nor a full circle.
static void b2x_gen_call_trades(B2xGen* g)
{
    static const uint8_t from[4][3] = { { 1u, 0u, 2u }, { 0u, 2u, 1u }, { 1u, 2u, 0u }, { 2u, 0u, 1u } };
    for (uint32_t which = 0u; which < 8u; which += 1u)
    {
        const uint32_t count = which < 4u ? 0u : 7u; // more values, which are worth more
        char name[64];
        snprintf(name, sizeof(name), "over_trade_%u_%u", which % 4u, count);
        b2x_def(g, B2X_FEW, "$a", "i64, i64, i64", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 0\n  %5:i64 = iconst 1\n  %6:i64 = iconst 6\n", BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        uint32_t next = b2x_put_values(g, count, 10u);
        b2x_put(g, "  br bb1\nbb1:\n");
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", 100u + k, k, 100u + from[which % 4u][k]);
        }
        b2x_put(g, "  %%103:i64 = phi2 %%4, %%106\n  %%104:i64 = phi2 %%1, %%%u\n", 150u);
        b2x_put_ints_call(g, 105u, 104u, 10u, 0u);
        next = 110u;
        const uint32_t sum = b2x_put_sum(g, b2x_put_sum(g, 105u, 10u, count, &next), 10u, count, &next);
        b2x_put(g, "  %%150:i64 = sub %%%u, %%103\n  %%106:i64 = add %%103, %%5\n  %%107:i1 = icmp ult %%106, %%6\n  cond_br %%107, bb1, bb2\nbb2:\n", sum);
        next = 160u;
        b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 150u, 100u, 3u, &next));
    }
}

// A value that one block makes in front of a call and only a phi behind it takes: as its first or its second operand, or on the edge back
// to the same block. PAD more rows make it a function of more than 64 values, whose rows of live values are of another kind.
static void b2x_gen_call_phis(B2xGen* g)
{
    for (uint32_t which = 0u; which < 6u; which += 1u)
    {
        const uint32_t pad = which < 3u ? 0u : 70u;
        const uint32_t side = which % 3u;
        char name[64];
        snprintf(name, sizeof(name), "over_phi_%u_%u", side, pad);
        b2x_def(g, B2X_FEW, "$a", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 0\n  %5:i64 = iconst 1\n  %6:i64 = iconst 4\n", BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        uint32_t next = b2x_put_values(g, pad, 10u);
        const uint32_t last = pad == 0u ? 0u : next - 1u;
        // The value is read more than once in front of the call, so that a slot costs it more than a load.
        static const char* const value = "  %%%u:i64 = xor %%%u, %%1\n  %%%u:i64 = mul %%%u, %%3\n  %%%u:i64 = sub %%%u, %%%u\n  %%%u:i64 = xor %%%u, %%%u\n";
        if (side == 2u)
        {
            b2x_put(g, "  br bb1\nbb1:\n  %%100:i64 = phi2 %%%u, %%102\n  %%101:i64 = phi2 %%4, %%108\n", last);
            b2x_put(g, value, 102u, 100u, 103u, 102u, 104u, 102u, 103u, 105u, 102u, 104u);
            b2x_put_ints_call(g, 106u, 105u, 10u, 0u);
            b2x_put(g, "  %%107:ptr = symaddr @slot\n  store %%107, %%106 align 8 alias 0\n  %%108:i64 = add %%101, %%5\n  %%109:i1 = icmp ult %%108, %%6\n  cond_br %%109, bb1, bb2\nbb2:\n  ret %%100\n}\n");
        }
        else
        {
            b2x_put(g, "  cond_br %%2, bb1, bb2\n");
            for (uint32_t b = 0u; b < 2u; b += 1u)
            {
                const uint32_t at = 100u + b * 20u;
                b2x_put(g, "bb%u:\n", b + 1u);
                b2x_put(g, value, at, last, at + 1u, at, at + 2u, at, at + 1u, at + 3u, at, at + 2u);
                if (b == side)
                {
                    b2x_put_ints_call(g, at + 4u, at + 3u, 10u, 0u);
                }
                b2x_put(g, "  %%%u:ptr = symaddr @slot\n  store %%%u, %%%u align 8 alias 0\n  br bb3\n", at + 5u, at + 5u, b == side ? at + 4u : at + 3u);
            }
            b2x_put(g, "bb3:\n  %%140:i64 = phi2 %%100, %%120\n  %%141:i64 = sub %%140, %%%u\n  ret %%141\n}\n", last);
        }
    }
}

// What else reads or takes a register around a call: divisions and compare-exchanges, an indirect callee, a variable that takes the call's
// result, parameters of every size, a jump table, and a return.
static void b2x_gen_call_others(B2xGen* g)
{
    b2x_def(g, B2X_FEW, "over_fixed", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 255\n  %5:i64 = and %1, %4\n  %6:i64 = add %5, %3\n  %7:ptr = symaddr @mid\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    uint32_t next = b2x_put_values(g, 7u, 10u);
    b2x_put(g, "  cond_br %%2, bb1, bb2\nbb1:\n");
    b2x_put_ints_call(g, 40u, 0u, 10u, 0u);
    b2x_put(g, "  %%41:i64 = sdiv %%40, %%6\n  %%42:i64 = urem %%10, %%6\n  %%43:i64 = atomic.load.relaxed %%7 align 8 alias 0\n  %%44:i64 = atomic.cas.seq_cst %%7, %%43, %%41 align 8 alias 0\n");
    b2x_put_ints_call(g, 45u, 44u, 10u, 7u);
    b2x_put(g, "  %%46:i64 = xor %%42, %%45\n  br bb2\nbb2:\n  %%47:i64 = phi2 %%0, %%46\n");
    next = 50u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 47u, 10u, 7u, &next));

    b2x_def(g, B2X_FEW, "over_callee", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:ptr = symaddr @h_ints\n  %5:ptr = symaddr @h_other_ints\n  %6:ptr = select %2, %4, %5\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    next = b2x_put_values(g, 9u, 10u);
    b2x_put(g, "  %%30:i1 = icmp slt %%0, %%1\n  cond_br %%30, bb1, bb2\nbb1:\n  %%31:i64 = call.ind %%6(%%10, %%11, %%12, %%13, %%14, %%15, %%16, %%17, %%18)\n"
               "  %%32:i64 = call.ind %%6(%%31, %%11, %%10, %%13, %%12, %%15, %%14, %%17, %%16)\n  br bb2\nbb2:\n  %%33:i64 = phi2 %%0, %%32\n");
    next = 40u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 33u, 10u, 9u, &next));

    // The same callee twice, with a result of 32 bits and without one: behind the first call it is in its slot.
    for (uint32_t result = 0u; result < 2u; result += 1u)
    {
        char name[64];
        snprintf(name, sizeof(name), "over_callee_%s", result == 0u ? "i32" : "void");
        b2x_def(g, B2X_FEW, "$a", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:ptr = symaddr @h_$b\n  %5:ptr = symaddr @h_other_$b\n  %6:ptr = select %2, %4, %5\n  %7:ptr = symaddr @slot\n  %8:i32 = trunc %0\n",
                BUSTER_B2X_ARGS(name, result == 0u ? "turn" : "store"));
        g->used -= 2u; // reopen the body
        next = b2x_put_values(g, 9u, 10u);
        b2x_put(g, "  %%30:i1 = icmp slt %%0, %%1\n  cond_br %%30, bb1, bb2\nbb1:\n");
        b2x_put(g, result == 0u ? "  %%31:i32 = call.ind %%6(%%8)\n  %%32:i32 = call.ind %%6(%%31)\n  %%33:i64 = sext %%32\n"
                                : "  call.ind %%6(%%7, %%8)\n  %%32:i32 = load %%7 align 1 alias 0\n  call.ind %%6(%%7, %%32)\n  %%33:i64 = sext %%32\n");
        b2x_put(g, "  br bb2\nbb2:\n  %%34:i64 = phi2 %%0, %%33\n");
        next = 40u;
        b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 34u, 10u, 9u, &next));
    }

    // Narrow values that nothing else reads go to argument registers from their slots, and to the stack. A constant that lies over a call has no register.
    b2x_def(g, B2X_FEW, "over_narrow", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:i8 = trunc %0\n  %5:i16 = trunc %1\n  %6:i32 = trunc %1\n  %7:i1 = icmp slt %0, %1\n  %8:ptr = symaddr @slot\n  %9:i8 = iconst 90\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    next = b2x_put_values(g, 9u, 10u);
    b2x_put(g, "  cond_br %%2, bb1, bb2\nbb1:\n");
    b2x_put_ints_call(g, 30u, 0u, 10u, 0u);
    b2x_put(g, "  %%29:i16 = trunc %%30\n  %%31:i16 = call @h_stack(%%30, %%0, %%1, %%30, %%0, %%1, %%4, %%29, %%6, %%7, %%30)\n  %%32:f64 = sitofp %%30\n  %%33:f32 = sitofp %%30\n  %%34:f64 = call @h_mixed(%%9, %%33, %%5, %%8, %%32, %%7, %%6)\n"
               "  store %%8, %%34 align 8 alias 0\n  %%35:i64 = sext %%31\n  %%36:i8 = trunc %%35\n  %%37:i16 = call @h_stack(%%35, %%0, %%1, %%35, %%0, %%1, %%36, %%31, %%6, %%7, %%35)\n  %%38:i64 = sext %%37\n"
               "  br bb2\nbb2:\n  %%39:i64 = phi2 %%0, %%38\n");
    next = 50u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, b2x_put_sum(g, 39u, 10u, 9u, &next), 10u, 9u, &next));

    b2x_def(g, B2X_FEW, "over_result", "i64, i64", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 0\n  %5:i64 = iconst 1\n  %6:i64 = iconst 4\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    next = b2x_put_values(g, 8u, 10u);
    b2x_put(g, "  br bb1\nbb1:\n  %%40:i64 = phi2 %%0, %%45\n  %%41:i64 = phi2 %%4, %%43\n");
    b2x_put_ints_call(g, 42u, 40u, 10u, 8u);
    b2x_put(g, "  %%43:i64 = add %%41, %%5\n  %%44:i1 = icmp ult %%43, %%6\n");
    b2x_put_ints_call(g, 45u, 40u, 10u, 0u);
    b2x_put(g, "  cond_br %%44, bb1, bb2\nbb2:\n");
    next = 50u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, b2x_put_sum(g, 45u, 42u, 1u, &next), 10u, 8u, &next));

    b2x_def(g, B2X_FEW, "over_params", "i64, i8, i16, i32, i1, i64, i32, i64, i16", "i64", "  cond_br %4, bb1, bb2\nbb1:\n  %10:i64 = call @h_ints(%0, %5, %7, %0, %5, %7, %0, %5, %7)\n  br bb2\nbb2:\n"
            "  %11:i64 = phi2 %5, %10\n  %12:i64 = sext %1\n  %13:i64 = zext %2\n  %14:i64 = sext %3\n  %15:i64 = zext %4\n  %16:i64 = sext %6\n  %17:i64 = sext %8\n  %18:i64 = sub %11, %12\n  %19:i64 = mul %18, %13\n"
            "  %20:i64 = sub %19, %14\n  %21:i64 = xor %20, %0\n  %22:i64 = mul %21, %5\n  %23:i64 = sub %22, %15\n  %24:i64 = xor %23, %16\n  %25:i64 = sub %24, %17\n  %26:i64 = xor %25, %7\n  ret %26\n", BUSTER_B2X_ARGS(""));

    // A table's two scratch registers must not be the values', which are back in theirs.
    b2x_def(g, B2X_FEW, "over_table", "i64, i64", "i64", "  %3:i64 = iconst 31\n  %4:i64 = iconst 63\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    next = b2x_put_values(g, 8u, 10u);
    b2x_put(g, "  %%30:i1 = icmp slt %%0, %%1\n  cond_br %%30, bb1, bb2\nbb1:\n");
    b2x_put_ints_call(g, 31u, 0u, 10u, 8u);
    b2x_put(g, "  %%32:i64 = and %%31, %%4\n  br_table %%32, default bb4 [");
    for (uint32_t k = 0u; k < 60u; k += 1u)
    {
        b2x_put(g, "%s%u => bb%u", k == 0u ? "" : ", ", k, 2u + k * 7u % 3u);
    }
    b2x_put(g, "]\nbb2:\n  br bb5\nbb3:\n  %%33:i64 = sub %%31, %%10\n  br bb5\nbb4:\n  %%34:i64 = xor %%31, %%11\n  br bb5\nbb5:\n  %%35:i64 = phi %%0, %%33, %%34\n");
    next = 40u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 35u, 10u, 8u, &next));

    // Each is returned right behind a call, from wherever it is then.
    b2x_def(g, B2X_FEW, "over_return", "i64, i64, i1", "i64", "  %3:i64 = iconst 31\n  %4:ptr = symaddr @slot\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    next = b2x_put_values(g, 7u, 10u);
    b2x_put(g, "  cond_br %%2, bb1, bb2\nbb1:\n");
    b2x_put_ints_call(g, 30u, 0u, 10u, 0u);
    b2x_put(g, "  store %%4, %%30 align 8 alias 0\n  ret %%13\nbb2:\n");
    next = 40u;
    b2x_put(g, "  ret %%%u\n}\n", b2x_put_sum(g, 1u, 10u, 7u, &next));
}

// The rows of a block that calls: some, a call, some more, and maybe the same again.
static void b2x_random_calls(B2xGen* g, B2xPool* words, B2xPool* halves, B2xPool* reals, B2xPool* shorts, uint32_t* next)
{
    for (uint32_t turn = 1u + b2x_pick(g, 3u); turn != 0u; turn -= 1u)
    {
        for (uint32_t k = b2x_pick(g, 4u); k != 0u; k -= 1u)
        {
            b2x_random_row(g, words, halves, reals, shorts, next);
        }
        b2x_put(g, "  %%%u:i64 = call @h_ints(", *next);
        for (uint32_t k = 0u; k < 9u; k += 1u)
        {
            b2x_put(g, "%s%%%u", k == 0u ? "" : ", ", b2x_any(g, words));
        }
        b2x_put(g, ")\n");
        b2x_keep(words, *next);
        *next += 1u;
        for (uint32_t k = b2x_pick(g, 4u); k != 0u; k -= 1u)
        {
            b2x_random_row(g, words, halves, reals, shorts, next);
        }
    }
}

// Random functions with calls on some of their paths: straight ones, in one arm of a branch or both, and in an arm inside a loop whose
// variables trade places. What an arm made in front of a call often lives on only through a phi.
static void b2x_gen_over_random(B2xGen* g, uint32_t n)
{
    char name[32];
    snprintf(name, sizeof(name), "over_random_%u", n);
    g->seed = (n + 1u) * UINT64_C(0xC2B2AE3D27D4EB4F);
    b2x_def(g, B2X_RANDOM, "$a", "i64, i64, i32, f64, f64", "i64", "", BUSTER_B2X_ARGS(name));
    g->used -= 2u; // reopen the body
    B2xPool words = { .ids = { 0u, 1u }, .count = 2u };
    B2xPool halves = { .ids = { 2u }, .count = 1u };
    B2xPool reals = { .ids = { 3u, 4u }, .count = 2u };
    B2xPool shorts = { .ids = { 5u }, .count = 1u };
    uint32_t next = 10u;
    uint32_t block = 0u;
    b2x_put(g, "  %%5:i16 = trunc %%0\n");
    for (uint32_t k = 2u + b2x_pick(g, 12u); k != 0u; k -= 1u)
    {
        b2x_random_row(g, &words, &halves, &reals, &shorts, &next);
    }
    for (uint32_t part = 1u + b2x_pick(g, 3u); part != 0u; part -= 1u)
    {
        const uint32_t kind = b2x_pick(g, 5u);
        if (kind == 0u)
        {
            b2x_random_calls(g, &words, &halves, &reals, &shorts, &next);
        }
        else if (kind < 3u)
        {
            // Both arms start with what the branch had. One of them calls, or both do.
            const uint32_t calls = 1u + b2x_pick(g, 3u);
            const uint32_t cond = next;
            next += 1u;
            b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  cond_br %%%u, bb%u, bb%u\n", cond, b2x_icmps[b2x_pick(g, WF_IR_ICMP_COUNT)], b2x_any(g, &words), b2x_any(g, &words), cond, block + 1u, block + 2u);
            const uint32_t joined = 1u + b2x_pick(g, 3u);
            uint32_t taken[2][3];
            for (uint32_t arm = 0u; arm < 2u; arm += 1u)
            {
                B2xPool w = words;
                B2xPool h = halves;
                B2xPool r = reals;
                B2xPool s = shorts;
                b2x_put(g, "bb%u:\n", block + 1u + arm);
                if ((calls >> arm & 1u) != 0u)
                {
                    b2x_random_calls(g, &w, &h, &r, &s, &next);
                }
                for (uint32_t k = b2x_pick(g, 4u); k != 0u; k -= 1u)
                {
                    b2x_random_row(g, &w, &h, &r, &s, &next);
                }
                for (uint32_t k = 0u; k < joined; k += 1u)
                {
                    // Mostly one of the arm's own.
                    const uint32_t own = w.count - words.count;
                    taken[arm][k] = own != 0u && b2x_pick(g, 4u) != 0u ? w.ids[words.count + b2x_pick(g, own)] : b2x_any(g, &w);
                }
                b2x_put(g, "  br bb%u\n", block + 3u);
            }
            block += 3u;
            b2x_put(g, "bb%u:\n", block);
            for (uint32_t k = 0u; k < joined; k += 1u)
            {
                b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", next, taken[0][k], taken[1][k]);
                b2x_keep(&words, next);
                next += 1u;
            }
        }
        else
        {
            // A loop with a branch around an arm that calls. Its variables take new values, or each other's.
            const uint32_t carried = 1u + b2x_pick(g, 6u);
            const uint32_t zero = next;
            const uint32_t phi = next + 1u;
            const uint32_t fresh = phi + carried + 1u; // the variables' new values, and the counter's
            next = fresh + carried + 1u;
            const uint32_t own = b2x_pick(g, carried + 1u); // how many take new values
            b2x_put(g, "  %%%u:i64 = iconst 0\n  br bb%u\nbb%u:\n", zero, block + 1u, block + 1u);
            for (uint32_t k = 0u; k < carried; k += 1u)
            {
                const uint32_t other = own + (k - own + 1u) % (carried - own == 0u ? 1u : carried - own);
                b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", phi + k, b2x_any(g, &words), k < own ? fresh + k : phi + other);
            }
            b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", phi + carried, zero, fresh + carried);
            for (uint32_t k = 0u; k <= carried; k += 1u)
            {
                b2x_keep(&words, phi + k);
            }
            for (uint32_t k = b2x_pick(g, 4u); k != 0u; k -= 1u)
            {
                b2x_random_row(g, &words, &halves, &reals, &shorts, &next);
            }
            B2xPool w = words;
            B2xPool h = halves;
            B2xPool r = reals;
            B2xPool s = shorts;
            const uint32_t cond = next;
            next += 1u;
            b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  cond_br %%%u, bb%u, bb%u\nbb%u:\n", cond, b2x_icmps[b2x_pick(g, WF_IR_ICMP_COUNT)], b2x_any(g, &words), b2x_any(g, &words), cond, block + 2u, block + 3u,
                    block + 2u);
            b2x_random_calls(g, &w, &h, &r, &s, &next);
            b2x_put(g, "  br bb%u\nbb%u:\n  %%%u:i64 = phi2 %%%u, %%%u\n", block + 3u, block + 3u, next, b2x_any(g, &words), b2x_any(g, &w));
            b2x_keep(&words, next);
            next += 1u;
            if (b2x_pick(g, 3u) == 0u)
            {
                b2x_random_calls(g, &words, &halves, &reals, &shorts, &next);
            }
            for (uint32_t k = 0u; k < own; k += 1u)
            {
                b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", fresh + k, k % 2u == 0u ? "sub" : "xor", b2x_any(g, &words), phi + k);
            }
            b2x_put(g, "  %%%u:i64 = iconst 1\n  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = iconst %u\n  %%%u:i1 = icmp ult %%%u, %%%u\n  cond_br %%%u, bb%u, bb%u\nbb%u:\n", next, fresh + carried, phi + carried, next,
                    next + 1u, 2u + b2x_pick(g, 3u), next + 2u, fresh + carried, next + 1u, next + 2u, block + 1u, block + 4u, block + 4u);
            next += 3u;
            block += 4u;
        }
    }
    uint32_t sum = words.ids[0];
    for (uint32_t k = 0u; k < words.count; k += 1u + words.count / 24u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%%u\n  %%%u:i64 = add %%%u, %%%u\n", next, sum, words.ids[0], next + 1u, next, words.ids[k]);
        sum = next + 1u;
        next += 2u;
    }
    for (uint32_t k = 0u; k < shorts.count + halves.count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = %s %%%u\n  %%%u:i64 = sub %%%u, %%%u\n", next, k % 2u == 0u ? "zext" : "sext", k < shorts.count ? shorts.ids[k] : halves.ids[k - shorts.count], next + 1u, sum, next);
        sum = next + 1u;
        next += 2u;
    }
    for (uint32_t k = 0u; k < reals.count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = bitcast %%%u\n  %%%u:i64 = add %%%u, %%%u\n", next, reals.ids[k], next + 1u, sum, next);
        sum = next + 1u;
        next += 2u;
    }
    b2x_put(g, "  ret %%%u\n}\n", sum);
}

#define BUSTER_B2X_OVER_RANDOM 200u

static void b2x_gen_over_calls(B2xGen* g)
{
    const uint64_t seed = g->seed;
    b2x_put(g, "fn @h_other_ints(i64, i64, i64, i64, i64, i64, i64, i64, i64) -> i64 [auto] {\nbb0:\n");
    for (uint32_t k = 0u; k < 9u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = param %u\n", k, k);
    }
    for (uint32_t k = 0u; k < 9u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 10u + k, k % 2u == 0u ? "sub" : "mul", k == 0u ? 8u : 9u + k, k);
    }
    b2x_put(g, "  ret %%18\n}\n");
    b2x_put(g, "fn @h_turn(i32) -> i32 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:i32 = mul %%0, %%0\n  %%2:i32 = sub %%1, %%0\n  ret %%2\n}\n"
               "fn @h_other_turn(i32) -> i32 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:i32 = not %%0\n  ret %%1\n}\n"
               "fn @h_other_store(ptr, i32) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i32 = param 1\n  %%2:i32 = neg %%1\n  store %%0, %%2 align 1 alias 0\n  ret\n}\n");
    b2x_gen_call_arms(g);
    b2x_gen_call_blocks(g);
    b2x_gen_call_loops(g);
    b2x_gen_call_trades(g);
    b2x_gen_call_phis(g);
    b2x_gen_call_others(g);
    for (uint32_t n = 0u; n < BUSTER_B2X_OVER_RANDOM; n += 1u)
    {
        b2x_gen_over_random(g, n);
    }
    g->seed = seed;
}
