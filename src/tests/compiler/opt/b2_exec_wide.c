// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values of 32 and 64 bytes for wf_opt_b2_test --exec (#6125), on which there is no arithmetic yet: loads and stores through every
// form of address, selects, loops that move up to 40 of them, calls with up to 12 beside other arguments, and what an alloca, a
// switch and a computed goto do to them. Each is there with 32 bytes for x86-64-v3, which has 16 vector registers, and for
// x86-64-v4, which has 32, with 64 bytes, and most with both in turn.
//
// b2x_add_beside gives the other generated functions twins, X_beside, in which up to 36 such values live from the first row to the
// returns, and some change places in the loops: whatever a function does with its own values must leave all of their bytes alone.
//
// The accesses to thread-local objects are here as well.
// tests/compiler/opt/b2_exec_cases.c includes this file.
#pragma once

typedef struct B2xWide B2xWide;
struct B2xWide
{
    const char* name;   // in the functions' names
    const char* tys[2]; // of the values with an even and an odd number
    const char* isa;
};

enum
{
    B2X_WIDE_MIXED = 3,
    B2X_WIDES = 4,
};

static const B2xWide b2x_wides[B2X_WIDES] = {
    { "v256", { "v256", "v256" }, ", x86-64-v3" },
    { "v256x", { "v256", "v256" }, ", x86-64-v4" },
    { "v512", { "v512", "v512" }, ", x86-64-v4" },
    [B2X_WIDE_MIXED] = { "mixed", { "v256", "v512" }, ", x86-64-v4" },
};

#define BUSTER_B2X_WIDE_SLOTS 56u // of 64 bytes in @wide_in and @wide_out
#define BUSTER_B2X_WIDE_VALUES 40u

// The next N numbers of rows that only the generator's helpers use.
static uint32_t b2x_temps(B2xGen* g, uint32_t n)
{
    const uint32_t first = g->temp;
    g->temp += n;
    return first;
}

// Rows that load value ID, a TY, from SLOT of @wide_in.
static void b2x_wide_load(B2xGen* g, const char* ty, uint32_t id, uint32_t slot)
{
    const uint32_t t = b2x_temps(g, 3u);
    b2x_put(g, "  %%%u:ptr = symaddr @wide_in\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n  %%%u:%s = load %%%u align 1 alias 0\n", t, t + 1u, 64u * slot, t + 2u, t, t + 1u, id, ty, t + 2u);
}

// Rows that store value ID to SLOT of @wide_out.
static void b2x_wide_store(B2xGen* g, uint32_t id, uint32_t slot)
{
    const uint32_t t = b2x_temps(g, 3u);
    b2x_put(g, "  %%%u:ptr = symaddr @wide_out\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n  store %%%u, %%%u align 1 alias 0\n", t, t + 1u, 64u * slot, t + 2u, t, t + 1u, t + 2u, id);
}

// How values change places. Values of two types only do with their own.
enum B2xPlaces
{
    B2X_PLACES_ROTATE,
    B2X_PLACES_EXCHANGE,
    B2X_PLACES_REVERSE,
    B2X_PLACES_SHIFT, // like the first, but a new value comes in at the end
    B2X_PLACES_COUNT,
};

// The place, of N, whose value goes to place K. A shift's new value is number N.
static uint32_t b2x_wide_from(const B2xWide* w, enum B2xPlaces how, uint32_t k, uint32_t n)
{
    const uint32_t step = w->tys[0] == w->tys[1] ? 1u : 2u;
    const uint32_t group = k / step;
    const uint32_t groups = n / step;
    const uint32_t up = k + step < n ? k + step : how == B2X_PLACES_SHIFT && k + 1u == n ? n : k % step;
    const uint32_t other = (group ^ 1u) * step + k % step;
    const uint32_t back = group < groups ? (groups - 1u - group) * step + k % step : k;
    return how == B2X_PLACES_EXCHANGE ? (other < n ? other : k) : how == B2X_PLACES_REVERSE ? back : up;
}

// Opens the entry block of a function that b2x_def would close.
static void b2x_wide_open(B2xGen* g, enum B2xInputs inputs, const char* name, const char* params, const char* ret)
{
    b2x_def(g, inputs, "$a", "$b", "$c", "", BUSTER_B2X_ARGS(name, params, ret));
    g->used -= 2u;
}

static void b2x_gen_wide_memory(B2xGen* g)
{
    static const char longer_frame[] = "  %82:ptr = alloca size 8 align 8\n  %83:ptr = alloca size 128 align 16\n  %80:ptr = symaddr @buf\n  %81:i64 = iconst 128\n  memcpy %83, %80, %81\n"
                                       "  %84:i64 = iconst 8\n  memcpy %82, %80, %84\n  %85:i64 = iconst 24\n  %90:ptr = ptradd %83, %85\n";
    for (uint32_t w = 0u; w < B2X_WIDE_MIXED; w += 1u)
    {
        const B2xWide* const t = &b2x_wides[w];
        g->isa = t->isa;
        for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
        {
            const B2xAddress* const ad = &b2x_addresses[a];
            const char* const* const args = BUSTER_B2X_ARGS(t->name, t->tys[0], ad->name, strcmp(ad->name, "frame_disp") == 0 ? longer_frame : ad->rows);
            b2x_def(g, B2X_INDEX, "load_$a_$c", "ptr, i64", "$b", "$d  %3:$b = load %90 align 1 alias 0\n  ret %3\n", args);
            b2x_def(g, B2X_INDEX, "store_$a_$c", "ptr, i64, $b", "void", "$d  store %90, %2 align 1 alias 0\n  ret\n", args);
            b2x_def(g, B2X_INDEX, "copy_$a_$c", "ptr, i64", "void", "$d  %3:$b = load %90 align 1 alias 0\n  %4:ptr = symaddr @wide_out\n  store %4, %3 align 64 alias 0\n  ret\n", args);
            b2x_def(g, B2X_INDEX, "volatile_$a_$c", "ptr, i64, $b", "$b", "$d  %3:$b = load.volatile %90 align 1 alias 0\n  store.volatile %90, %2 align 1 alias 0\n  ret %3\n", args);
        }
        const char* const* const args = BUSTER_B2X_ARGS(t->name, t->tys[0]);
        b2x_def(g, B2X_ANY, "bitcast_$a", "$b", "$b", "  %1:$b = bitcast %0\n  ret %1\n", args);
        // A value that only one of two ways has. The other one may well leave the right bytes in its register.
        b2x_def(g, B2X_LOOP, "undef_$a", "i1, $b", "void",
                "  %2:$b = undef\n  cond_br %0, bb1, bb2\nbb1:\n  br bb2\nbb2:\n  %3:$b = phi2 %2, %1\n  cond_br %0, bb3, bb4\nbb3:\n  %4:ptr = symaddr @wide_out\n  store %4, %3 align 1 alias 0\n  ret\nbb4:\n  ret\n", args);
    }
    g->isa = NULL;
}

static void b2x_gen_wide_selects(B2xGen* g)
{
    for (uint32_t w = 0u; w < B2X_WIDE_MIXED; w += 1u)
    {
        const B2xWide* const t = &b2x_wides[w];
        g->isa = t->isa;
        for (uint32_t p = 0u; p < WF_IR_ICMP_COUNT; p += 1u)
        {
            b2x_def(g, B2X_FEW, "select_$a_$c", "i32, i32, $b, $b", "$b", "  %4:i1 = icmp $c %0, %1\n  %5:$b = select %4, %2, %3\n  ret %5\n", BUSTER_B2X_ARGS(t->name, t->tys[0], b2x_icmps[p]));
        }
        for (uint32_t p = 0u; p < WF_IR_FCMP_COUNT; p += 1u)
        {
            b2x_def(g, B2X_ANY, "select_$a_f$c", "f64, f64, $b, $b", "$b", "  %4:i1 = fcmp $c %0, %1\n  %5:$b = select %4, %2, %3\n  ret %5\n", BUSTER_B2X_ARGS(t->name, t->tys[0], b2x_fcmps[p]));
        }
        const char* const* const args = BUSTER_B2X_ARGS(t->name, t->tys[0]);
        b2x_def(g, B2X_ANY, "select_$a_bool", "i1, $b, $b", "$b", "  %3:$b = select %0, %1, %2\n  ret %3\n", args);
        b2x_def(g, B2X_LOOP, "select_$a_same", "i1, $b", "$b", "  %3:$b = select %0, %1, %1\n  ret %3\n", args);
        b2x_def(g, B2X_ANY, "select_$a_live", "i1, $b, $b", "$b",
                "  %3:$b = select %0, %1, %2\n  %4:ptr = symaddr @wide_out\n  %5:i64 = iconst 64\n  %6:ptr = ptradd %4, %5\n  store %4, %1 align 1 alias 0\n  store %6, %2 align 1 alias 0\n  ret %3\n", args);
    }
    // With twice as many values as registers, so that some come from their slots.
    for (uint32_t w = 0u; w < B2X_WIDES; w += 1u)
    {
        const B2xWide* const t = &b2x_wides[w];
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "select_%s_crowded", t->name);
        b2x_wide_open(g, B2X_FEW, name, "i64", "void");
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], 100u + k, k);
        }
        b2x_put(g, "  %%1:i64 = iconst 0\n");
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES / 2u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = and %%0, %%%u\n  %%%u:i1 = icmp ne %%%u, %%1\n  %%%u:%s = select %%%u, %%%u, %%%u\n", 200u + k, 1u << k, 300u + k, 200u + k, 400u + k, 300u + k, 500u + k,
                    t->tys[k % 2u], 400u + k, 100u + k, 100u + k + BUSTER_B2X_WIDE_VALUES / 2u);
        }
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES / 2u; k += 1u)
        {
            b2x_wide_store(g, 500u + k, k);
            b2x_wide_store(g, 100u + k, k + BUSTER_B2X_WIDE_VALUES / 2u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Loops of one block whose values change places on the back edge, alone and among twenty scalars.
static void b2x_gen_wide_loops(B2xGen* g)
{
    static const char* const ways[B2X_PLACES_COUNT] = { "rotate", "exchange", "reverse", "shift" };
    static const char* const crowds[B2X_CROWDS] = { "alone", "ints", "reals" };
    enum
    {
        INIT = 3000,
        PHI = 3100,
        NEW = 3200, // and the rows that load it
    };
    for (uint32_t w = 0u; w < B2X_WIDES; w += 1u)
    {
        const B2xWide* const t = &b2x_wides[w];
        g->isa = t->isa;
        for (uint32_t n = 1u; n <= BUSTER_B2X_WIDE_VALUES; n += 1u)
        {
            // All ways and crowds for a few values, and one of each for more.
            const uint32_t kinds = n <= 4u ? (uint32_t)B2X_PLACES_COUNT * (uint32_t)B2X_CROWDS : 1u;
            for (uint32_t v = 0u; v < kinds; v += 1u)
            {
                const enum B2xPlaces how = (enum B2xPlaces)(n <= 4u ? v % B2X_PLACES_COUNT : (n + w) % B2X_PLACES_COUNT);
                const enum B2xCrowd crowd = (enum B2xCrowd)(n <= 4u ? v / B2X_PLACES_COUNT : (n / 4u + w) % B2X_CROWDS);
                char name[48];
                snprintf(name, sizeof(name), "%s_%s_%u_%s", ways[how], t->name, n, crowds[crowd]);
                b2x_loop_open(g, name, "i64, i64, i64", "", crowd);
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    b2x_wide_load(g, t->tys[k % 2u], INIT + k, k);
                }
                b2x_loop_phis(g, crowd);
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    const uint32_t from = b2x_wide_from(t, how, k, n);
                    b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + k, t->tys[k % 2u], INIT + k, from == n ? (uint32_t)NEW : PHI + from);
                }
                // The turn's first value and, for a shift, the next one to come in.
                b2x_put(g, "  %%%u:i64 = iconst 6\n  %%%u:i64 = shl %%63, %%%u\n  %%%u:i64 = iconst %u\n  %%%u:i64 = add %%%u, %%%u\n  %%%u:ptr = symaddr @wide_out\n  %%%u:ptr = ptradd %%%u, %%%u\n  store %%%u, %%%u align 1 alias 0\n",
                        NEW + 1u, NEW + 2u, NEW + 1u, NEW + 3u, 64u * BUSTER_B2X_WIDE_VALUES, NEW + 4u, NEW + 2u, NEW + 3u, NEW + 5u, NEW + 6u, NEW + 5u, NEW + 4u, NEW + 6u, (uint32_t)PHI);
                if (how == B2X_PLACES_SHIFT)
                {
                    b2x_put(g, "  %%%u:ptr = symaddr @wide_in\n  %%%u:ptr = ptradd %%%u, %%%u\n  %%%u:%s = load %%%u align 1 alias 0\n", NEW + 7u, NEW + 8u, NEW + 7u, NEW + 4u, (uint32_t)NEW, t->tys[(n - 1u) % 2u], NEW + 8u);
                }
                b2x_loop_step(g, crowd);
                b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
                for (uint32_t k = 0u; k < n; k += 1u)
                {
                    b2x_wide_store(g, PHI + k, k);
                }
                b2x_loop_close(g, 0u, 1u, crowd);
            }
        }
    }
    g->isa = NULL;
}

// Loops that rotate more wide values and more doubles than there are registers for either, so that the back edge borrows one of xmm16
// to xmm31 for the first and one of xmm0 to xmm15 for the others.
static void b2x_gen_wide_banks(B2xGen* g)
{
    enum
    {
        INIT = 3000,
        PHI = 3100,
        WORD = 3300,
        REAL = 3400,
        REAL_PHI = 3500,
    };
    for (uint32_t i = 0u; i < 24u; i += 1u)
    {
        const B2xWide* const t = &b2x_wides[1u + i % 3u];
        const uint32_t n = 33u + i / 3u;
        const uint32_t reals = 17u + i / 2u;
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "banks_%s_%u_%u", t->name, n, reals);
        b2x_loop_open(g, name, "i64, i64, i64", "", B2X_CROWD_NONE);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], INIT + k, k);
        }
        for (uint32_t k = 0u; k < reals; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = add %%%u, %%1\n  %%%u:f64 = sitofp %%%u\n", WORD + k, k == 0u ? 0u : WORD + k - 1u, REAL + k, WORD + k);
        }
        b2x_loop_phis(g, B2X_CROWD_NONE);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + k, t->tys[k % 2u], INIT + k, PHI + b2x_wide_from(t, B2X_PLACES_ROTATE, k, n));
        }
        for (uint32_t k = 0u; k < reals; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = phi2 %%%u, %%%u\n", REAL_PHI + k, REAL + k, REAL_PHI + (k + 1u) % reals);
        }
        b2x_loop_step(g, B2X_CROWD_NONE);
        b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, PHI + k, k);
        }
        for (uint32_t k = 0u; k < reals; k += 1u)
        {
            const uint32_t at = b2x_temps(g, 3u);
            b2x_put(g, "  %%%u:ptr = symaddr @big\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n  store %%%u, %%%u align 8 alias 0\n", at, at + 1u, 8u * k, at + 2u, at, at + 1u, at + 2u, REAL_PHI + k);
        }
        b2x_loop_close(g, 0u, 1u, B2X_CROWD_NONE);
    }
    g->isa = NULL;
}

// The other arguments of the functions with wide ones: number K's type.
static const char* const b2x_wide_others[4] = { "i64", "f64", "i32", "f64" };

// Calls with 0 to 12 wide arguments, between which are others, for a wide result, an i64 or none, directly and through a pointer.
// Some arguments are in memory, for which there is no register left, and four more values live across the call.
static void b2x_gen_wide_calls(B2xGen* g)
{
    static const char* const results[3] = { "wide", "i64", "void" };
    enum
    {
        VALUES = 100,
        OTHERS = 200,
        MIX = 300,
    };
    b2x_put(g, "fn @h_touch(i64) -> void [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:ptr = symaddr @slot\n  store %%1, %%0 align 8 alias 0\n  ret\n}\n");
    for (uint32_t i = 0u; i < (uint32_t)B2X_WIDES * 13u * 3u; i += 1u)
    {
        const B2xWide* const t = &b2x_wides[i / 39u];
        const uint32_t n = i / 3u % 13u;
        const uint32_t kind = i % 3u;
        const char* const ret = kind == 0u ? t->tys[0] : results[kind];
        const uint32_t others = n == 0u ? 2u : n - n / 3u;
        // Behind each wide argument but every third is one of the others, and an i64 comes first.
        b2x_put(g, "fn @h_%s_%u_%s(i64", t->name, n, results[kind]);
        for (uint32_t k = 0u, o = 0u; k < n || o < others; k += 1u)
        {
            if (k < n)
            {
                b2x_put(g, ", %s", t->tys[k % 2u]);
            }
            if (k % 3u != 2u && o < others)
            {
                b2x_put(g, ", %s", b2x_wide_others[o % 4u]);
                o += 1u;
            }
        }
        b2x_put(g, ") -> %s [auto%s] {\nbb0:\n  %%0:i64 = param 0\n", ret, t->isa);
        uint32_t at = 1u;
        for (uint32_t k = 0u, o = 0u; k < n || o < others; k += 1u)
        {
            if (k < n)
            {
                b2x_put(g, "  %%%u:%s = param %u\n", VALUES + k, t->tys[k % 2u], at);
                at += 1u;
            }
            if (k % 3u != 2u && o < others)
            {
                b2x_put(g, "  %%%u:%s = param %u\n", OTHERS + o, b2x_wide_others[o % 4u], at);
                at += 1u;
                o += 1u;
            }
        }
        g->temp = BUSTER_B2X_TEMPS;
        b2x_put(g, "  %%1:i64 = iconst 31\n  %%2:i64 = iconst 0\n");
        for (uint32_t o = 0u; o < others; o += 1u)
        {
            const uint32_t row = MIX + 4u * o;
            const bool real = o % 2u != 0u;
            if (o % 4u != 0u)
            {
                b2x_put(g, "  %%%u:i64 = %s %%%u\n", row, real ? "bitcast" : "sext", OTHERS + o);
            }
            b2x_put(g, "  %%%u:i64 = mul %%%u, %%1\n  %%%u:i64 = add %%%u, %%%u\n", row + 1u, o == 0u ? 0u : row - 2u, row + 2u, row + 1u, o % 4u == 0u ? OTHERS + o : row);
        }
        const uint32_t sum = MIX + 4u * others - 2u;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, VALUES + k, k);
        }
        b2x_put(g, "  %%3:ptr = symaddr @slot\n  store %%3, %%%u align 8 alias 0\n", sum);
        if (kind == 0u && n == 0u)
        {
            b2x_wide_load(g, ret, 4u, 45u);
            b2x_put(g, "  ret %%4\n}\n");
        }
        else if (kind == 0u)
        {
            b2x_put(g, "  %%4:i1 = icmp slt %%0, %%2\n  %%5:%s = select %%4, %%%u, %%%u\n  ret %%5\n}\n", ret, (uint32_t)VALUES, VALUES + ((n - 1u) & ~1u));
        }
        else
        {
            b2x_put(g, kind == 1u ? "  ret %%%u\n}\n" : "  ret\n}\n", sum);
        }
        // The caller. Neighbours change places, and the last argument is also an earlier one.
        char name[48];
        snprintf(name, sizeof(name), "call_%s_%u_%s", t->name, n, results[kind]);
        g->isa = t->isa;
        b2x_wide_open(g, B2X_FEW, name, "i64, i64, f64", "i64");
        for (uint32_t k = 0u; k < n + 4u; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], VALUES + k, k);
        }
        b2x_put(g, "  %%3:i32 = trunc %%1\n  %%4:f64 = sitofp %%0\n");
        const bool indirect = (n + kind) % 2u != 0u;
        char callee[48];
        snprintf(callee, sizeof(callee), "@h_%s_%u_%s", t->name, n, results[kind]);
        if (indirect)
        {
            b2x_put(g, "  %%5:ptr = symaddr %s\n", callee);
        }
        if (kind != 2u)
        {
            b2x_put(g, "  %%6:%s =", ret);
        }
        b2x_put(g, "%scall%s %s(%%0", kind == 2u ? "  " : " ", indirect ? ".ind" : "", indirect ? "%5" : callee);
        for (uint32_t k = 0u, o = 0u; k < n || o < others; k += 1u)
        {
            static const uint32_t passed[4] = { 1u, 2u, 3u, 4u };
            const uint32_t from = k + 1u == n && n >= 3u ? k - 2u : b2x_wide_from(t, B2X_PLACES_EXCHANGE, k, n);
            if (k < n)
            {
                b2x_put(g, ", %%%u", VALUES + from);
            }
            if (k % 3u != 2u && o < others)
            {
                b2x_put(g, ", %%%u", passed[o % 4u]);
                o += 1u;
            }
        }
        b2x_put(g, ")\n");
        if (kind == 0u)
        {
            b2x_wide_store(g, 6u, 20u);
        }
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            b2x_wide_store(g, VALUES + n + k, 21u + k);
        }
        if (n != 0u)
        {
            b2x_wide_store(g, (uint32_t)VALUES, 25u);
        }
        b2x_put(g, "  %%7:ptr = symaddr @slot\n  %%8:i64 = load %%7 align 8 alias 0\n  %%9:i64 = sub %%8, %%0\n");
        b2x_put(g, kind == 1u ? "  %%10:i64 = xor %%9, %%6\n  ret %%10\n}\n" : "  ret %%9\n}\n");
        g->isa = NULL;
    }
    // One to ten wide parameters: passed on in each other's places, and live across a call.
    for (uint32_t i = 0u; i < (uint32_t)B2X_WIDES * 10u; i += 1u)
    {
        const B2xWide* const t = &b2x_wides[i / 10u];
        const uint32_t n = 1u + i % 10u;
        char name[48];
        char params[96];
        size_t used = 0u;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            used += (size_t)snprintf(params + used, sizeof(params) - used, "%s%s", k == 0u ? "" : ", ", t->tys[k % 2u]);
        }
        b2x_put(g, "fn @h_take_%s_%u(%s) -> %s [auto%s] {\nbb0:\n", t->name, n, params, t->tys[0], t->isa);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = param %u\n", k, t->tys[k % 2u], k);
        }
        g->temp = BUSTER_B2X_TEMPS;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, k, k);
        }
        b2x_put(g, "  ret %%%u\n}\n", (n - 1u) & ~1u);
        g->isa = t->isa;
        if (n == 1u)
        {
            // A result that nothing uses has left its upper half in xmm0 all the same. No mistake in its moves would show.
            snprintf(name, sizeof(name), "unused_%s", t->name);
            b2x_wide_open(g, B2X_LOOP, name, "i64, f64", "i64");
            b2x_put(g, "  %%50:%s = call @h_%s_0_wide(%%0, %%0, %%1)\n  ret %%0\n}\n", t->tys[0], t->name);
        }
        for (uint32_t how = 0u; how < (uint32_t)B2X_PLACES_SHIFT; how += 1u)
        {
            snprintf(name, sizeof(name), "pass_%s_%u_%u", t->name, n, how);
            b2x_wide_open(g, B2X_FEW, name, params, t->tys[0]);
            b2x_put(g, "  %%50:%s = call @h_take_%s_%u(", t->tys[0], t->name, n);
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                b2x_put(g, "%s%%%u", k == 0u ? "" : ", ", b2x_wide_from(t, (enum B2xPlaces)how, k, n));
            }
            b2x_put(g, ")\n  ret %%50\n}\n");
        }
        snprintf(name, sizeof(name), "keep_%s_%u", t->name, n);
        b2x_wide_open(g, B2X_FEW, name, params, t->tys[0]);
        b2x_put(g, "  %%50:i64 = iconst 77\n  call @h_touch(%%50)\n");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, k, n - 1u - k);
        }
        b2x_put(g, "  ret %%%u\n}\n", (n - 1u) & ~1u);
        g->isa = NULL;
    }
    // Parameters on their way to other places than the calling convention's.
    for (uint32_t w = 0u; w < B2X_WIDES; w += 1u)
    {
        const B2xWide* const t = &b2x_wides[w];
        const char* const* const args = BUSTER_B2X_ARGS(t->name, t->tys[0], t->tys[1]);
        char name[48];
        char params[96];
        size_t used = 0u;
        g->isa = t->isa;
        // Two that each want the first argument's register.
        b2x_def(g, B2X_FEW, "prefer_$a", "$b, $b, i32", "$b",
                "  %3:i32 = iconst 3\n  %4:i1 = icmp slt %2, %3\n  cond_br %4, bb1, bb2\nbb1:\n  %5:$b = call @h_take_$a_1(%0)\n  ret %5\nbb2:\n  %6:$b = call @h_take_$a_1(%1)\n  ret %6\n", args);
        // One in memory, for which the scalars leave no register: the function's only wide value, across a call.
        b2x_def(g, B2X_FEW, "last_$a", "f64, f64, f64, f64, f64, f64, f64, f64, $c", "f64",
                "  %9:i64 = iconst 5\n  call @h_touch(%9)\n  %10:ptr = symaddr @wide_out\n  store %10, %8 align 1 alias 0\n  %11:f64 = fsub %0, %7\n  ret %11\n", args);
        // A local, which lies below the registers that the call makes the function save, beside a value in a spill slot.
        b2x_def(g, B2X_FEW, "frame_$a", "i64, i64, i64", "i64",
                "  %3:ptr = alloca size 64 align 16\n  %4:ptr = symaddr @wide_in\n  %5:$b = load %4 align 1 alias 0\n  %6:i64 = iconst 64\n  %7:ptr = ptradd %4, %6\n  %8:$b = load %7 align 1 alias 0\n"
                "  store %3, %5 align 16 alias 0\n  call @h_touch(%0)\n  %9:$b = load %3 align 16 alias 0\n  %10:ptr = symaddr @wide_out\n  store %10, %9 align 1 alias 0\n  %11:ptr = ptradd %10, %6\n"
                "  store %11, %8 align 1 alias 0\n  %12:i64 = mul %1, %2\n  %13:i64 = sub %12, %0\n  ret %13\n", args);
        // Four that a loop's variables start with. In its twin with homes each comes to its home's register.
        b2x_def(g, B2X_LOOP, "loop_params_$a", "$b, $c, $b, $c, i64", "void",
                "  %5:i64 = iconst 0\n  %6:i64 = iconst 1\n  %7:i64 = iconst 3\n  %8:i64 = and %4, %7\n  br bb1\nbb1:\n  %10:i64 = phi2 %5, %11\n  %20:$b = phi2 %0, %22\n  %21:$c = phi2 %1, %23\n"
                "  %22:$b = phi2 %2, %20\n  %23:$c = phi2 %3, %21\n  %11:i64 = add %10, %6\n  %12:i1 = icmp ule %11, %8\n  cond_br %12, bb1, bb2\nbb2:\n  %30:ptr = symaddr @wide_out\n"
                "  %31:i64 = iconst 64\n  %32:ptr = ptradd %30, %31\n  %33:i64 = iconst 128\n  %34:ptr = ptradd %30, %33\n  %35:i64 = iconst 192\n  %36:ptr = ptradd %30, %35\n"
                "  store %30, %20 align 1 alias 0\n  store %32, %21 align 1 alias 0\n  store %34, %22 align 1 alias 0\n  store %36, %23 align 1 alias 0\n  ret\n", args);
        // Ten, among so many other values that some of those from memory go to a slot while others stay in their registers.
        for (uint32_t k = 0u; k < 10u; k += 1u)
        {
            used += (size_t)snprintf(params + used, sizeof(params) - used, "%s%s", k == 0u ? "" : ", ", t->tys[k % 2u]);
        }
        snprintf(name, sizeof(name), "crowded_params_%s", t->name);
        b2x_wide_open(g, B2X_FEW, name, params, "void");
        for (uint32_t k = 0u; k < 30u; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], 100u + k, k);
        }
        for (uint32_t k = 0u; k < 40u; k += 1u)
        {
            b2x_wide_store(g, k < 8u ? k : k < 38u ? 92u + k : k - 30u, k); // those from memory last
        }
        b2x_put(g, "  ret\n}\n");
        g->isa = NULL;
    }
}

// Values that live across an alloca whose size only the run knows, calls behind it, and blocks from which a switch or a computed
// goto leads to others.
static void b2x_gen_wide_control(B2xGen* g)
{
    static const uint32_t counts[5] = { 1u, 4u, 12u, 24u, 40u };
    enum
    {
        INIT = 1000,
        PHI = 1100,
        LAST = 1200,
    };
    for (uint32_t i = 0u; i < (uint32_t)B2X_WIDES * BUSTER_B2X_COUNT(counts); i += 1u)
    {
        const B2xWide* const t = &b2x_wides[i / BUSTER_B2X_COUNT(counts)];
        const uint32_t n = counts[i % BUSTER_B2X_COUNT(counts)];
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "alloca_%s_%u", t->name, n);
        b2x_wide_open(g, B2X_FEW, name, "i64, i64, f64", "i64");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], INIT + k, k);
        }
        b2x_wide_load(g, t->tys[0], 16u, 45u);
        b2x_put(g, "  %%3:i64 = iconst 63\n  %%4:i64 = and %%0, %%3\n  %%5:i64 = iconst 192\n  %%6:i64 = add %%4, %%5\n  %%7:ptr = alloca dyn %%6 size 0 align 16\n  %%8:i64 = iconst 72\n  %%9:ptr = ptradd %%7, %%8\n"
                   "  store %%9, %%16 align 1 alias 0\n  store %%7, %%1 align 8 alias 0\n  call @h_touch(%%0)\n  %%10:%s = load %%9 align 1 alias 0\n  %%11:i64 = load %%7 align 8 alias 0\n", t->tys[0]);
        // Arguments in memory go below what the alloca gave.
        if (n == 1u)
        {
            b2x_wide_load(g, t->tys[1], 14u, 44u);
        }
        b2x_put(g, "  %%12:i32 = trunc %%1\n  %%13:%s = call @h_%s_9_wide(%%0", t->tys[0], t->name);
        for (uint32_t k = 0u, o = 0u; k < 9u; k += 1u)
        {
            static const uint32_t passed[4] = { 1u, 2u, 12u, 2u };
            const uint32_t from = k < n ? k : k % 2u;
            b2x_put(g, ", %%%u", n == 1u && k % 2u != 0u ? 14u : INIT + from);
            if (k % 3u != 2u)
            {
                b2x_put(g, ", %%%u", passed[o % 4u]);
                o += 1u;
            }
        }
        b2x_put(g, ")\n");
        // The first nine slots have what the callee was given.
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, INIT + k, 9u + k);
        }
        b2x_wide_store(g, 10u, 50u);
        b2x_wide_store(g, 13u, 51u);
        b2x_put(g, "  %%15:i64 = sub %%11, %%0\n  ret %%15\n}\n");
        // Four ways into one block, from each of which its values come from other places, if there are enough of them. Every move
        // is needed then, unless one before it has left the same value in the slot that all cycles use.
        const uint32_t step = t->tys[0] == t->tys[1] ? 1u : 2u;
        snprintf(name, sizeof(name), "switch_%s_%u", t->name, n);
        b2x_wide_open(g, n >= 4u * step && n <= 12u ? B2X_ANY : B2X_LOOP, name, "i32", "void");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], INIT + k, k);
        }
        b2x_put(g, "  br_table %%0, default bb3 [0 => bb1, 1 => bb2, 2 => bb4, 3 => bb1]\nbb1:\n  br bb4\nbb2:\n  br bb4\nbb3:\n  br bb4\nbb4:\n");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi %%%u, %%%u, %%%u, %%%u\n", PHI + k, t->tys[k % 2u], INIT + k, INIT + (k + step) % n, INIT + (k + 2u * step) % n, INIT + (k + 3u * step) % n);
        }
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, PHI + k, k);
        }
        b2x_put(g, "  ret\n}\n");
        // A block that one jump leads to from each of its ways, and one out of it with a value for each phi.
        snprintf(name, sizeof(name), "goto_%s_%u", t->name, n);
        b2x_wide_open(g, B2X_LOOP, name, "i64, i64", "i64");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_load(g, t->tys[k % 2u], INIT + k, k);
        }
        b2x_put(g, "  %%2:i64 = iconst 0\n  %%3:i64 = iconst 1\n  %%4:i64 = iconst 7\n  %%5:i64 = and %%0, %%4\n  %%6:i1 = icmp eq %%5, %%2\n  %%7:ptr = blockaddr bb2\n  %%8:ptr = blockaddr bb3\n  %%9:ptr = blockaddr bb4\n"
                   "  cond_br %%6, bb4, bb1\nbb1:\n  %%10:i64 = phi %%5, %%20, %%21\n  %%11:i64 = phi %%1, %%22, %%23\n");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi %%%u, %%%u, %%%u\n", PHI + k, t->tys[k % 2u], INIT + k, PHI + b2x_wide_from(t, B2X_PLACES_ROTATE, k, n), PHI + b2x_wide_from(t, B2X_PLACES_REVERSE, k, n));
        }
        b2x_put(g, "  %%12:i64 = and %%11, %%3\n  %%13:i1 = icmp ne %%12, %%2\n  %%14:ptr = select %%13, %%7, %%8\n  %%15:i1 = icmp eq %%10, %%2\n  %%16:ptr = select %%15, %%9, %%14\n"
                   "  indirect_br %%16 [bb2, bb3, bb4]\nbb2:\n  %%20:i64 = sub %%10, %%3\n  %%22:i64 = lshr %%11, %%3\n  br bb1\nbb3:\n  %%21:i64 = sub %%10, %%3\n  %%23:i64 = add %%11, %%0\n  br bb1\nbb4:\n");
        b2x_put(g, "  %%24:i64 = phi2 %%1, %%11\n");
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", LAST + k, t->tys[k % 2u], INIT + k, PHI + b2x_wide_from(t, B2X_PLACES_EXCHANGE, k, n));
        }
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            b2x_wide_store(g, LAST + k, k);
        }
        b2x_put(g, "  ret %%24\n}\n");
        g->isa = NULL;
    }
}

// The functions that tests/compiler/opt/b2_native.c has clang compile, and calls of them. These here do the same.
static void b2x_gen_wide_clang(B2xGen* g)
{
    static const B2xWide* const both[2] = { &b2x_wides[0], &b2x_wides[2] };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const char* const* const args = BUSTER_B2X_ARGS(both[i]->name, both[i]->tys[0], both[i]->isa);
        b2x_fill(g, "fn @clang_pick_$a(ptr, $b, i32, f64, $b) -> $b [auto$c] {\nbb0:\n  %0:ptr = param 0\n  %1:$b = param 1\n  %2:i32 = param 2\n  %3:f64 = param 3\n  %4:$b = param 4\n"
                    "  %5:i32 = iconst 5\n  %6:i1 = icmp slt %2, %5\n  %7:$b = select %6, %4, %1\n  store %0, %7 align 1 alias 0\n  %8:f64 = fconst 0\n  %9:i1 = fcmp ogt %3, %8\n  cond_br %9, bb1, bb2\n"
                    "bb1:\n  store %0, %3 align 1 alias 0\n  br bb2\nbb2:\n  %10:$b = select %6, %1, %4\n  ret %10\n}\n"
                    "fn @clang_stacked_$a($b, i64, $b, $b, $b, $b, $b, f64, $b, $b, $b, i32) -> $b [auto$c] {\nbb0:\n  %0:$b = param 0\n  %11:i64 = param 1\n  %1:$b = param 2\n  %2:$b = param 3\n  %3:$b = param 4\n"
                    "  %4:$b = param 5\n  %5:$b = param 6\n  %12:f64 = param 7\n  %6:$b = param 8\n  %7:$b = param 9\n  %8:$b = param 10\n  %13:i32 = param 11\n  %14:i64 = sext %13\n  %15:i64 = add %14, %11\n"
                    "  %16:f64 = fconst 0\n  %17:i1 = fcmp ogt %12, %16\n  %18:i64 = zext %17\n  %19:i64 = add %15, %18\n  %20:i64 = iconst 9\n  %21:i64 = urem %19, %20\n", args);
        for (uint32_t k = 1u; k < 9u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i1 = icmp eq %%21, %%%u\n  %%%u:%s = select %%%u, %%%u, %%%u\n", 30u + k, k, 40u + k, 30u + k, 50u + k, both[i]->tys[0], 40u + k, k, k == 1u ? 0u : 49u + k);
        }
        b2x_fill(g, "  ret %58\n}\n"
                    "fn @clang_through_$a(ptr, $b, $b, i32) -> $b [auto$c] {\nbb0:\n  %0:ptr = param 0\n  %1:$b = param 1\n  %2:$b = param 2\n  %3:i32 = param 3\n  %4:$b = call.ind %0(%2, %3, %1)\n  ret %4\n}\n"
                    "fn @h_back_$a($b, i32, $b) -> $b [auto$c] {\nbb0:\n  %0:$b = param 0\n  %1:i32 = param 1\n  %2:$b = param 2\n  %3:i64 = sext %1\n  call @h_touch(%3)\n  %4:ptr = symaddr @wide_out\n"
                    "  store %4, %0 align 1 alias 0\n  %5:i32 = iconst 1\n  %6:i32 = and %1, %5\n  %7:i32 = iconst 0\n  %8:i1 = icmp ne %6, %7\n  %9:$b = select %8, %0, %2\n  ret %9\n}\n", args);
        g->isa = both[i]->isa;
        b2x_def(g, B2X_FEW, "calls_clang_pick_$a", "$b, $b, i32, f64", "$b",
                "  %4:ptr = symaddr @wide_out\n  %5:$b = call @clang_pick_$a(%4, %1, %2, %3, %0)\n  %6:i64 = iconst 64\n  %7:ptr = ptradd %4, %6\n  store %7, %0 align 1 alias 0\n  ret %5\n", args);
        b2x_def(g, B2X_FEW, "calls_clang_through_$a", "$b, $b, i32", "$b",
                "  %3:ptr = symaddr @h_back_$a\n  %4:$b = call @clang_through_$a(%3, %0, %1, %2)\n  %5:ptr = symaddr @wide_out\n  %6:i64 = iconst 128\n  %7:ptr = ptradd %5, %6\n  store %7, %1 align 1 alias 0\n  ret %4\n", args);
        char name[48];
        snprintf(name, sizeof(name), "calls_clang_stacked_%s", both[i]->name);
        b2x_wide_open(g, B2X_ANY, name, "i64, f64, i32", both[i]->tys[0]);
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_wide_load(g, both[i]->tys[0], 100u + k, k);
        }
        b2x_put(g, "  %%3:%s = call @clang_stacked_%s(%%100, %%0, %%101, %%102, %%103, %%104, %%105, %%1, %%106, %%107, %%108, %%2)\n", both[i]->tys[0], both[i]->name);
        for (uint32_t k = 8u; k < 12u; k += 1u)
        {
            b2x_wide_store(g, 100u + k, k);
        }
        b2x_put(g, "  ret %%3\n}\n");
        // Two functions with such a call that need what lies right above its arguments afterwards: the address for a result in memory, and
        // the registers that a variadic function saved.
        for (uint32_t saves = 0u; saves < 2u; saves += 1u)
        {
            const char* const what = saves != 0u ? "saves" : "returns";
            b2x_put(g, "fn @h_%s_%s(i32, i64%s) -> %s[auto%s] {\nbb0:\n  %%0:i32 = param 0\n  %%1:i64 = param 1\n", what, both[i]->name, saves != 0u ? ", ..." : "", saves != 0u ? "i64 " : "agg 64 in_memory ", both[i]->isa);
            b2x_put(g, saves != 0u ? "  %%2:ptr = alloca size 24 align 8\n  va_start %%2\n" : "  %%2:ptr = alloca size 64 align 16\n");
            g->temp = BUSTER_B2X_TEMPS;
            for (uint32_t k = 0u; k < 9u; k += 1u)
            {
                b2x_wide_load(g, both[i]->tys[0], 100u + k, k);
            }
            b2x_put(g, "  %%3:f64 = sitofp %%0\n  %%4:%s = call @clang_stacked_%s(%%100, %%1, %%101, %%102, %%103, %%104, %%105, %%3, %%106, %%107, %%108, %%0)\n", both[i]->tys[0], both[i]->name);
            b2x_put(g, saves != 0u ? "  %%5:i64 = va_arg %%2\n  %%6:i64 = va_arg %%2\n  %%7:f64 = va_arg %%2\n  va_end %%2\n  %%8:i64 = bitcast %%7\n  %%9:i64 = sub %%5, %%6\n  %%10:i64 = xor %%9, %%8\n" : "");
            b2x_wide_store(g, 4u, 1u);
            b2x_put(g, saves != 0u ? "  ret %%10\n}\n"
                                   : "  %%5:i64 = iconst 48\n  %%6:ptr = symaddr @buf\n  %%7:i64 = iconst 64\n  memcpy %%2, %%6, %%7\n  %%8:ptr = ptradd %%2, %%5\n  store %%8, %%1 align 8 alias 0\n"
                                     "  %%9:agg = agg.load %%2 size 64 align 8 alias 0\n  ret %%9 abi 2\n}\n");
        }
        g->isa = both[i]->isa;
        b2x_def(g, B2X_FEW, "calls_returns_$a", "i64, i32", "i64",
                "  %2:agg = call @h_returns_$a(%1, %0) abi 64:2\n  %3:ptr = symaddr @wide_out\n  agg.store %3, %2 size 64 align 1 alias 0\n  ret %0\n", args);
        b2x_def(g, B2X_FEW, "calls_saves_$a", "i64, i32, f64", "i64",
                "  %3:i64 = iconst 77\n  %4:i64 = mul %0, %3\n  %5:i64 = call @h_saves_$a(%1, %0, %3, %4, %2) variadic\n  ret %5\n", args);
        // Nothing wide lives across this one: only its argument in memory asks for rsp's alignment, and doubles lie right above it.
        snprintf(name, sizeof(name), "calls_clang_stacked_alone_%s", both[i]->name);
        b2x_wide_open(g, B2X_ANY, name, "i64, f64, i32", "f64");
        for (uint32_t k = 0u; k < 6u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = mul %%0, %%%u\n  %%%u:f64 = sitofp %%%u\n", 20u + k, 3u + 2u * k, 30u + k, 20u + k, 40u + k, 30u + k);
        }
        for (uint32_t k = 0u; k < 9u; k += 1u)
        {
            b2x_wide_load(g, both[i]->tys[0], 100u + k, k);
        }
        b2x_put(g, "  %%3:%s = call @clang_stacked_%s(%%100, %%0, %%101, %%102, %%103, %%104, %%105, %%1, %%106, %%107, %%108, %%2)\n", both[i]->tys[0], both[i]->name);
        b2x_wide_store(g, 3u, 0u);
        for (uint32_t k = 1u; k < 6u; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = fsub %%%u, %%%u\n", 50u + k, k == 1u ? 40u : 49u + k, 40u + k);
        }
        b2x_put(g, "  ret %%55\n}\n");
        g->isa = NULL;
    }
}

// Every operation that can have a thread-local object for its operand, of the module's own and of one that is compiled as if it came
// from outside, whose distance from the thread pointer the code has to load first. The address is fixed, or has an index.
static void b2x_gen_threads(B2xGen* g)
{
    static const B2xAddress forms[6] = {
        { "own", "  %90:ptr = symaddr @tls_own\n" },
        { "own_disp", "  %80:ptr = symaddr @tls_own\n  %81:i64 = iconst 40\n  %90:ptr = ptradd %80, %81\n" },
        { "own_index", "  %80:ptr = symaddr @tls_own\n  %81:i64 = iconst 31\n  %82:i64 = and %0, %81\n  %90:ptr = ptradd %80, %82\n" },
        { "outside", "  %90:ptr = symaddr @tls_outside\n" },
        { "outside_disp", "  %80:ptr = symaddr @tls_outside\n  %81:i64 = iconst 40\n  %90:ptr = ptradd %80, %81\n" },
        { "outside_index", "  %80:ptr = symaddr @tls_outside\n  %81:i64 = iconst 31\n  %82:i64 = and %0, %81\n  %90:ptr = ptradd %80, %82\n" },
    };
    static const char* const ops[6] = { "add", "sub", "and", "or", "xor", "mul" };
    static const char* const fops[4] = { "fadd", "fsub", "fmul", "fdiv" };
    static const char* const subs[3] = { "xchg", "add", "or" };
    // A comparison with another object can have the same result, so no mistake is planted there.
    for (uint32_t f = 0u; f < BUSTER_B2X_COUNT(forms); f += 1u)
    {
        const char* const rows = forms[f].rows;
        const char* const name = forms[f].name;
        for (uint32_t t = 0u; t < 4u; t += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(b2x_ints[t], rows, name);
            b2x_def(g, B2X_FEW, "thread_load_$a_$c", "i64", "$a", "$b  %3:$a = load %90 align 1 alias 0\n  ret %3\n", args);
            b2x_def(g, B2X_FEW, "thread_store_$a_$c", "i64, $a", "void", "$b  store %90, %1 align 1 alias 0\n  ret\n", args);
            b2x_def(g, B2X_FEW, "thread_store_imm_$a_$c", "i64", "void", "$b  %3:$a = iconst 0x7b\n  store %90, %3 align 1 alias 0\n  ret\n", args);
            b2x_def(g, B2X_LOOP, "thread_cmp_$a_$c", "i64, $a", "i32", "$b  %3:$a = load %90 align 1 alias 0\n  %4:i1 = icmp slt %1, %3\n  %5:i32 = zext %4\n  ret %5\n", args);
            b2x_def(g, B2X_LOOP, "thread_cmp_imm_$a_$c", "i64", "i32", "$b  %3:$a = load %90 align 1 alias 0\n  %4:$a = iconst 0x55\n  %5:i1 = icmp ult %3, %4\n  %6:i32 = zext %5\n  ret %6\n", args);
            // The flags of a comparison live across the access.
            b2x_def(g, B2X_FEW, "thread_flags_$a_$c", "i64, $a, $a", "$a", "$b  %3:i1 = icmp slt %1, %2\n  %4:$a = load %90 align 1 alias 0\n  %5:$a = select %3, %4, %1\n  ret %5\n", args);
            for (uint32_t o = 0u; o < 6u; o += 1u)
            {
                const char* const* const with = BUSTER_B2X_ARGS(b2x_ints[t], rows, name, ops[o]);
                b2x_def(g, B2X_FEW, "thread_$d_$a_$c", "i64, $a", "$a", "$b  %3:$a = load %90 align 1 alias 0\n  %4:$a = $d %1, %3\n  ret %4\n", with);
                b2x_def(g, B2X_FEW, "thread_rmw_$d_$a_$c", "i64, $a", "void", "$b  %3:$a = load %90 align 1 alias 0\n  %4:$a = $d %3, %1\n  store %90, %4 align 1 alias 0\n  ret\n", with);
                b2x_def(g, B2X_FEW, "thread_rmw_$d_imm_$a_$c", "i64", "void",
                        "$b  %2:$a = iconst 0x35\n  %3:$a = load %90 align 1 alias 0\n  %4:$a = $d %3, %2\n  store %90, %4 align 1 alias 0\n  ret\n", with);
            }
            for (uint32_t o = 0u; o < 3u && f % 3u != 2u; o += 1u)
            {
                b2x_def(g, B2X_FEW, "thread_atomic_$d_$a_$c", "i64, $a", "$a", "$b  %3:$a = atomic.rmw.seq_cst $d %90, %1 align 8 alias 0\n  ret %3\n", BUSTER_B2X_ARGS(b2x_ints[t], rows, name, subs[o]));
            }
            if (f % 3u != 2u)
            {
                b2x_def(g, B2X_FEW, "thread_atomic_$a_$c", "i64, $a", "$a",
                        "$b  %3:$a = atomic.load.acquire %90 align 8 alias 0\n  %4:$a = atomic.cas.seq_cst %90, %3, %1 align 8 alias 0\n  atomic.store.seq_cst %90, %4 align 8 alias 0\n  ret %3\n", args);
            }
            if (t < 3u)
            {
                b2x_def(g, B2X_FEW, "thread_sext_$a_$c", "i64", "i64", "$b  %3:$a = load %90 align 1 alias 0\n  %4:i64 = sext %3\n  ret %4\n", args);
                b2x_def(g, B2X_FEW, "thread_zext_$a_$c", "i64", "i64", "$b  %3:$a = load %90 align 1 alias 0\n  %4:i64 = zext %3\n  ret %4\n", args);
            }
        }
        for (uint32_t t = 0u; t < 2u; t += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(b2x_reals[t], rows, name);
            b2x_def(g, B2X_FEW, "thread_load_$a_$c", "i64", "$a", "$b  %3:$a = load %90 align 1 alias 0\n  ret %3\n", args);
            b2x_def(g, B2X_MEMORY, "thread_store_$a_$c", "i64, $a", "void", "$b  store %90, %1 align 1 alias 0\n  ret\n", args);
            b2x_def(g, B2X_LOOP, "thread_fcmp_$a_$c", "i64, $a", "i32", "$b  %3:$a = load %90 align 1 alias 0\n  %4:i1 = fcmp olt %1, %3\n  %5:i32 = zext %4\n  ret %5\n", args);
            b2x_def(g, B2X_FEW, "thread_sitofp_i32_$a_$c", "i64", "$a", "$b  %3:i32 = load %90 align 1 alias 0\n  %4:$a = sitofp %3\n  ret %4\n", args);
            b2x_def(g, B2X_FEW, "thread_sitofp_i64_$a_$c", "i64", "$a", "$b  %3:i64 = load %90 align 1 alias 0\n  %4:$a = sitofp %3\n  ret %4\n", args);
            for (uint32_t o = 0u; o < 4u; o += 1u)
            {
                b2x_def(g, B2X_MEMORY, "thread_$d_$a_$c", "i64, $a", "$a", "$b  %3:$a = load %90 align 1 alias 0\n  %4:$a = $d %1, %3\n  ret %4\n", BUSTER_B2X_ARGS(b2x_reals[t], rows, name, fops[o]));
            }
        }
        const char* const* const args = BUSTER_B2X_ARGS("", rows, name);
        b2x_def(g, B2X_FEW, "thread_fpext_$c", "i64", "f64", "$b  %3:f32 = load %90 align 1 alias 0\n  %4:f64 = fpext %3\n  ret %4\n", args);
        b2x_def(g, B2X_FEW, "thread_i128_$c", "i64, i64", "void",
                "$b" BUSTER_B2X_WIDE("4", "0", "1") "  %5:i128 = load %90 align 1 alias 0\n  %6:i128 = add %5, %4\n  store %90, %6 align 1 alias 0\n" BUSTER_B2X_WIDE_OUT("5"), args);
        b2x_def(g, B2X_FEW, "thread_v128_$c", "i64, i64", "void",
                "$b" BUSTER_B2X_VECTOR("50", "0", "1") "  %4:v128 = load %90 align 1 alias 0\n  %5:v128 = vec.bin paddb %50, %4 imm 0\n  store %90, %5 align 1 alias 0\n" BUSTER_B2X_WIDE_OUT("4"), args);
        // The address itself, as an argument, in memory, and of a block of bytes.
        b2x_def(g, B2X_LOOP, "thread_address_$c", "i64, i32", "i64",
                "$b  call @h_store(%90, %1)\n  %4:ptr = symaddr @out\n  %5:i64 = iconst 48\n  memcpy %4, %90, %5\n  %6:ptr = symaddr @tls_own\n  %7:i64 = iconst 96\n  %8:ptr = ptradd %6, %7\n  %9:i64 = iconst 24\n"
                "  memmove %8, %90, %9\n  %10:i64 = ptrtoint %90\n  %11:i64 = ptrtoint %6\n  %12:i64 = iconst 7\n  %13:i64 = and %10, %12\n  %14:i64 = load %90 align 1 alias 0\n  %15:i64 = xor %14, %13\n"
                "  %16:i64 = and %11, %12\n  %17:i64 = add %15, %16\n  ret %17\n", args);
        for (uint32_t w = 0u; w < (uint32_t)B2X_WIDE_MIXED; w += 1u)
        {
            const B2xWide* const t = &b2x_wides[w];
            const char* const* const with = BUSTER_B2X_ARGS(t->tys[0], rows, name, t->name);
            g->isa = t->isa;
            b2x_def(g, B2X_FEW, "thread_load_$d_$c", "i64", "$a", "$b  %3:$a = load %90 align 1 alias 0\n  ret %3\n", with);
            b2x_def(g, B2X_FEW, "thread_store_$d_$c", "i64, $a", "void", "$b  store %90, %1 align 1 alias 0\n  ret\n", with);
            b2x_def(g, B2X_FEW, "thread_swap_$d_$c", "i64, $a", "$a",
                    "$b  %3:$a = load.volatile %90 align 1 alias 0\n  store.volatile %90, %1 align 1 alias 0\n  %4:ptr = symaddr @tls_outside\n  %5:i64 = iconst 128\n  %6:ptr = ptradd %4, %5\n"
                    "  store %6, %3 align 64 alias 0\n  ret %3\n", with);
            g->isa = NULL;
        }
        for (uint32_t t = 0u; t < 4u; t += 1u)
        {
            const char* const* const masks = BUSTER_B2X_ARGS(b2x_masks[t], rows, name, b2x_ints[t]);
            g->isa = b2x_wides[B2X_WIDE_MIXED].isa;
            b2x_def(g, B2X_FEW, "thread_load_$a_$c", "i64", "$d", "$b  %3:$a = load %90 align 1 alias 0\n  %4:$d = vec.un mask.to.int %3 imm 0\n  ret %4\n", masks);
            b2x_def(g, B2X_FEW, "thread_store_$a_$c", "i64, $d", "void", "$b  %3:$a = vec.un mask.from.int %1 imm 0\n  store %90, %3 align 1 alias 0\n  ret\n", masks);
            g->isa = NULL;
        }
        // In a loop whose variables leave no general register for the distance.
        static const char* const inside[4] = {
            "  %70:i64 = load %90 align 1 alias 0\n  %71:i64 = xor %70, %63\n  store %90, %71 align 1 alias 0\n",
            "  store %90, %63 align 1 alias 0\n",
            "  %70:f64 = load %90 align 1 alias 0\n  %71:ptr = symaddr @tls_own\n  store %71, %70 align 1 alias 0\n",
            "  %70:i64 = ptrtoint %90\n  %71:i64 = iconst 7\n  %72:i64 = and %70, %71\n  %73:ptr = symaddr @tls_own\n  store %73, %72 align 1 alias 0\n",
        };
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            char crowded[48];
            snprintf(crowded, sizeof(crowded), "thread_%s_%u", name, k);
            b2x_loop_open(g, crowded, "i64, i64, i64", "", B2X_CROWD_INTS);
            b2x_loop_phis(g, B2X_CROWD_INTS);
            b2x_put(g, "%s%s", rows, inside[k]);
            b2x_loop_step(g, B2X_CROWD_INTS);
            b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
            b2x_loop_close(g, 0u, 1u, B2X_CROWD_INTS);
        }
    }
}

static void b2x_gen_wide(B2xGen* g)
{
    b2x_gen_wide_memory(g);
    b2x_gen_wide_selects(g);
    b2x_gen_wide_loops(g);
    b2x_gen_wide_banks(g);
    b2x_gen_wide_calls(g);
    b2x_gen_wide_control(g);
    b2x_gen_wide_clang(g);
    b2x_gen_threads(g);
}

// ---------------------------------------------------------------------------
// Twins of the other functions
// ---------------------------------------------------------------------------

#define BUSTER_B2X_BESIDE 36u // a twin's most wide values, in the first slots of @wide_in and @wide_out
#define BUSTER_B2X_BESIDE_PHIS 4u // in each loop, whose values go to the slots behind them

// If exactly two edges lead to block B of FN and only one of them comes from what B dominates, that one's number, else UINT32_MAX.
// SEEN and WORK have room for every block.
static uint32_t b2x_edge_back(const WfOptFunc* fn, uint32_t b, uint8_t* seen, uint32_t* work)
{
    const WfOptBlock* const blk = &fn->blocks[b];
    uint32_t back = UINT32_MAX;
    if (b != 0u && blk->pred_count == 2u)
    {
        // Every block that the entry reaches without B.
        uint32_t top = 1u;
        memset(seen, 0, fn->block_count);
        seen[0] = 1u;
        work[0] = 0u;
        while (top != 0u)
        {
            top -= 1u;
            const WfOptBlock* const from = &fn->blocks[work[top]];
            for (uint32_t k = 0u; k < from->succ_count; k += 1u)
            {
                const uint32_t to = fn->succs[from->succ_off + k];
                if (to != b && seen[to] == 0u)
                {
                    seen[to] = 1u;
                    work[top] = to;
                    top += 1u;
                }
            }
        }
        const bool first = seen[fn->preds[blk->pred_off]] != 0u;
        const bool second = seen[fn->preds[blk->pred_off + 1u]] != 0u;
        back = first == second ? UINT32_MAX : first ? 1u : 0u;
    }
    return back;
}

// Finds the symbol of each case's function, which have the cases' order in MOD.
static bool b2x_find_cases(B2xGen* g, const WfOptModule* mod)
{
    uint32_t sym = 0u;
    for (uint32_t c = 0u; c < g->count; c += 1u)
    {
        while (sym < mod->sym_count && (mod->syms[sym].kind != WF_IR_SYM_FUNC_DEF || strcmp(wf_opt_mod_sym_name(mod, sym), g->cases[c].name) != 0))
        {
            sym += 1u;
        }
        g->cases[c].sym = sym;
        if (sym == mod->sym_count)
        {
            fprintf(stderr, "[exec] FAIL: case %s isn't in the module behind the one before it\n", g->cases[c].name);
            break;
        }
    }
    return sym < mod->sym_count;
}

// Whether FN has values of more than 16 bytes or masks.
static bool b2x_has_wide(const WfOptModule* mod, const WfOptFunc* fn)
{
    bool has = false;
    for (uint32_t i = 0u; i < fn->inst_count && !has; i += 1u)
    {
        has = wf_ir_type_is_wide_vec(fn->insts[i].ty) || wf_ir_type_is_mask(fn->insts[i].ty);
    }
    for (uint32_t i = 0u; i < fn->param_count && !has; i += 1u)
    {
        has = wf_ir_type_is_wide_vec(mod->param_tys[fn->param_off + i]);
    }
    return has;
}

// Appends the twin of function FI of MOD, case C, whose text is TEXT: COUNT of W's values, which it loads before all else and
// stores in another order where it returns, and in each loop with one way in some that change places on every turn. SEEN and WORK
// have room for every block.
static void b2x_beside_put(B2xGen* g, const WfOptModule* mod, uint32_t fi, uint32_t c, const B2xWide* w, uint32_t count, const char* text, uint8_t* seen, uint32_t* work)
{
    const WfOptFunc* const fn = &mod->funcs[fi];
    B2xCase* const twin = &g->cases[g->count];
    const char* const signature = strchr(text, '(');
    const char* const flags = signature != NULL ? strstr(signature, " [") : NULL;
    const int named = snprintf(twin->name, sizeof(twin->name), "%s_beside", g->cases[c].name);
    g->count += 1u;
    twin->inputs = g->cases[c].inputs;
    twin->beside = c + 1u;
    g->failed = g->failed || flags == NULL || named < 0 || (size_t)named >= sizeof(twin->name);
    if (!g->failed)
    {
        const uint32_t values = fn->inst_count; // numbers that the text doesn't have
        uint32_t phis = values + count;
        uint32_t moving = 0u; // phis of this block that are still to be stored
        uint32_t loops = 0u;
        bool loaded = false;
        g->temp = phis + BUSTER_B2X_BESIDE_PHIS * fn->block_count;
        // What the function needs for itself it keeps.
        const uint64_t isa = fn->isa | (strstr(w->isa, "v3") != NULL ? BUSTER_WF_ISA_MASK_V3 : BUSTER_WF_ISA_MASK_V4);
        b2x_put(g, "fn @%s%.*s [auto, isa=0x%llx] {\n", twin->name, (int)(flags - signature), signature, (unsigned long long)isa);
        for (const char* line = strchr(flags, '\n') + 1; *line != '\0';)
        {
            const char* const next = strchr(line, '\n') + 1;
            const char* const value = line[0] == ' ' ? strstr(line, "= ") : NULL;
            const bool param = value != NULL && value < next && strncmp(value, "= param ", 8u) == 0;
            const bool phi = value != NULL && value < next && strncmp(value, "= phi", 5u) == 0;
            if (line[0] == ' ' && !param && !loaded)
            {
                for (uint32_t k = 0u; k < count; k += 1u)
                {
                    b2x_wide_load(g, w->tys[k % 2u], values + k, k);
                }
                loaded = true;
            }
            if (line[0] == ' ' && !phi && moving != 0u)
            {
                for (uint32_t k = 0u; k < moving; k += 1u)
                {
                    b2x_wide_store(g, phis + k, BUSTER_B2X_BESIDE + (loops % 3u) * BUSTER_B2X_BESIDE_PHIS + k);
                }
                phis += moving;
                loops += 1u;
                moving = 0u;
            }
            for (uint32_t k = 0u; k < count && strncmp(line, "  ret", 5u) == 0; k += 1u)
            {
                b2x_wide_store(g, values + k, (k * 7u + 5u) % BUSTER_B2X_BESIDE);
            }
            b2x_put(g, "%.*s", (int)(next - line), line);
            if (line[0] == 'b')
            {
                const uint32_t back = b2x_edge_back(fn, (uint32_t)strtoul(line + 2, NULL, 10), seen, work);
                moving = back == UINT32_MAX ? 0u : count < BUSTER_B2X_BESIDE_PHIS ? count : BUSTER_B2X_BESIDE_PHIS;
                for (uint32_t k = 0u; k < moving; k += 1u)
                {
                    const uint32_t from = phis + b2x_wide_from(w, loops % 2u != 0u ? B2X_PLACES_ROTATE : B2X_PLACES_EXCHANGE, k, moving);
                    b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", phis + k, w->tys[k % 2u], back == 0u ? from : values + k, back == 0u ? values + k : from);
                }
            }
            line = next;
        }
    }
}

// Adds case C's twin, if it is its turn and its function FI of MOD, which prints as the LEN bytes at TEXT, has neither wide values nor
// masks yet. TEXT has room for one more. False without memory.
static bool b2x_add_beside(B2xGen* g, const WfOptModule* mod, uint32_t fi, uint32_t c, char* text, size_t len)
{
    const WfOptFunc* const fn = &mod->funcs[fi];
    const bool wanted = g->beside_step != 0u && g->beside_seen % g->beside_step == 0u && !b2x_has_wide(mod, fn);
    g->beside_seen += 1u;
    uint8_t* const seen = (uint8_t*)malloc((size_t)fn->block_count + 1u);
    uint32_t* const work = (uint32_t*)malloc(((size_t)fn->block_count + 1u) * sizeof(uint32_t));
    const bool ok = seen != NULL && work != NULL && g->count < BUSTER_B2X_CASE_CAP;
    if (ok && wanted)
    {
        const uint64_t dice = (g->count + 1u) * UINT64_C(0x9E3779B97F4A7C15);
        text[len] = '\0';
        b2x_beside_put(g, mod, fi, c, &b2x_wides[dice >> 62], 1u + (uint32_t)((dice >> 32) % BUSTER_B2X_BESIDE), text, seen, work);
    }
    free(seen);
    free(work);
    return ok;
}
