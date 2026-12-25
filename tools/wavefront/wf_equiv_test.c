// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The self-test of wf_equiv (#6249), which includes this file.
//
//   eq_test_rules       values, memory and conditions made at random, together with what they are in one world where every
//                       variable has a value: no rule may say anything that is wrong there
//   eq_test_pairs       pairs of functions or static objects that are equal, and pairs that aren't: one for each rule, which must
//                       refuse it
//   eq_test_bools       where clang's IR says that a byte is a _Bool
//   eq_test_layout      clang's report of a frame
//   eq_test_slots       how far each slot of a frame has to be aligned
//   eq_test_processor   what eq_step says that an instruction does, against the processor
#pragma once

#include <setjmp.h>
#include <signal.h>

static uint64_t eq_random_state = UINT64_C(0x9E3779B97F4A7C15);

static uint64_t eq_random(void)
{
    eq_random_state ^= eq_random_state << 13;
    eq_random_state ^= eq_random_state >> 7;
    eq_random_state ^= eq_random_state << 17;
    return eq_random_state * UINT64_C(0x2545F4914F6CDD1D);
}

static uint32_t eq_below(uint32_t limit)
{
    return (uint32_t)(eq_random() >> 33) % limit;
}

// Numbers at the edges as often as any others.
static uint64_t eq_random_number(void)
{
    static const uint64_t edges[] = { 0u, 1u, 2u, 7u, 8u, 0x7Fu, 0x80u, 0xFFu, 0x100u, 0x7FFFu, 0x8000u, 0xFFFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, UINT64_C(0x100000000), UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0x8000000000000000), UINT64_MAX, UINT64_MAX - 1u };
    const uint32_t kind = eq_below(4u);
    return kind == 0u ? eq_random() : kind == 1u ? eq_random() & 0xFFu : edges[eq_below(sizeof(edges) / sizeof(edges[0]))];
}

// ---------------------------------------------------------------------------
// The rules, in one world
// ---------------------------------------------------------------------------

#ifndef BUSTER_EQ_TEST_BATCHES
#define BUSTER_EQ_TEST_BATCHES 40u
#endif
#define BUSTER_EQ_TEST_BATCH 40u
#define BUSTER_EQ_TEST_WORDS 8u
#define BUSTER_EQ_TEST_NAME 1000u // of a function that is like no other
#define BUSTER_EQ_TEST_TRIES 12u // each may have a word of its own
#define BUSTER_EQ_TEST_AT UINT64_C(0x10000) // where its pointers are
#define BUSTER_EQ_TEST_BYTES 256u
#define BUSTER_EQ_TEST_POOL 96u

typedef struct EqMade EqMade;
struct EqMade
{
    EqTerm term;
    uint64_t value;
};

// A world that is made together with its terms.
typedef struct EqTestWorld EqTestWorld;
struct EqTestWorld
{
    EqWorld world;
    uint64_t words[BUSTER_EQ_TEST_WORDS + BUSTER_EQ_TEST_TRIES];
    uint8_t memory[BUSTER_EQ_TEST_BYTES];
    EqMade pool[BUSTER_EQ_TEST_POOL];
    uint32_t count;
};

// The word I, a variable, and its value.
static EqMade eq_test_word(Eq* q, EqTestWorld* w, uint32_t i)
{
    const EqTerm t = eq_word(q, 64u, EQ_W_TEST, i, 0u, 0u);
    eq_give(&w->world, t, UINT64_MAX, w->words[i]);
    return (EqMade){ .term = t, .value = w->words[i] };
}

static EqMade eq_pick(const Eq* q, const EqTestWorld* w, uint32_t width)
{
    EqMade m = w->pool[eq_below(w->count)];
    for (uint32_t tries = 0u; tries < 200u && eq_at(q, m.term)->width != width; tries += 1u)
    {
        m = w->pool[eq_below(w->count)];
    }
    return m;
}

static EqMade eq_made(EqTerm t, uint64_t value)
{
    return (EqMade){ .term = t, .value = value };
}

// X as WIDTH bits.
static EqMade eq_fit(Eq* q, EqMade x, uint32_t width)
{
    const uint32_t from = eq_at(q, x.term)->width;
    EqMade r = x;
    if (from > width)
    {
        const uint32_t lo = eq_below(from - width + 1u);
        r = eq_made(eq_ext(q, x.term, lo, width), x.value >> lo & eq_mask(width));
    }
    else if (from < width)
    {
        const bool sign = eq_below(2u) != 0u;
        r = eq_made(sign ? eq_sext(q, x.term, width) : eq_zext(q, x.term, width), sign ? (uint64_t)eq_signed(x.value, from) & eq_mask(width) : x.value);
    }
    return r;
}

// An address in the world, from a pointer and maybe a small index, or from a value that is one, such as one from memory.
static EqMade eq_random_address(Eq* q, EqTestWorld* w)
{
    const uint32_t p = eq_below(4u);
    const uint64_t offset = eq_below(12u);
    const uint32_t scale = eq_below(4u);
    const uint32_t index = 4u + eq_below(2u);
    const EqMade any = w->pool[eq_below(w->count)];
    const bool pointer = eq_at(q, any.term)->width == 64u && any.value - BUSTER_EQ_TEST_AT < BUSTER_EQ_TEST_BYTES - 100u;
    EqMade m = pointer ? any : eq_test_word(q, w, p);
    if (eq_below(2u) != 0u)
    {
        m = eq_made(eq_lin(q, m.term, 1u, eq_test_word(q, w, index).term, UINT64_C(1) << scale, offset), m.value + (w->words[index] << scale) + offset);
    }
    else
    {
        m = eq_made(eq_offset(q, m.term, offset), m.value + offset);
    }
    return m;
}

typedef struct EqStep EqStep;
struct EqStep
{
    EqTerm memory;
    EqPath* path;
};

// A condition that says something of two values, and whether it holds.
static EqBit eq_random_condition(Eq* q, EqTestWorld* w, bool* holds)
{
    static const uint32_t widths[4] = { 8u, 16u, 32u, 64u };
    const uint32_t width = widths[eq_below(4u)];
    const EqMade x = eq_below(3u) == 0u ? eq_random_address(q, w) : eq_fit(q, eq_pick(q, w, width), width);
    const uint32_t wide = eq_at(q, x.term)->width;
    const uint64_t k = eq_below(2u) != 0u ? x.value + eq_below(3u) - 1u : eq_random_number();
    const EqMade y = eq_below(2u) != 0u ? eq_made(eq_const(q, k, wide), k & eq_mask(wide)) : wide == 64u && eq_below(2u) != 0u ? eq_random_address(q, w) : eq_fit(q, eq_pick(q, w, wide), wide);
    const uint32_t what = eq_below(6u);
    *holds = eq_compare_numbers(what, wide, x.value, y.value) != 0u;
    return eq_test(q, what, x.term, y.term);
}

static uint64_t eq_bytes_there(const EqTestWorld* w, uint64_t at, uint32_t bytes)
{
    uint64_t v = 0u;
    for (uint32_t i = 0u; i < bytes; i += 1u)
    {
        v |= (uint64_t)w->memory[at + i - BUSTER_EQ_TEST_AT] << (8u * i);
    }
    return v;
}

// Some bits of OLD, which is in memory, and the others of V or of a constant: what code for a bit-field stores.
static EqMade eq_change_bits(Eq* q, EqMade old, EqMade v)
{
    const uint32_t width = eq_at(q, old.term)->width;
    uint64_t keep = 0u;
    for (uint32_t i = 0u; i < width; i += 8u)
    {
        const uint32_t kind = eq_below(4u);
        keep |= (kind < 2u ? UINT64_C(0xFF) : kind == 2u ? 0u : eq_random_number() & 0xFFu) << i;
    }
    const uint64_t rest = ~keep & eq_mask(width);
    const uint64_t number = eq_random_number() & rest;
    const bool constant = eq_below(2u) != 0u;
    const EqTerm put = constant ? eq_const(q, number, width) : eq_logic(q, EQ_AND, v.term, eq_const(q, rest, width));
    return eq_made(eq_logic(q, EQ_OR, eq_logic(q, EQ_AND, old.term, eq_const(q, keep, width)), put), (old.value & keep) | (constant ? number : v.value & rest));
}

// Makes one more value, stores one, or learns what a condition says. Returns false if a rule gives a wrong one.
static bool eq_random_step(Eq* q, EqTestWorld* w, EqStep* s)
{
    static const uint32_t widths[4] = { 8u, 16u, 32u, 64u };
    const uint32_t width = widths[eq_below(4u)];
    const uint64_t mask = eq_mask(width);
    const EqMade x = eq_fit(q, eq_pick(q, w, width), width);
    const EqMade y = eq_below(4u) == 0u ? eq_made(eq_const(q, eq_random_number(), width), 0u) : eq_fit(q, eq_pick(q, w, width), width);
    const uint64_t b = eq_is_const(q, y.term) ? eq_at(q, y.term)->imm : y.value;
    static const uint64_t factors[6] = { 1u, 2u, 4u, 8u, 3u, UINT64_MAX }; // others make large diagrams
    const uint64_t k = factors[eq_below(6u)];
    EqMade r = { 0 };
    bool holds = false;
    const uint32_t kind_of_step = eq_below(24u);
    switch (kind_of_step < 17u ? kind_of_step : 12u + kind_of_step % 4u)
    {
        case 16: r = eq_made(eq_func(q, width, BUSTER_EQ_TEST_NAME, x.term, y.term, 0u), eq_mix(eq_mix(eq_mix(x.value, b), BUSTER_EQ_TEST_NAME), w->world.seed)); break;
        case 0: r = eq_made(eq_add(q, x.term, y.term), x.value + b); break;
        case 1: r = eq_made(eq_sub(q, x.term, y.term), x.value - b); break;
        case 2: r = eq_made(eq_lin(q, x.term, k, y.term, 1u, k + 1u), x.value * k + b + k + 1u); break;
        case 3: r = eq_made(eq_logic(q, EQ_AND, x.term, y.term), x.value & b); break;
        case 4: r = eq_made(eq_logic(q, EQ_OR, x.term, y.term), x.value | b); break;
        case 5: r = eq_made(eq_logic(q, EQ_XOR, x.term, y.term), x.value ^ b); break;
        case 6: r = eq_made(eq_mul(q, x.term, y.term), x.value * b); break;
        case 7:
        {
            const uint32_t by = eq_below(width);
            r = eq_made(eq_shift(q, EQ_SHL, x.term, eq_const(q, by, 8u)), x.value << by);
            break;
        }
        case 8:
        {
            const uint32_t by = eq_below(width);
            r = eq_below(2u) != 0u ? eq_made(eq_shift(q, EQ_SHR, x.term, eq_const(q, by, 8u)), x.value >> by) : eq_made(eq_shift(q, EQ_SAR, x.term, eq_const(q, by, 8u)), (uint64_t)(eq_signed(x.value, width) >> by));
            break;
        }
        case 9:
        {
            // By an unknown count, below the width as eq_step makes it.
            const EqMade c = eq_fit(q, eq_pick(q, w, 8u), 8u);
            const EqTerm by = eq_logic(q, EQ_AND, c.term, eq_const(q, width - 1u, 8u));
            const uint32_t n = (uint32_t)c.value & (width - 1u);
            const uint32_t kind = eq_below(3u);
            r = eq_made(eq_shift(q, kind == 0u ? EQ_SHL : kind == 1u ? EQ_SHR : EQ_SAR, x.term, by), kind == 0u ? x.value << n : kind == 1u ? x.value >> n : (uint64_t)(eq_signed(x.value, width) >> n));
            break;
        }
        case 10:
        {
            const EqMade low = eq_fit(q, eq_pick(q, w, 8u), eq_below(2u) != 0u ? 8u : 16u);
            const uint32_t n = eq_at(q, low.term)->width;
            const EqMade high = eq_fit(q, x, width == 64u ? 64u - n : width);
            const uint32_t all = n + eq_at(q, high.term)->width;
            const EqMade cat = eq_made(eq_cat(q, high.term, low.term), high.value << n | low.value);
            r = all == 16u || all == 32u || all == 64u ? cat : eq_fit(q, cat, all < 32u ? all < 16u ? 16u : 32u : 64u);
            break;
        }
        case 11:
        {
            const EqBit c = eq_random_condition(q, w, &holds);
            r = eq_made(eq_choose(q, c, x.term, y.term), holds ? x.value : b);
            break;
        }
        case 12:
        case 13:
        {
            // Sometimes the two halves of something, either one first, and sometimes a pointer.
            const EqMade to = eq_random_address(q, w);
            const uint32_t pieces = 1u + eq_below(2u);
            const uint32_t turn = eq_below(2u);
            const bool pointer = eq_below(4u) == 0u;
            const bool changes = !pointer && eq_below(3u) == 0u;
            for (uint32_t part = 0u; part < pieces; part += 1u)
            {
                const uint64_t at = pieces == 1u ? 0u : (uint64_t)((part + turn) & 1u) * (width / 8u);
                const EqMade put = pointer ? eq_fit(q, w->pool[eq_below(4u)], width) : part == 0u ? x : eq_fit(q, eq_pick(q, w, width), width);
                const EqTerm place = eq_offset(q, to.term, at);
                const EqMade v = changes ? eq_change_bits(q, eq_made(eq_load(q, s->memory, place, width / 8u), eq_bytes_there(w, to.value + at, width / 8u)), put) : put;
                s->memory = eq_store(q, s->memory, place, v.term);
                for (uint32_t i = 0u; i < width / 8u; i += 1u)
                {
                    w->memory[to.value + at + i - BUSTER_EQ_TEST_AT] = (uint8_t)(v.value >> (8u * i));
                }
            }
            break;
        }
        case 14:
        {
            const EqMade from = eq_random_address(q, w);
            r = eq_made(eq_load(q, s->memory, from.term, width / 8u), eq_bytes_there(w, from.value, width / 8u));
            break;
        }
        default:
        {
            const EqBit c = eq_random_condition(q, w, &holds);
            eq_learn(q, s->path, holds ? c : eq_not(c));
            break;
        }
    }
    bool ok = true;
    if (r.term != 0u)
    {
        r.value &= eq_mask(eq_at(q, r.term)->width);
        w->pool[w->count < BUSTER_EQ_TEST_POOL ? w->count : eq_below(BUSTER_EQ_TEST_POOL)] = r;
        w->count += w->count < BUSTER_EQ_TEST_POOL ? 1u : 0u;
        eq_value_terms(q, &w->world);
        ok = w->world.values[r.term] == r.value || q->stop != EQ_GO_ON; // after that nothing means anything
        if (!ok)
        {
            printf("wf_equiv: term %u (operation %u, %u bits) is %#llx, not %#llx\n", r.term, eq_at(q, r.term)->op, eq_at(q, r.term)->width, (unsigned long long)w->world.values[r.term], (unsigned long long)r.value);
        }
    }
    (void)mask;
    return ok;
}

static uint64_t eq_bits_value(const Eq* q, const EqTestWorld* w, const EqBit* bits, uint32_t width)
{
    uint64_t v = 0u;
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        v |= (uint64_t)eq_bit_value(q, &w->world, bits[i]) << i;
    }
    return v;
}

// Whether all facts of the path hold in the world.
static bool eq_facts_true(Eq* q, EqTestWorld* w, const EqPath* path, const char* when)
{
    bool ok = true;
    eq_value_terms(q, &w->world);
    for (uint32_t i = 0u; i < path->count && ok; i += 1u)
    {
        ok = eq_bit_value(q, &w->world, path->facts[i].bit) == BUSTER_EQ_TRUE;
        if (!ok)
        {
            printf("wf_equiv: fact %u of a path is wrong %s\n", i, when);
        }
    }
    return ok;
}

// One world. FOUND counts the pairs of values that differ in it, and EQUAL those made in two ways, with how many were
// recognized in PROVED.
static bool eq_test_world(Eq* q, EqTestWorld* w, uint32_t* found, uint32_t* shown, uint32_t* equal, uint32_t* proved)
{
    static EqPath path;
    static EqPath unequal;
    bool ok = true;
    eq_reset(q, UINT32_C(1) << 21, UINT64_C(300000));
    eq_clear_world(&w->world, eq_random(), eq_below(4u));
    w->count = 0u;
    path.count = 0u;
    for (uint32_t i = 0u; i < BUSTER_EQ_TEST_WORDS; i += 1u)
    {
        w->words[i] = i < 4u ? BUSTER_EQ_TEST_AT + 16u + eq_below(20u) : i < 6u ? eq_below(6u) : eq_random_number();
        w->pool[w->count] = eq_test_word(q, w, i);
        w->count += 1u;
    }
    for (uint32_t i = 0u; i < BUSTER_EQ_TEST_BYTES; i += 1u)
    {
        w->memory[i] = eq_first_byte(&w->world, 0u, BUSTER_EQ_TEST_AT + i);
    }
    EqStep s = { .memory = eq_memory(q, 0u), .path = &path };
    const uint32_t steps = 6u + eq_below(30u);
    for (uint32_t i = 0u; i < steps && ok && q->stop == EQ_GO_ON; i += 1u)
    {
        ok = eq_random_step(q, w, &s);
    }
    for (uint32_t i = 0u; i < w->count && ok && q->stop == EQ_GO_ON; i += 1u)
    {
        const EqMade m = w->pool[i];
        const uint32_t width = eq_at(q, m.term)->width;
        const EqBit* bits = eq_bits(q, m.term);
        eq_value_terms(q, &w->world);
        ok = q->stop != EQ_GO_ON || eq_bits_value(q, w, bits, width) == m.value;
        if (ok && !eq_at(q, m.term)->open && width <= 16u)
        {
            bits = eq_exact_bits(q, m.term);
            eq_value_terms(q, &w->world);
            ok = q->stop != EQ_GO_ON || eq_bits_value(q, w, bits, width) == m.value;
        }
        if (!ok)
        {
            printf("wf_equiv: the bits of term %u (operation %u, %u bits) are wrong\n", m.term, eq_at(q, m.term)->op, width);
        }
    }
    ok = ok && (q->stop != EQ_GO_ON || eq_facts_true(q, w, &path, "when it is learned"));
    ok = ok && (q->stop != EQ_GO_ON || eq_can_hold(q, &path, NULL, BUSTER_EQ_TRUE, 0u, 0u) != EQ_CAN_NOT || q->stop != EQ_GO_ON);
    for (uint32_t tries = 0u; tries < BUSTER_EQ_TEST_TRIES && ok && q->stop == EQ_GO_ON; tries += 1u)
    {
        // Two values of one width, or one made in two ways.
        const bool same = tries % 3u == 2u;
        const bool function = tries % 6u == 1u; // of operands that may be equal
        const EqMade x = same ? eq_random_address(q, w) : function ? eq_pick(q, w, 64u) : w->pool[eq_below(w->count)];
        const uint32_t width = eq_at(q, x.term)->width;
        EqMade y = eq_fit(q, eq_pick(q, w, width), width);
        EqTerm a = x.term;
        EqTerm b = y.term;
        uint64_t va = x.value;
        uint64_t vb = y.value;
        if (same)
        {
            // What is stored somewhere is there after a store elsewhere, unless that is the same place.
            const EqMade z = eq_random_address(q, w);
            const EqMade v = eq_fit(q, eq_pick(q, w, 32u), 32u);
            const EqTerm first = eq_store(q, s.memory, x.term, v.term);
            const EqTerm second = eq_store(q, first, z.term, eq_const(q, 5u, 32u));
            a = eq_load(q, second, x.term, 4u);
            b = v.term;
            if (tries % 6u == 5u)
            {
                // A pointer from memory, and what is a few bytes from where it leads with and without a store there. That
                // the store of Z leaves the pointer alone only the path says.
                const uint32_t p = eq_below(4u);
                w->words[BUSTER_EQ_TEST_WORDS + tries] = x.value + 8u;
                const EqTerm pointer = eq_test_word(q, w, p).term;
                const EqTerm beside = eq_test_word(q, w, BUSTER_EQ_TEST_WORDS + tries).term;
                eq_learn(q, &path, eq_test(q, EQ_IS_EQUAL, beside, eq_offset(q, x.term, 8u)));
                const EqTerm kept = eq_store(q, eq_store(q, s.memory, x.term, pointer), beside, eq_const(q, 5u, 32u));
                const EqTerm at = eq_offset(q, eq_load(q, kept, x.term, 8u), eq_below(8u));
                const uint64_t to = eq_below(8u);
                const uint32_t bytes = 1u << eq_below(3u);
                const EqTerm where = eq_below(2u) != 0u ? eq_offset(q, pointer, to) : eq_offset(q, beside, w->words[p] + to - w->words[BUSTER_EQ_TEST_WORDS + tries]);
                a = eq_load(q, eq_store(q, s.memory, where, v.term), at, bytes);
                b = eq_load(q, s.memory, at, bytes);
            }
            eq_value_terms(q, &w->world);
            va = w->world.values[a];
            vb = w->world.values[b];
        }
        if (function && width == 64u)
        {
            const EqTerm z = eq_random_address(q, w).term;
            const uint32_t kind = eq_below(3u);
            const uint64_t name = BUSTER_EQ_TEST_NAME;
            a = kind == 0u ? eq_func(q, 64u, name, x.term, z, 0u) : kind == 1u ? eq_func(q, 64u, name, z, x.term, 0u) : eq_mul(q, x.term, z);
            b = kind == 0u ? eq_func(q, 64u, name, y.term, z, 0u) : kind == 1u ? eq_func(q, 64u, name, z, y.term, 0u) : eq_mul(q, y.term, z);
            eq_value_terms(q, &w->world);
            va = w->world.values[a];
            vb = w->world.values[b];
        }
        uint32_t bit = 0u;
        unequal.count = 0u;
        while (bit < eq_at(q, a)->width && (va >> bit & 1u) == (vb >> bit & 1u))
        {
            bit += 1u;
        }
        const bool differ = bit < eq_at(q, a)->width;
        bit = differ ? bit : eq_below(eq_at(q, a)->width);
        (void)eq_bits(q, a);
        (void)eq_bits(q, b);
        const EqBit apart = eq_xor(q, q->bits[eq_at(q, a)->bits + bit], q->bits[eq_at(q, b)->bits + bit]);
        const enum EqAnswer can = apart == BUSTER_EQ_FALSE ? EQ_CAN_NOT : eq_can_hold(q, &path, &unequal, apart, a, b);
        *found += differ ? 1u : 0u;
        *shown += differ && can == EQ_CAN ? 1u : 0u;
        *equal += differ ? 0u : 1u;
        *proved += !differ && can == EQ_CAN_NOT ? 1u : 0u;
        ok = q->stop != EQ_GO_ON || !differ || can != EQ_CAN_NOT;
        if (!ok)
        {
            printf("wf_equiv: terms %u and %u differ in bit %u, and eq_can_hold says that they can't\n", a, b, bit);
        }
        ok = ok && (q->stop != EQ_GO_ON || eq_facts_true(q, w, &path, "after eq_can_hold"));
    }
    return ok;
}

// What the processes of the self-test count.
typedef struct EqTested EqTested;
struct EqTested
{
    EqShared shared;
    _Atomic uint32_t found;
    _Atomic uint32_t shown;
    _Atomic uint32_t equal;
    _Atomic uint32_t proved;
};

static void eq_test_worlds(void* of, uint32_t batch)
{
    static Eq q;
    static EqTestWorld w;
    EqTested* const t = (EqTested*)of;
    uint32_t found = 0u;
    uint32_t shown = 0u;
    uint32_t equal = 0u;
    uint32_t proved = 0u;
    bool ok = true;
    if (w.world.values == NULL)
    {
        eq_open(&q);
        eq_open_world(&w.world);
    }
    eq_random_state = eq_mix(batch + 1u, UINT64_C(0x9E3779B97F4A7C15)) | 1u;
    for (uint32_t i = 0u; i < BUSTER_EQ_TEST_BATCH && ok; i += 1u)
    {
        ok = eq_test_world(&q, &w, &found, &shown, &equal, &proved);
        if (!ok)
        {
            printf("wf_equiv: batch %u, world %u\n", batch, i);
        }
    }
    t->found += found;
    t->shown += shown;
    t->equal += equal;
    t->proved += proved;
    t->shared.failed += ok ? 0u : 1u;
}

static bool eq_test_rules(uint32_t jobs)
{
    EqTested* const t = (EqTested*)eq_share(sizeof(EqTested));
    const bool ok = eq_in_processes(jobs, BUSTER_EQ_TEST_BATCHES, &t->shared, eq_test_worlds, t);
    printf("  rules      %u worlds: of %u pairs of values that differ none is called equal, and %u get an example; %u of %u that don't are proved equal\n", BUSTER_EQ_TEST_BATCHES * BUSTER_EQ_TEST_BATCH, t->found, t->shown, t->proved, t->equal);
    return ok && t->shown != 0u && t->proved != 0u;
}

// ---------------------------------------------------------------------------
// Pairs
// ---------------------------------------------------------------------------

// Two functions of one name, the second compiled as ours are. EXPECTED: '=' equal, '3' as far as 3 turns of its loops go, 'p' in
// part, '!' different, '?' at least not proved, 'c' equal with reads in another order that C leaves open, 'o' equal only if stores
// or calls leave alone what is read around them, 'w' equal but for the rest of a bit-field's unit, 'd' but for the first value of a
// static object, 'u' undefined on every path, and 'n' not known: neither equal nor different.
typedef struct EqPair EqPair;
struct EqPair
{
    const char* name;
    char expected;
    const char* theirs;
    const char* ours;
};

#define BUSTER_EQ_ASM(name, body) "__asm__(\".text\\n.globl " name "\\n.type " name ",@function\\n" name ":\\n" body "\\n.size " name ", . - " name "\\n\");"

// The object NAME with SIZE bytes, and what comes after it.
#define BUSTER_EQ_DATA(name, size, body) "__asm__(\".data\\n.p2align 3\\n.globl " name "\\n.type " name ",@object\\n.size " name ", " size "\\n" name ":\\n" body "\\n.text\\n\");"

// Passes the object shared_text to ext_s, and then a string literal with the same bytes.
#define BUSTER_EQ_TWO_TABLES(second) \
    "pushq %rbx\\n movl %edi, %ebx\\n andl $1, %ebx\\n leaq 1f(%rip), %rax\\n movl (%rax,%rbx,4), %edi\\n callq ext_i@PLT\\n leaq 2f(%rip), %rax\\n movl (%rax,%rbx,4), %edi\\n callq ext_i@PLT\\n popq %rbx\\n retq\\n .data\\n 1: .long 3, 7\\n 2: .long " second "\\n .text"
#define BUSTER_EQ_TWO_TEXTS "pushq %rax\\n leaq shared_text(%rip), %rdi\\n callq ext_s@PLT\\n leaq 1f(%rip), %rdi\\n callq ext_s@PLT\\n popq %rax\\n retq\\n .section .rodata.str1.1,\\\"aMS\\\",@progbits,1\\n1: .asciz \\\"pair\\\"\\n.text"

static const char eq_pair_head[] = "typedef unsigned long ul; struct S { char a; long b; int c; }; struct B { char a; unsigned b : 4; char c; }; struct T { long x[3]; };\n"
                                   "extern int ext_i(int); extern void ext_v(void); extern int ext_a(void); extern void ext_c(signed char); extern void ext_p(int*); extern void ext_s(const char*);\n"
                                   "extern int ext_n(const char*, ...); extern void ext_two(int, int); const char shared_text[5] = \"pair\"; struct P { long a; long b; }; extern void ext_pair(struct P, int); extern void ext_three(int, int, int); extern int ext_g, ext_h; extern void ext_stop(void) __attribute__((noreturn)); struct E { struct T* p; long n; };\n"
                                   "#define EQ_EIGHT(m, n) m(n##0) m(n##1) m(n##2) m(n##3) m(n##4) m(n##5) m(n##6) m(n##7)\n"
                                   "#define EQ_48(m, n) EQ_EIGHT(m, n##0) EQ_EIGHT(m, n##1) EQ_EIGHT(m, n##2) EQ_EIGHT(m, n##3) EQ_EIGHT(m, n##4) EQ_EIGHT(m, n##5)\n"
                                   "#define EQ_STEP(n) static int n(int x) { return ext_i(x + 1); }\n#define EQ_CALL(n) x = n(x);\n#define EQ_INLINED(n) x = ext_i(x + 1);\n"
                                   "#define EQ_OWN(n) static int n; n += x;\n";

static const EqPair eq_pairs[] = {
    // Memory: which stores and loads may change places, and which bytes are touched.
    { "stores", '=', "void stores(int* p) { p[0] = 1; p[1] = 2; }", "void stores(int* p) { p[1] = 2; p[0] = 1; }" },
    { "stores_alias", '!', "void stores_alias(int* p, int* q) { *p = 1; *q = 2; }", "void stores_alias(int* p, int* q) { *q = 2; *p = 1; }" },
    { "forward", '=', "int forward(int* p, int x) { *p = x; return *p; }", "int forward(int* p, int x) { *p = x; return x; }" },
    { "forward_alias", 'o', "int forward_alias(int* p, int* q) { *p = 1; *q = 2; return *p; }", "int forward_alias(int* p, int* q) { *p = 1; *q = 2; return 1; }" },
    { "index", '=', "int index(int* p, int i, int x) { p[i] = x; int* q = p + 1; return q[i - 1]; }", "int index(int* p, int i, int x) { p[i] = x; return x; }" },
    { "wide_read", '!', "int wide_read(char* p) { return p[0]; }", BUSTER_EQ_ASM("wide_read", "movl (%rdi), %eax\\n movsbl %al, %eax\\n retq") },
    { "early_read", '!', "int early_read(int* p) { return p ? *p : 0; }", BUSTER_EQ_ASM("early_read", "xorl %eax, %eax\\n testq %rdi, %rdi\\n cmovnel (%rdi), %eax\\n retq") },
    { "wrong_store", '!', "void wrong_store(int* p, int x) { p[3] = x; }", "void wrong_store(int* p, int x) { p[4] = x; }" },
    { "copy", '=', "void copy(struct S* a) { struct S b = *a; ext_p((int*)&b); }", "void copy(struct S* a) { struct S b; __builtin_memcpy(&b, a, sizeof(b)); ext_p((int*)&b); }" },
    { "copy_pieces", 'c', "void copy_pieces(struct S* a, struct S* b) { *a = *b; }", "void copy_pieces(struct S* a, struct S* b) { __builtin_memmove(a, b, sizeof(*a)); }" },
    { "copy_short", '!', "void copy_short(struct S* a, struct S* b) { *a = *b; }", "void copy_short(struct S* a, struct S* b) { a->a = b->a; a->b = b->b; }" },
    { "bit_field", 'w', "void bit_field(struct B* p, unsigned v) { p->b = v; }", BUSTER_EQ_ASM("bit_field", "movl (%rdi), %eax\\n andl $0xfffff0ff, %eax\\n andl $15, %esi\\n shll $8, %esi\\n orl %esi, %eax\\n movl %eax, (%rdi)\\n retq") },
    { "bit_field_bad", '!', "void bit_field_bad(struct B* p, unsigned v) { p->b = v; }", BUSTER_EQ_ASM("bit_field_bad", "movl (%rdi), %eax\\n andl $0xff0ff, %eax\\n andl $15, %esi\\n shll $8, %esi\\n orl %esi, %eax\\n movl %eax, (%rdi)\\n retq") },
    { "local", '=', "int local(void) { int a[2] = { 1, 2 }; ext_p(a); return a[0]; }", "int local(void) { int a[2]; a[1] = 2; a[0] = 1; ext_p(a); return a[0]; }" },
    { "local_bad", '!', "int local_bad(void) { int a[2] = { 1, 2 }; ext_p(a); return a[0]; }", "int local_bad(void) { int a[2] = { 1, 3 }; ext_p(a); return a[0]; }" },
    { "local_copy", '=', "void local_copy(unsigned char* r) { int a[2] = { 1, r[2] }; ext_p(a); }", "void local_copy(unsigned char* r) { int x = r[2]; int a[2] = { 1, x }; ext_p(a); }" },
    { "local_copy_bad", '!', "void local_copy_bad(unsigned char* r) { int a[2] = { 1, r[2] }; ext_p(a); }", "void local_copy_bad(unsigned char* r) { int a[2] = { 1, r[2] != 0 }; ext_p(a); }" },
    { "local_unset", '=', "void local_unset(int x) { int a[2]; a[0] = x; ext_p(a); }", "void local_unset(int x) { int a[2]; a[0] = x; a[1] = x; ext_p(a); }" },
    { "local_known", '=', "int local_known(int x) { int a[4]; a[x & 3] = x; return x == 2 ? a[2] : 0; }", "int local_known(int x) { return x == 2 ? 2 : 0; }" },
    { "local_known_bad", '!', "int local_known_bad(int x) { int a[4]; a[x & 3] = x; return x == 2 ? a[2] : 0; }", "int local_known_bad(int x) { return x == 2 ? 3 : 0; }" },
    { "local_aligned", '=', "int local_aligned(int x) { _Alignas(64) int a[16]; a[x & 15] = x; return x == 1 ? (int)((ul)a & 63) + a[1] : 3; }", "int local_aligned(int x) { return x == 1 ? 1 : 3; }" },
    { "local_aligned_bad", '!', "int local_aligned_bad(int x) { _Alignas(64) int a[16]; a[x & 15] = x; return x == 1 ? (int)((ul)a & 63) + a[1] : 3; }", "int local_aligned_bad(int x) { return x == 1 ? 2 : 3; }" },
    { "frame_aligned", '=', "void frame_aligned(int x) { int k = x; _Alignas(64) int a[4]; a[1] = k; ext_p((int*)a); ext_p(&k); }", "void frame_aligned(int x) { _Alignas(64) int a[4]; int k = x; a[1] = k; ext_p((int*)a); ext_p(&k); }" },
    { "fewer_locals", '=', "int fewer_locals(int x, int y) { char a[4] = { 1, 2, 3, 4 }; char b[4] = { 5, 6, 7, 8 }; a[x & 3] = 9; b[y & 3] = 1; return b[x & 3]; }", "int fewer_locals(int x, int y) { char b[4] = { 5, 6, 7, 8 }; b[y & 3] = 1; return b[x & 3]; }" },
    { "fewer_at_call", '=', "int fewer_at_call(int x, int y) { char a[4] = { 1, 2, 3, 4 }; char b[4] = { 5, 6, 7, 8 }; a[x & 3] = 9; b[y & 3] = 1; ext_v(); return b[x & 3]; }", "int fewer_at_call(int x, int y) { char b[4] = { 5, 6, 7, 8 }; b[y & 3] = 1; ext_v(); return b[x & 3]; }" },
    { "fewer_locals_bad", '!', "int fewer_locals_bad(int x, int y) { char a[4] = { 1, 2, 3, 4 }; char b[4] = { 5, 6, 7, 8 }; a[x & 3] = 9; b[y & 3] = 1; return b[3]; }", "int fewer_locals_bad(int x, int y) { char b[4] = { 5, 6, 7, 9 }; b[y & 3] = 1; return b[3]; }" },
    // Each local asks for what its declaration says, also beside others of its size, and clang's own copy of a vector for nothing.
    { "local_lane", '=', "long local_lane(int i) { struct LV { char c; long v __attribute__((vector_size(16), aligned(1))); } m = { 1, { 2, 3 } }; return m.v[i & 1]; }",
      BUSTER_EQ_ASM("local_lane", "andl $1, %edi\\n movq $2, -23(%rsp)\\n movq $3, -15(%rsp)\\n movq -23(%rsp,%rdi,8), %rax\\n retq") },
    { "same_size", '=', "struct C16 { char x[16]; }; void same_size(void) { _Alignas(16) struct C16 a; struct C16 b; a.x[0] = 1; b.x[0] = 2; ext_p((int*)&a); ext_p((int*)&b); }",
      BUSTER_EQ_ASM("same_size", "subq $40, %rsp\\n movb $1, (%rsp)\\n movb $2, 19(%rsp)\\n movq %rsp, %rdi\\n callq ext_p\\n leaq 19(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "same_size_bad", '!', "struct D16 { char x[16]; }; void same_size_bad(void) { _Alignas(16) struct D16 a; struct D16 b; a.x[0] = 1; b.x[0] = 2; ext_p((int*)&a); ext_p((int*)&b); }",
      BUSTER_EQ_ASM("same_size_bad", "subq $40, %rsp\\n movb $1, 3(%rsp)\\n movb $2, 19(%rsp)\\n leaq 3(%rsp), %rdi\\n callq ext_p\\n leaq 19(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "same_size_many", '=', "long same_size_many(long v, long w) { _Alignas(16) long a; long b; a = v; b = w; ext_p((int*)&b); ext_p((int*)&a); return v / w + a * b; }",
      "long same_size_many(long v, long w) { long b; _Alignas(16) long a; a = v; b = w; ext_p((int*)&b); ext_p((int*)&a); return v / w + a * b; }" },
    { "same_size_many_bad", '!', "long same_size_many_bad(long v, long w) { _Alignas(16) long a; long b; a = v; b = w; ext_p((int*)&b); ext_p((int*)&a); return v / w + a * b; }",
      "long same_size_many_bad(long v, long w) { struct { long a, unused; } s; long b; s.a = v; b = w; ext_p((int*)&b); ext_p((int*)&s.a); return v / w + s.a * b; }" },
    // clang aligns each of these arrays to 16. Ours has it at 8, which is right unless the source asks for more: for the variable, for a name of its type, or
    // for a member of its elements. What a pointer in it leads to doesn't count.
    { "array_usual", '=', "void array_usual(void) { char a[16]; a[0] = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_usual", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_asks_bad", '!', "void array_asks_bad(void) { _Alignas(16) char a[16]; a[0] = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_asks_bad", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_asks_less", '=', "void array_asks_less(void) { __attribute__((aligned(8))) char a[16]; a[0] = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_asks_less", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_name", '=', "typedef char AO[16] __attribute__((aligned(16))); void array_name(void) { AO a; a[0] = 1; ext_p((int*)a); }",
      BUSTER_EQ_ASM("array_name", "subq $40, %rsp\\n movb $1, 16(%rsp)\\n leaq 16(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_name_bad", '?', "typedef char AN[16] __attribute__((aligned(16))); void array_name_bad(void) { AN a; a[0] = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_name_bad", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_member_bad", '?', "struct AM { _Alignas(16) char x; }; void array_member_bad(void) { struct AM a[1]; a[0].x = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_member_bad", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_literal_bad", '?', "typedef char AL[16] __attribute__((aligned(16))); void array_literal_bad(void) { ext_p((int*)(AL){ 1 }); }", // which has no name
      BUSTER_EQ_ASM("array_literal_bad", "subq $40, %rsp\\n movq $1, 8(%rsp)\\n movq $0, 16(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "array_pointer", '=', "struct AP { _Alignas(16) char x; }; void array_pointer(void) { struct AP* a[2]; *(char*)a = 1; ext_p((int*)a); }", BUSTER_EQ_ASM("array_pointer", "subq $40, %rsp\\n movb $1, 8(%rsp)\\n leaq 8(%rsp), %rdi\\n callq ext_p\\n addq $40, %rsp\\n retq") },
    { "argument_aligned", '=', "int argument_aligned(struct T t) { ext_p((int*)&t); return (int)t.x[0]; }", "int argument_aligned(struct T t) { struct T u = t; ext_p((int*)&u); return (int)u.x[0]; }" },
    { "undefined_part", '=', "int undefined_part(int x) { int a; int m = -(x & 1); return (a & m) | (x & ~m); }", "int undefined_part(int x) { return (x & 1) != 0 ? 77 : x; }" },
    { "undefined_part_bad", '!', "int undefined_part_bad(int x) { int a; int m = -(x & 1); return (a & m) | (x & ~m); }", "int undefined_part_bad(int x) { return (x & 1) != 0 ? 77 : x + 2; }" },
    { "call_aligned_bad", '!', "struct U { _Alignas(32) long x[4]; }; extern void ext_u(struct U); void call_aligned_bad(long v) { struct U u = { { v, 2, 3, 4 } }; ext_u(u); }", "struct U { long x[4]; }; extern void ext_u(struct U); void call_aligned_bad(long v) { struct U u = { { v, 2, 3, 4 } }; ext_u(u); }" },
    { "variadic_bad", '!', "int variadic_bad(void) { const char* s = \"%d\"; return ext_n(s, 1); }", "int variadic_bad(void) { const char* s = \"%d\"; return ((int (*)(const char*, int))ext_n)(s, 1); }" },
    { "two_aligned_bad", '!', "void two_aligned_bad(void) { _Alignas(32) long a[4]; _Alignas(64) long b[4]; ext_p((int*)a); ext_p((int*)b); }", "void two_aligned_bad(void) { _Alignas(32) long a[4]; _Alignas(32) long b[4]; ext_p((int*)a); ext_p((int*)b); }" },
    { "frame_aligned_bad", '!', "void frame_aligned_bad(int x) { _Alignas(32) int a[8]; a[1] = x; ext_p(a); }", "void frame_aligned_bad(int x) { int a[8]; a[1] = x; ext_p(a); }" },
    { "local_kept", 'o', "int local_kept(void) { int a = 1; ext_p(&a); return a; }", "int local_kept(void) { int a = 1; ext_p(&a); return 1; }" },
    // The body of a function that clang's code calls, in ours. Its locals' places may serve again once it has returned, but not before.
    { "reused", '=', "static int in_reused(int x) { int a = x; ext_p(&a); return a; } int reused(int x) { return in_reused(x) * 3 + in_reused(x + 1); }", "int reused(int x) { int a = x; ext_p(&a); int b = a * 3; a = x + 1; ext_p(&a); return b + a; }" },
    { "reused_unset", '!', "static int in_unset(int x) { int a = x; ext_p(&a); return a; } int reused_unset(int x) { return in_unset(x) * 3 + in_unset(x + 1); }", "int reused_unset(int x) { int a = x; ext_p(&a); int b = a * 3; ext_p(&a); return b + a; }" },
    { "reused_twice", '=', "static int in_twice(int x) { int a = x; ext_p(&a); ext_p(&a); return a; } int reused_twice(int x) { return in_twice(x) * 3 + in_twice(x + 1); }", "int reused_twice(int x) { int a = x; ext_p(&a); ext_p(&a); int b = a * 3; a = x + 1; ext_p(&a); ext_p(&a); return b + a; }" },
    { "reused_alive", '!', "int reused_alive(int x) { int a = x, b = 2; ext_p(&a); ext_p(&b); return a + b; }", "int reused_alive(int x) { int a = x; ext_p(&a); int b = a; a = 2; ext_p(&a); return b + a; }" },
    { "reused_kept", '=', "static int in_kept(int x) { int a = x; ext_p(&a); return a; } int reused_kept(int x) { int b = in_kept(x); return ext_a() + b + x * 5; }", "int reused_kept(int x) { volatile int a = x; ext_p((int*)&a); int b = a; a = x * 5; int c = ext_a(); return c + b + a; }" },
    { "reused_address", '=', "static int in_address(int x) { int a = x; int* p[2] = { &a, &a }; ext_p((int*)p); return *p[1]; } int reused_address(int x) { return in_address(x) * 3 + in_address(x + 1); }", "int reused_address(int x) { int a = x; int* p[2] = { &a, &a }; ext_p((int*)p); int b = *p[1] * 3; a = x + 1; p[0] = &a; p[1] = &a; ext_p((int*)p); return b + *p[1]; }" },
    { "reused_atomic", '=', "static int in_atomic(int x) { int a = x; __atomic_fetch_add(&a, 1, 5); ext_p(&a); return a; } int reused_atomic(int x) { return in_atomic(x) * 3 + in_atomic(x + 1); }", "int reused_atomic(int x) { int a = x; __atomic_fetch_add(&a, 1, 5); ext_p(&a); int b = a * 3; a = x + 1; __atomic_fetch_add(&a, 1, 5); ext_p(&a); return b + a; }" },
    { "reused_overlap", '=', "static int in_overlap(int x, int y) { int a[2]; *(volatile int*)a = x; *(volatile int*)((char*)a + 2) = y; ext_p(a); return a[1]; } int reused_overlap(int x, int y) { return in_overlap(x, y) * 3 + in_overlap(y, x); }", "int reused_overlap(int x, int y) { int a[2]; *(volatile int*)a = x; *(volatile int*)((char*)a + 2) = y; ext_p(a); int b = a[1] * 3; *(volatile int*)a = y; *(volatile int*)((char*)a + 2) = x; ext_p(a); return b + a[1]; }" },
    { "reused_stored", '=', "extern int* ext_w(int*); static void in_stored(int x) { int a = x; int* q = ext_w(&a); *q = 7; } void reused_stored(int x) { in_stored(x); in_stored(x + 1); }", "extern int* ext_w(int*); void reused_stored(int x) { int a = x; int* q = ext_w(&a); *q = 7; a = x + 1; q = ext_w(&a); *q = 7; }" },
    { "reused_held", '=', "extern void ext_w2(int*, int*); static int in_held(int x) { int a = x; int* volatile p = &a; ext_w2((int*)&p, p); return a; } int reused_held(int x) { return in_held(x) * 3 + in_held(x + 1); }", "extern void ext_w2(int*, int*); int reused_held(int x) { int a = x; int* volatile p = &a; ext_w2((int*)&p, p); int b = a * 3; a = x + 1; p = &a; ext_w2((int*)&p, p); return b + a; }" },
    { "reused_index", '=', "static int in_index(int x, int i) { int a[4] = { x, 1, 2, 3 }; ext_p(a); return a[i & 3]; } int reused_index(int x, int i) { return in_index(x, i) * 3 + in_index(x + 1, i); }", "int reused_index(int x, int i) { int a[4] = { x, 1, 2, 3 }; int* p = &a[i & 3]; ext_p(a); int b = *p * 3; a[0] = x + 1; a[1] = 1; a[2] = 2; a[3] = 3; ext_p(a); return b + *p; }" },
    // What is read or written through a pointer isn't in a local that was gone by then, but it may be in any other.
    { "elsewhere", '3', "struct N { struct N* next; struct E s; }; static long in_elsewhere(struct E a) { ext_p((int*)&a); return a.n; } long elsewhere(struct N* n) { long r = 0; for (; n; n = n->next) { r += in_elsewhere(n->s); } return r; }", "struct N { struct N* next; struct E s; }; long elsewhere(struct N* n) { long r = 0; for (; n; n = n->next) { volatile struct E a; a.p = *(struct T* volatile*)&n->s.p; a.n = *(volatile long*)&n->s.n; ext_p((int*)&a); r += a.n; } return r; }" },
    { "elsewhere_early", 'o', "extern int* ext_w(int*); static int in_early(int x) { int a = x; int* p = ext_w(&a); return *p; } int elsewhere_early(int x) { int b = in_early(x); return b * 3 + in_early(5); }", "extern int* ext_w(int*); int elsewhere_early(int x) { int a = x; int* p = ext_w(&a); a = 5; int b = *(volatile int*)p; p = ext_w(&a); return b * 3 + *p; }" },
    { "elsewhere_late", '?', "extern int* ext_w(int*); static void in_late(int x) { int a = x; int* p = ext_w(&a); *p = 7; } void elsewhere_late(int x) { in_late(x); in_late(5); }", "extern int* ext_w(int*); void elsewhere_late(int x) { int a = x; int* p = ext_w(&a); a = 5; *(volatile int*)p = 7; p = ext_w(&a); *p = 7; }" },
    { "elsewhere_part", 'o', "extern int* ext_w(int*); static int in_part(int x, int** q) { int a = x; *q = ext_w(&a); return (*q)[1]; } int elsewhere_part(int x) { int* q; int b = in_part(x, &q); int c = q[0]; in_part(5, &q); return b ^ c; }", "extern int* ext_w(int*); int elsewhere_part(int x) { int a = x; int* q = ext_w(&a); a = 5; long b = *(volatile long*)q; q = ext_w(&a); *(volatile int*)(q + 1); return (int)(b >> 32) ^ (int)b; }" },
    { "elsewhere_path", 'o', "extern int* ext_w(int*); static int in_path(int x, int** q, int k) { int a = x; *q = ext_w(&a); return k ? **q : 0; } int elsewhere_path(int x, int k) { int* q; int b = in_path(x, &q, k); if (!k) { b = *q; } in_path(5, &q, 0); return b; }", "extern int* ext_w(int*); int elsewhere_path(int x, int k) { int a = x; int* q = ext_w(&a); a = 5; int b = *(volatile int*)q; ext_w(&a); return b; }" },
    { "elsewhere_path2", 'o', "extern int* ext_w(int*); static int in_path2(int x, int** q, int k) { int a = x; *q = ext_w(&a); return k ? 0 : **q; } int elsewhere_path2(int x, int k) { int* q; int b = in_path2(x, &q, k); if (k) { b = *q; } in_path2(5, &q, 1); return b; }", "extern int* ext_w(int*); int elsewhere_path2(int x, int k) { int a = x; int* q = ext_w(&a); a = 5; int b = *(volatile int*)q; ext_w(&a); return b; }" },
    { "elsewhere_other", 'o', "static void in_other(int x) { int a = x; ext_p(&a); } int elsewhere_other(int x, int** p) { int b = 1; ext_p(&b); in_other(x); int* q = *p; b = 2; int c = *q; return c + b; }", "int elsewhere_other(int x, int** p) { int b = 1; ext_p(&b); int a = x; ext_p(&a); int* q = *p; int c = *q; return c + 2; }" },
    { "unset", '!', "int unset(int x) { int v = 3; if (x) { v = ext_a(); } return v; }", BUSTER_EQ_ASM("unset", "pushq %rax\\n testl %edi, %edi\\n je 1f\\n callq ext_a\\n movl %eax, 4(%rsp)\\n 1: movl 4(%rsp), %eax\\n popq %rcx\\n retq") },
    // Calls: which ones, in which order, with what, and what they leave.
    { "calls", '!', "void calls(int x) { ext_i(x); ext_v(); }", "void calls(int x) { ext_v(); ext_i(x); }" },
    { "call_missing", '!', "int call_missing(int x) { ext_i(x); return 0; }", "int call_missing(int x) { return 0; }" },
    { "call_extra", '!', "int call_extra(int x) { return 0; }", "int call_extra(int x) { ext_i(x); return 0; }" },
    { "call_argument", '!', "int call_argument(int x) { return ext_i(x); }", "int call_argument(int x) { return ext_i(x + 1) + 0; }" },
    { "call_string", '!', "void call_string(void) { ext_s(\"abc\"); }", "void call_string(void) { ext_s(\"abd\"); ext_n(\"\"); }" },
    { "call_extend", '!', "void call_extend(int x) { ext_c(x); }", BUSTER_EQ_ASM("call_extend", "pushq %rax\\n callq ext_c\\n popq %rcx\\n retq") },
    { "call_vectors", '!', "int call_vectors(double x) { return ext_n(\"%g\", x); }", BUSTER_EQ_ASM("call_vectors", "pushq %rax\\n leaq 2f(%rip), %rdi\\n xorl %eax, %eax\\n callq ext_n\\n popq %rcx\\n retq\\n .section .rodata.str1.1,\\\"aMS\\\",@progbits,1\\n 2: .asciz \\\"%g\\\"\\n .text") },
    { "call_memory", 'o', "int call_memory(int* p) { int a = *p; ext_v(); return a + *p; }", "int call_memory(int* p) { int a = *p; ext_v(); return a + a; }" },
    { "call_order", 'c', "int call_order(void) { return ext_g + ext_a(); }", "int call_order(void) { int a = ext_a(); return ext_g + a; }" },
    { "call_inline", '=', "static int twice(int x) { return ext_i(x) + ext_i(x); } int call_inline(int x) { return twice(x + 1); }", "int call_inline(int x) { x += 1; int a = ext_i(x); return a + ext_i(x); }" },
    // As many functions as the list of those to follow has room for, and one more. A difference before that still counts.
    { "many", '=', "EQ_48(EQ_STEP, many_) int many(int x) { EQ_48(EQ_CALL, many_) return x; }", "int many(int x) { EQ_48(EQ_INLINED, many_) return x; }" },
    { "too_many", 'n', "EQ_48(EQ_STEP, more_) EQ_STEP(more_x) int too_many(int x) { EQ_48(EQ_CALL, more_) EQ_CALL(more_x) return x; }", "int too_many(int x) { EQ_48(EQ_INLINED, more_) EQ_INLINED(more_x) return x; }" },
    { "too_many_bad", '!', "EQ_48(EQ_STEP, bad_) EQ_STEP(bad_x) int too_many_bad(int x) { EQ_48(EQ_CALL, bad_) EQ_CALL(bad_x) return x; }", "int too_many_bad(int x) { x++; EQ_48(EQ_INLINED, bad_) EQ_INLINED(bad_x) return x; }" },
    // The same where one is called in both codes, and gets another argument, or in ours less often.
    { "many_argument", '!', "EQ_48(EQ_STEP, argument_) __attribute__((noinline)) EQ_STEP(argument_x) int many_argument(int x) { EQ_48(EQ_CALL, argument_) EQ_CALL(argument_x) return x; }", "__attribute__((noinline)) EQ_STEP(argument_x) int many_argument(int x) { EQ_48(EQ_INLINED, argument_) return argument_x(x + 1); }" },
    { "many_calls", 'n', "EQ_48(EQ_STEP, calls_) __attribute__((noinline)) EQ_STEP(calls_x) int many_calls(int x) { EQ_48(EQ_CALL, calls_) EQ_CALL(calls_x) x *= 3; EQ_CALL(calls_x) return x; }", "__attribute__((noinline)) EQ_STEP(calls_x) int many_calls(int x) { EQ_48(EQ_INLINED, calls_) EQ_INLINED(calls_x) x *= 3; return calls_x(x); }" },
    { "call_either", '=', "static int ce1(int x) { return x + 1; } static int ce2(int x) { return x - 1; } int call_either(int c, int x) { return (c ? ce1 : ce2)(x); }", "int call_either(int c, int x) { return c ? x + 1 : x - 1; }" },
    { "call_either_bad", '!', "static int cb1(int x) { return x + 1; } static int cb2(int x) { return x - 1; } int call_either_bad(int c, int x) { return (c ? cb1 : cb2)(x); }", "int call_either_bad(int c, int x) { return c ? x - 1 : x + 1; }" },
    { "call_stop", '=', "int call_stop(int x) { if (x) { ext_stop(); } return 5; }", "int call_stop(int x) { if (x) { ext_stop(); } return 5; }" },
    { "exact_product", '=', "struct E exact_product(struct T* a, struct T* b) { struct E e = { a, b - a }; return e; }", "struct E exact_product(struct T* a, struct T* b) { long n = b - a; struct E e = { a, n }; return e; }" },
    { "inexact_bad", '!', "long inexact_bad(struct T* a, struct T* b, long c) { return b - a + c / 24; }", "long inexact_bad(struct T* a, struct T* b, long c) { return b - a + (struct T*)c - (struct T*)0; }" },
    { "exact_mixed_bad", '?', "struct E exact_mixed_bad(struct T* a, struct T* b, long c) { struct E e = { a, b - a + c / 24 }; return e; }", "struct E exact_mixed_bad(struct T* a, struct T* b, long c) { struct E e = { a, b - a + ((struct T*)c - (struct T*)0) }; return e; }" },
    { "divide_late_bad", '!', "int divide_late_bad(struct B* p, int a, int b, int c, int d) { return d + (c + (b + (a / (p->b - 1)))); }", "int divide_late_bad(struct B* p, int a, int b, int c, int d) { return d + (c + (b + (int)((unsigned)a / (p->b - 1u)))); }" },
    { "try_again", '3', "int try_again(int* p, int x) { int e = *p; while (!__atomic_compare_exchange_n(p, &e, e ^ x, 0, 5, 5)) { } return e; }", "int try_again(int* p, int x) { int e; do { e = *p; } while (!__sync_bool_compare_and_swap(p, e, e ^ x)); return e; }" },
    { "read_again_bad", '!', "int read_again_bad(int* p, int x) { int e = 5; return __atomic_compare_exchange_n(p, &e, x, 0, 5, 5) ? 1 : e; }", "int read_again_bad(int* p, int x) { return __sync_bool_compare_and_swap(p, 5, x) ? 1 : *p; }" },
    // Only a failure stores to `*expected` (#6259).
    { "exchanged", '=', "long exchanged(long* p, long* e, long d, long x) { long a = x; long r = a++ * 3 + __atomic_compare_exchange_n(p, e++, d, 0, 5, 5); return r + a + *e; }", "long exchanged(long* p, long* e, long d, long x) { long was = *e; long old = __sync_val_compare_and_swap(p, was, d); if (old != was) { *e = old; } return x * 3 + (old == was) + x + 1 + e[1]; }" },
    { "exchanged_late_bad", '!', "long exchanged_late_bad(long* p, long* e, long d, long x) { long a = x; long r = a++ * 3 + __atomic_compare_exchange_n(p, e++, d, 0, 5, 5); return r + a + *e; }", "long exchanged_late_bad(long* p, long* e, long d, long x) { long was = *e; long old = __sync_val_compare_and_swap(p, was, d); *e = old; return x * 3 + (old == was) + x + 1 + e[1]; }" },
    { "added_again_bad", '!', "int added_again_bad(int* p, int x) { return __atomic_fetch_add(p, x, 5); }", "int added_again_bad(int* p, int x) { __atomic_fetch_add(p, x, 5); return *p - x; }" },
    { "fence", '!', "void fence(int* p) { p[0] = 1; __sync_synchronize(); p[1] = 1; }", "void fence(int* p) { p[0] = 1; p[1] = 1; }" },
    { "fence_own", '=', "long fence_own(long* p, long x) { volatile long v = x; *p = x; __sync_synchronize(); return v + *p; }", "long fence_own(long* p, long x) { volatile long v; *p = x; __atomic_store_n(&v, x, 5); return v + *p; }" },
    { "fence_own_bad", '!', "long fence_own_bad(long* p, long x) { volatile long v = x; *p = x; __sync_synchronize(); return v + *p; }", "long fence_own_bad(long* p, long x) { volatile long v; __atomic_store_n(&v, x, 5); *p = x; return v + *p; }" },
    { "fence_of_own", '=', "long fence_of_own(long* p, long x) { volatile long v; *p = x; __atomic_store_n(&v, x, 5); return v + *p; }", "long fence_of_own(long* p, long x) { volatile long v = x; *p = x; __sync_synchronize(); return v + *p; }" },
    { "fence_of_own_bad", '!', "long fence_of_own_bad(long* p, long x) { volatile long v; *p = x; __atomic_store_n(&v, x, 5); return v + *p; }", "long fence_of_own_bad(long* p, long x) { volatile long v = x; __sync_synchronize(); *p = x; return v + *p; }" },
    { "fence_of_own_lost_bad", '!', "long fence_of_own_lost_bad(long* p, long x) { volatile long v; *p = x; __atomic_store_n(&v, x, 5); p[1] = x; return v; }", "long fence_of_own_lost_bad(long* p, long x) { *p = x; p[1] = x; return x; }" },
    { "fence_more", '=', "long fence_more(long* p, long x) { volatile long v = x; *p = x; return v; }", "long fence_more(long* p, long x) { volatile long v; *p = x; __atomic_store_n(&v, x, 5); return v; }" },
    // The calling convention.
    { "kept", '!', "int kept(int x) { return x; }", BUSTER_EQ_ASM("kept", "xorl %ebx, %ebx\\n movl %edi, %eax\\n retq") },
    { "result_upper", '!', "long result_upper(int x) { return x; }", BUSTER_EQ_ASM("result_upper", "movl %edi, %eax\\n retq") },
    { "result_garbage", '=', "int result_garbage(int x) { return x; }", BUSTER_EQ_ASM("result_garbage", "movq %rdi, %rax\\n retq") },
    { "argument_upper", '!', "long argument_upper(int x) { return x; }", BUSTER_EQ_ASM("argument_upper", "movq %rdi, %rax\\n retq") },
    { "result_address", '!', "struct T result_address(long a) { struct T t = { { a, a, a } }; return t; }", BUSTER_EQ_ASM("result_address", "movq %rsi, (%rdi)\\n movq %rsi, 8(%rdi)\\n movq %rsi, 16(%rdi)\\n retq") },
    { "result_bool", '=', "int result_bool(_Bool b) { return b ? 7 : 3; }", BUSTER_EQ_ASM("result_bool", "movzbl %dil, %eax\\n leal 3(,%rax,4), %eax\\n retq") },
    { "stack", '!', "long stack(long a, long b, long c, long d, long e, long f, long g, long h) { return g; }", "long stack(long a, long b, long c, long d, long e, long f, long g, long h) { return h; }" },
    // Numbers.
    { "divide", '=', "unsigned divide(unsigned x) { return x / 8; }", "unsigned divide(unsigned x) { return x >> 3; }" },
    { "divide_signed", '!', "int divide_signed(int x) { return x / 8; }", "int divide_signed(int x) { return x >> 3; }" },
    { "divide_rounded", '=', "int divide_rounded(int x) { return x / 8; }", "int divide_rounded(int x) { return (x + ((x >> 31) & 7)) >> 3; }" },
    { "multiply", '=', "long multiply(long a, long b) { return a * b * 24; }", "long multiply(long a, long b) { return (b * 24) * a; }" },
    { "below", '!', "int below(int a, int b) { return a < b; }", "int below(int a, int b) { return a <= b; }" },
    { "below_unsigned", '!', "int below_unsigned(int a, int b) { return a < b; }", "int below_unsigned(int a, int b) { return (unsigned)a < (unsigned)b; }" },
    { "below_swapped", '=', "int below_swapped(long a, long b) { return a < b; }", "int below_swapped(long a, long b) { return !(b <= a); }" },
    { "one_value", '!', "int one_value(int x) { return x; }", "int one_value(int x) { return x == 123456789 ? 1 : x; }" },
    { "overflow", '=', "int overflow(int a) { return a + 1 > a; }", "int overflow(int a) { return 1; }" },
    { "wraps", '!', "int wraps(unsigned a) { return a + 1 > a; }", "int wraps(unsigned a) { return 1; }" },
    { "least", '=', "int least(int a, int b) { return a < b ? a : b; }", "int least(int a, int b) { return b > a ? a : b; }" },
    { "bits", '=', "unsigned bits(unsigned x) { return ((x >> 8) & 255u) | ((x & 255u) << 8); }", "unsigned bits(unsigned x) { return (unsigned short)((unsigned short)x << 8 | (unsigned short)x >> 8); }" },
    { "float_sum", '=', "double float_sum(double a, double b) { return a + b; }", "double float_sum(double a, double b) { return b + a; }" },
    { "float_order", '!', "double float_order(double a, double b, double c) { return a + b + c; }", "double float_order(double a, double b, double c) { return a + (b + c); }" },
    { "float_nan", '!', "int float_nan(double a, double b) { return a < b; }", "int float_nan(double a, double b) { return !(a >= b); }" },
    { "float_zero", '!', "double float_zero(double a) { return a + 0.0; }", "double float_zero(double a) { return a; }" },
    // The bytes of a computed number that isn't one are open, so they are no example of a difference. Other numbers are.
    { "float_bytes", 'n', "extern float fb_from[2], fb_to[2]; void float_bytes(void) { fb_to[0] = (float)(double)fb_from[0]; fb_to[1] = (float)(double)fb_from[1]; }", "extern float fb_from[2], fb_to[2]; void float_bytes(void) { *(long*)fb_to = *(long*)fb_from; }" },
    { "float_bytes_bad", '!', "extern float fb_from[2], fb_to[2]; void float_bytes_bad(void) { fb_to[0] = (float)(double)fb_from[0]; fb_to[1] = (float)(double)fb_from[1]; }", "extern float fb_from[2], fb_to[2]; void float_bytes_bad(void) { *(long*)fb_to = *(long*)fb_from ^ 1; }" },
    { "float_bytes_nan", '!', "extern float fb_from[2], fb_to[2]; void float_bytes_nan(void) { float r = fb_from[0] + fb_from[1]; fb_to[0] = r; fb_to[1] = r; }", "extern float fb_from[2], fb_to[2]; void float_bytes_nan(void) { float r = fb_from[0] + fb_from[1]; union { float f[2]; long l; } u = { { r, r } }; if (r != r) { u.l = 0x3F8000003F800000; } *(long*)fb_to = u.l; }" },
    { "float_byte_nan", '!', "extern float fb_from[2]; void float_byte_nan(char* p) { float r = fb_from[0] + fb_from[1]; *p = ((char*)&r)[3]; }", "extern float fb_from[2]; void float_byte_nan(char* p) { float r = fb_from[0] + fb_from[1]; *p = r != r ? 0x3F : ((char*)&r)[3]; }" },
    // Infinity has a NaN's exponent, and is a number that C knows.
    { "float_lane_infinite", '!', "struct FLA { float a, b; }; struct FLA float_lane_infinite(float x, float y) { return (struct FLA){ x - y, 1 }; }",
      "struct FLA { float a, b; }; struct FLA float_lane_infinite(float x, float y) { float t = x - y; return (struct FLA){ t != t ? __builtin_inff() : t, 1 }; }" },
    { "float_lane_no_nan", '!', "struct FLB { float a, b; }; struct FLB float_lane_no_nan(float x, float y) { float t = x - y; return (struct FLB){ 1, t != t ? -__builtin_inff() : t }; }",
      "struct FLB { float a, b; }; struct FLB float_lane_no_nan(float x, float y) { return (struct FLB){ 1, x - y }; }" },
    { "float_lane_nan", 'n', "struct FLC { float a, b; }; struct FLC float_lane_nan(float x, float y) { return (struct FLC){ x - y, 1 }; }",
      "struct FLC { float a, b; }; struct FLC float_lane_nan(float x, float y) { float t = x - y; return (struct FLC){ t != t ? __builtin_nanf(\"5\") : t, 1 }; }" },
    { "float_half_nan", 'n', "int float_half_nan(double x, double y) { double t = x - y; return ((int*)&t)[1]; }",
      "int float_half_nan(double x, double y) { double t = x - y; t = t != t ? __builtin_nan(\"0x500000000\") : t; return ((int*)&t)[1]; }" },
    { "float_halves_infinite", '?', "void float_halves_infinite(double* p, double x, double y) { *p = x - y; }",
      "void float_halves_infinite(double* p, double x, double y) { double t = x - y; t = t != t ? __builtin_inf() : t; long v = *(long*)&t; ((int*)p)[1] = (int)(v >> 32); ((int*)p)[0] = (int)v; }" },
    { "float_choice", 'n', "extern float fb_from[2], fb_to[2]; void float_choice(int c) { fb_to[0] = fb_from[0]; }", BUSTER_EQ_ASM("float_choice", "cvtss2sd fb_from(%rip), %xmm0\\n cvtsd2ss %xmm0, %xmm0\\n movd %xmm0, %eax\\n testl %edi, %edi\\n cmovel fb_from(%rip), %eax\\n movl %eax, fb_to(%rip)\\n retq") },
    // Constants decide the bits that are left of these, so that the number taken off is 0. In the last two it is 0 or 255, and 2.
    { "known_xor", '=', "float known_xor(int i, float x) { return x; }", BUSTER_EQ_ASM("known_xor", "movb $1, %dil\\n xorl $1, %edi\\n movzbl %dil, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "known_logic", '=', "float known_logic(int i, float x) { return x; }", BUSTER_EQ_ASM("known_logic", "orl $0x1200, %edi\\n andl $0xff1200, %edi\\n xorl $0x1200, %edi\\n shrl $8, %edi\\n movzbl %dil, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "known_shift", '=', "float known_shift(int i, float x) { return x; }", BUSTER_EQ_ASM("known_shift", "orl $0xff00, %edi\\n shrl $8, %edi\\n xorl $0xff, %edi\\n movzbl %dil, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "known_cat", '=', "float known_cat(int i, float x) { return x; }", BUSTER_EQ_ASM("known_cat", "movl $0x12345600, %eax\\n movb %dil, %al\\n xorl $0x340000, %eax\\n shrl $16, %eax\\n movzbl %al, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "known_sign_bad", '!', "float known_sign_bad(int i, float x) { return x; }", BUSTER_EQ_ASM("known_sign_bad", "movsbl %dil, %edi\\n xorl $1, %edi\\n shrl $8, %edi\\n movzbl %dil, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "known_xor_bad", '!', "float known_xor_bad(int i, float x) { return x; }", BUSTER_EQ_ASM("known_xor_bad", "movb $1, %dil\\n xorl $3, %edi\\n movzbl %dil, %eax\\n cvtsi2ssl %eax, %xmm1\\n subss %xmm1, %xmm0\\n retq") },
    { "flags", '?', "int flags(unsigned a, unsigned b) { return a * b == 0; }", BUSTER_EQ_ASM("flags", "xorl %eax, %eax\\n imull %esi, %edi\\n sete %al\\n retq") },
    // Paths.
    { "loop", '3', "int loop(int* p, int n) { int s = 0; for (int i = 0; i < n; i += 1) { s += p[i]; } return s; }", "int loop(int* p, int n) { int s = 0; for (int* q = p; n > 0; n -= 1) { s += *q++; } return s; }" },
    { "loop_long", '!', "int loop_long(int* p, int n) { int s = 0; for (int i = 0; i < n; i += 1) { s += p[i]; } return s; }", "int loop_long(int* p, int n) { int s = 0; for (int i = 0; i <= n; i += 1) { s += p[i]; } return s; }" },
    { "loop_fixed", '=', "int loop_fixed(int* p) { int s = 0; for (int i = 0; i < 20; i += 1) { s += p[i]; } return s; }", "int loop_fixed(int* p) { int s = 0; for (int* q = p; q != p + 20; q += 1) { s += *q; } return s; }" },
    { "loop_fixed_bad", '!', "int loop_fixed_bad(int* p) { int s = 0; for (int i = 0; i < 20; i += 1) { s += p[i]; } return s; }", "int loop_fixed_bad(int* p) { int s = p[19]; for (int* q = p + 1; q != p + 20; q += 1) { s += *q; } return s; }" },
    { "loop_choices", '=', "int loop_choices(int* p, int n) { int s = 0; for (int i = 0; i < 7; i += 1) { if (p[i] == n) { s ^= i; } } return s; }", "int loop_choices(int* p, int n) { int s = 0; for (int i = 6; i >= 0; i -= 1) { s ^= p[i] == n ? i : 0; } return s; }" },
    { "loop_part", 'p', "int loop_part(int* p, int n) { int s = 0; if (n != 0) { for (int i = 0; i < 99; i += 1) { if (p[i] == n) { s += i; } } s *= 3; } return s; }", "int loop_part(int* p, int n) { int s = 0; if (n != 0) { for (int i = 0; i < 99; i += 1) { if (p[i] == n) { s += i; } } s *= 5; } return s; }" },
    { "loop_late", 'p', "int loop_late(int* p) { int i = 0; while (p[i] != 0) { i += 1; if (i == 13) { p[99] = 5; } } return i; }", "int loop_late(int* p) { int i = 0; while (p[i] != 0) { i += 1; if (i == 13) { p[99] = 6; } } return i; }" },
    { "loop_later", 'p', "int loop_later(int* p) { int i = 0; while (p[i] != 0) { i += 1; if (i == 20) { p[99] = 5; } } return i; }", "int loop_later(int* p) { int i = 0; while (p[i] != 0) { i += 1; if (i == 20) { p[99] = 6; } } return i; }" },
    { "loop_endless", '?', "void loop_endless(int* p) { for (;;) { ext_i(*p); } }", "void loop_endless(int* p) { for (;;) { ext_i(*p); } }" },
    { "loop_endless_bad", '!', "void loop_endless_bad(int* p) { for (;;) { ext_i(*p); } }", "void loop_endless_bad(int* p) { for (;;) { ext_i(*p + 1); } }" },
    { "loop_calls", 'p', "void loop_calls(int n) { if (n) { for (;;) { ext_v(); } } }", "void loop_calls(int n) { if (n) { for (;;) { ext_v(); } } }" },
    { "loop_always_bad", '!', "void loop_always_bad(int n) { for (int i = 0; i < 9; i += 1) { if (ext_i(i) > n) { ext_v(); } } }", "void loop_always_bad(int n) { for (int i = 0; i < 9; i += 1) { if (ext_i(i ^ 1) > n) { ext_v(); } } }" },
    { "loop_wraps", '?', "int loop_wraps(int* p, int n) { int s = 0; for (int i = 0; i < n; i += 1) { s += p[i]; } return s; }", BUSTER_EQ_ASM("loop_wraps", "xorl %eax, %eax\\n 1: subl $1, %esi\\n js 2f\\n movslq %esi, %rcx\\n addl (%rdi,%rcx,4), %eax\\n jmp 1b\\n 2: retq") },
    { "choice", '!', "int choice(int c) { switch (c) { case 1: return 5; case 2: return 7; case 9: return 11; default: return c & 3; } }", "int choice(int c) { switch (c) { case 1: return 5; case 2: return 7; case 8: return 11; default: return c & 3; } }" },
    { "trap", '!', "int trap(int x) { return x; }", "int trap(int x) { if (x == 77) { __builtin_trap(); } return x; }" },
    { "trap_missing", '!', "int trap_missing(int x) { if (x == 77) { __builtin_trap(); } return x; }", "int trap_missing(int x) { return x; }" },
    // A _Bool is 0 or 1, but a char that becomes one can be anything.
    { "atomic_bool", '=', "int atomic_bool(_Atomic _Bool* p) { return *p ? 3 : 5; }", "int atomic_bool(_Atomic unsigned char* p) { return *p & 1 ? 3 : 5; }" },
    { "atomic_bool_changes", '=', "_Bool atomic_bool_changes(_Atomic _Bool* p, _Bool x) { return __c11_atomic_exchange(p, x, 5); }", "_Bool atomic_bool_changes(_Atomic unsigned char* p, _Bool x) { return __c11_atomic_exchange(p, x, 5) & 1; }" },
    { "atomic_char", '!', "int atomic_char(_Atomic unsigned char* p) { return *p ? 3 : 5; }", "int atomic_char(_Atomic unsigned char* p) { return *p & 1 ? 3 : 5; }" },
    // An ordinary byte in a variable with the name that clang's IR has for the test of a _Bool, and one that is loaded beside a _Bool.
    { "atomic_char_named", '!', "int atomic_char_named(_Atomic unsigned char* p) { unsigned char loadedv = *p; return loadedv ? 3 : 5; }", "int atomic_char_named(_Atomic unsigned char* p) { unsigned char loadedv = *p; return loadedv & 1 ? 3 : 5; }" },
    { "atomic_both", '=', "int atomic_both(_Atomic _Bool* p, _Atomic unsigned char* q) { return (*p ? 1 : 0) + (*q ? 2 : 0); }", "int atomic_both(_Atomic unsigned char* p, _Atomic unsigned char* q) { int a = *p & 1; return a + (*q ? 2 : 0); }" },
    { "atomic_both_bad", '!', "int atomic_both_bad(_Atomic _Bool* p, _Atomic unsigned char* q) { return (*p ? 1 : 0) + (*q ? 2 : 0); }", "int atomic_both_bad(_Atomic _Bool* p, _Atomic unsigned char* q) { return (*p ? 1 : 0) + (*q & 1 ? 2 : 0); }" },
    { "atomic_char_one", '!', "int atomic_char_one(_Atomic unsigned char* p) { return *p == 1 ? 3 : 5; }", "int atomic_char_one(_Atomic unsigned char* p) { return *p & 1 ? 3 : 5; }" },
    // A store that keeps some bits of a byte, clears some and sets some.
    { "bits_set", '=', "void bits_set(unsigned* p) { *p = (*p & 0xFFFF0FFFu) | 0x5000u; }", "void bits_set(unsigned* p) { unsigned char* const q = (unsigned char*)p + 1; *q = (*q & 0x0F) | 0x50; }" },
    { "bits_set_bad", '!', "void bits_set_bad(unsigned* p) { *p = (*p & 0xFFFF0FFFu) | 0x5000u; }", "void bits_set_bad(unsigned* p) { *p &= 0xFFFF0FFFu; }" },
    { "bits_set_other", '!', "void bits_set_other(unsigned* p) { *p = (*p & 0xFFFF0FFFu) | 0x5000u; }", "void bits_set_other(unsigned* p) { *p = (*p & 0xFFFF0FFFu) | 0x4000u; }" },
    // At the operator, a _Bool is loaded and a byte that isn't one is used.
    { "atomic_or_bad", '!', "void atomic_or_bad(_Atomic _Bool* p, unsigned char v) { *p |= v; }", "void atomic_or_bad(_Atomic _Bool* p, unsigned char v) { *p |= v & 1; }" },
    { "atomic_char_bool", '!', "_Bool atomic_char_bool(_Atomic unsigned char* p) { return *p; }", "_Bool atomic_char_bool(_Atomic unsigned char* p) { return *p & 1; }" },
    // The stack.
    { "frame", '!', "long frame(long x) { long a[2] = { x, 1 }; ext_v(); return a[0]; }", BUSTER_EQ_ASM("frame", "pushq %rbp\\n movq %rsp, %rbp\\n movq %rdi, -8(%rbp)\\n callq ext_v\\n movq -8(%rbp), %rax\\n popq %rbp\\n retq") },
    { "red_zone", '=', "long red_zone(long x) { long a[2] = { x, 1 }; return a[0] + a[1]; }", BUSTER_EQ_ASM("red_zone", "movq %rdi, -8(%rsp)\\n movq $1, -120(%rsp)\\n movq -8(%rsp), %rax\\n addq -120(%rsp), %rax\\n retq") },
    { "below_red_zone", '!', "long below_red_zone(long x) { long a[2] = { x, 1 }; return a[0] + a[1]; }", BUSTER_EQ_ASM("below_red_zone", "movq %rdi, -8(%rsp)\\n movq $1, -136(%rsp)\\n movq -8(%rsp), %rax\\n addq -136(%rsp), %rax\\n retq") },
    { "stack_aligned", '!', "void stack_aligned(void) { ext_v(); ext_v(); }", BUSTER_EQ_ASM("stack_aligned", "callq ext_v\\n callq ext_v\\n retq") },
    { "vector_aligned", '!', "long vector_aligned(long x) { long a[2] = { x, 1 }; return a[0]; }", BUSTER_EQ_ASM("vector_aligned", "movq %rdi, %xmm0\\n movaps %xmm0, -16(%rsp)\\n movq -16(%rsp), %rax\\n retq") },
    { "vector_pointer", '!', "struct V { long a, b; }; void vector_pointer(struct V* p, struct V* q) { *p = *q; }", BUSTER_EQ_ASM("vector_pointer", "movaps (%rsi), %xmm0\\n movups %xmm0, (%rdi)\\n retq") },
    { "vector_known", '=', "typedef long W __attribute__((vector_size(16))); void vector_known(W* p, W* q) { *p = *q; }", BUSTER_EQ_ASM("vector_known", "movaps (%rsi), %xmm0\\n movaps %xmm0, (%rdi)\\n retq") },
    { "divide_unused", '!', "int divide_unused(int a, int b) { return a; }", BUSTER_EQ_ASM("divide_unused", "movl %edi, %eax\\n cltd\\n idivl %esi\\n movl %edi, %eax\\n retq") },
    { "divide_early", '!', "int divide_early(int a, int b) { return b ? a / b : 0; }", BUSTER_EQ_ASM("divide_early", "movl %edi, %eax\\n cltd\\n idivl %esi\\n testl %esi, %esi\\n cmovel %esi, %eax\\n retq") },
    { "divide_guarded", '=', "int divide_guarded(int a, int b) { return b ? a / b : 0; }", BUSTER_EQ_ASM("divide_guarded", "xorl %eax, %eax\\n testl %esi, %esi\\n je 1f\\n movl %edi, %eax\\n cltd\\n idivl %esi\\n 1: retq") },
    { "divide_overflow", '!', "long divide_overflow(int a, int b) { return b ? (long)a / b : 0; }", BUSTER_EQ_ASM("divide_overflow", "xorl %eax, %eax\\n testl %esi, %esi\\n je 1f\\n movl %edi, %eax\\n cltd\\n idivl %esi\\n cltq\\n 1: retq") },
    { "never", 'u', "int never(int x) { int z = 0; return x / z; }", "int never(int x) { return 3; }" },
    // Static objects.
    { "counter", '=', "int counter(void) { static int n = 3; n += 1; return n; }", "int counter(void) { static int n = 3; return ++n; }" },
    { "counter_first", 'd', "int counter_first(void) { static int m = 3; m += 1; return m; }", "int counter_first(void) { static int m = 4; return ++m; }" },
    { "counter_name", '!', "int counter_name(void) { static int n = 5; n += 1; return n; }", "int counter_name(void) { static int n = 6; return ++n; }" },
    // Those that our object has no name for, which are the places 1 and 2 in its data.
    { "statics", '=', "int statics(int x) { static int a = 5, b = 7; a += x; b += x + 1; return a - b; }", BUSTER_EQ_ASM("statics", "leal 1(%rdi), %ecx\\n addl %ecx, 2f(%rip)\\n addl %edi, 1f(%rip)\\n movl 1f(%rip), %eax\\n subl 2f(%rip), %eax\\n retq\\n .data\\n .long 99\\n 1: .long 5\\n 2: .long 7\\n .text") },
    { "statics_swapped", '!', "int statics_swapped(int x) { static int a = 5, b = 7; a += x; b += x + 1; return a - b; }", BUSTER_EQ_ASM("statics_swapped", "leal 1(%rdi), %ecx\\n addl %ecx, 2f(%rip)\\n addl %edi, 1f(%rip)\\n movl 2f(%rip), %eax\\n subl 1f(%rip), %eax\\n retq\\n .data\\n .long 99\\n 1: .long 5\\n 2: .long 7\\n .text") },
    { "statics_first", '!', "int statics_first(int x) { static int a = 5, b = 7; a += x; b += x + 1; return a - b; }", BUSTER_EQ_ASM("statics_first", "leal 1(%rdi), %ecx\\n addl %ecx, 2f(%rip)\\n addl %edi, 1f(%rip)\\n movl 1f(%rip), %eax\\n subl 2f(%rip), %eax\\n retq\\n .data\\n .long 99\\n 1: .long 5\\n 2: .long 8\\n .text") },
    { "static_inner", '=', "long static_inner(void) { static long v[3] = { 1, 2, 3 }; v[0] += 1; return v[0] * v[2]; }", BUSTER_EQ_ASM("static_inner", "movq 1f+16(%rip), %rax\\n incq 1f(%rip)\\n imulq 1f(%rip), %rax\\n retq\\n .data\\n .quad 1\\n 1: .quad 1, 2, 3\\n .text") },
    { "static_known", '=', "int static_known(int x) { static const int known = 6; static int own = 6; own += x; return own * 2 + known; }", BUSTER_EQ_ASM("static_known", "addl %edi, 2f(%rip)\\n movl 2f(%rip), %eax\\n addl %eax, %eax\\n addl 1f(%rip), %eax\\n retq\\n .data\\n 1: .long 6\\n 2: .long 6\\n .text") },
    { "static_changed", '!', "int static_changed(int x) { static const int fixed = 6; return fixed + x; }", BUSTER_EQ_ASM("static_changed", "movl 1f(%rip), %eax\\n addl %edi, %eax\\n movl %eax, 1f(%rip)\\n retq\\n .data\\n 1: .long 6\\n .text") },
    // Two objects have one name, and ours has the constant one in a section that isn't.
    { "static_two", '=', "int static_two(int x) { static const int static_two_v = 6; return static_two_v + x; } int static_two_other(void) { static int static_two_v = 7; return static_two_v += 1; }", BUSTER_EQ_ASM("static_two", "movl static_two.static_two_v(%rip), %eax\\n addl %edi, %eax\\n retq\\n .data\\n .type static_two.static_two_v,@object\\n .size static_two.static_two_v, 4\\n static_two.static_two_v: .long 6\\n .p2align 4\\n .text") "int static_two_other(void) { static int static_two_v = 7; return static_two_v += 1; }" },
    { "static_two_bad", '!', "int static_two_bad(int x) { static const int static_two_bad_v = 6; return static_two_bad_v + x; } int static_two_bad_other(void) { static int static_two_bad_v = 7; return static_two_bad_v += 1; }", BUSTER_EQ_ASM("static_two_bad", "movl static_two_bad.static_two_bad_v(%rip), %eax\\n addl %edi, %eax\\n retq\\n .data\\n .type static_two_bad.static_two_bad_v,@object\\n .size static_two_bad.static_two_bad_v, 4\\n static_two_bad.static_two_bad_v: .long 5\\n .p2align 4\\n .text") "int static_two_bad_other(void) { static int static_two_bad_v = 7; return static_two_bad_v += 1; }" },
    { "static_alike", '!', "int static_alike(int x) { static const int static_alike_v = 6; return static_alike_v + x; } int static_alike_other(void) { static int static_alike_v = 6; return static_alike_v += 1; }", BUSTER_EQ_ASM("static_alike", "movl static_alike_other.static_alike_v(%rip), %eax\\n addl %edi, %eax\\n retq") "int static_alike_other(void) { static int static_alike_v = 6; return static_alike_v += 1; }" },
    // Two static locals of one function have one name and one first value. Each of clang's stands for one of ours, on all paths.
    { "static_twice", '=', "int static_twice(int x) { int r; { static int n = 5; n += x; r = n; } { static int n = 5; n ^= x; r += n * 3; } return r; }",
      "int static_twice(int x) { int r; { static int n = 5; n += x; r = n; } { static int n = 5; n ^= x; r += n * 3; } return r; }" },
    { "static_twice_one", '!', "int static_twice_one(int x) { int r; { static int n = 5; n += x; r = n; } { static int n = 5; n ^= x; r += n * 3; } return r; }",
      "int static_twice_one(int x) { static int n = 5; int r = n += x; n ^= x; return r + n * 3; }" },
    { "static_twice_crossed", '!', "void static_twice_crossed(int x) { int *p, *q; { static int n = 5; p = &n; } { static int n = 5; q = &n; } if (x > 3) { ext_i(*p += x); } else { ext_i(*p += 2); } *q += 1; }",
      "void static_twice_crossed(int x) { int *p, *q; { static int n = 5; p = &n; } { static int n = 5; q = &n; } if (x > 3) { ext_i(*p += x); *q += 1; } else { ext_i(*q += 2); *p += 1; } }" },
    // Ours has one more than clang: each half of the function its own, or each use on one path. Of constants only the address tells.
    { "static_split_bad", '!', "int* static_split_bad(int x) { static int n = 5; n += x; return &n; }",
      "int* static_split_bad(int x) { if (x > 3) { static int n = 5; n += x; return &n; } else { static int n = 5; n += x; return &n; } }" },
    { "static_split_path_bad", '!', "int static_split_path_bad(int x) { static int n = 5; n += x; n ^= 3; return n; }",
      "int static_split_path_bad(int x) { int r; { static int n = 5; n += x; } { static int n = 5; r = n ^= 3; } return r; }" },
    { "static_split_two_bad", '!', "int static_split_two_bad(int x) { int r; { static int n = 5; r = n += x; } { static int n = 5; r += n ^= x; } return r; }",
      "int static_split_two_bad(int x) { int r; { static int n = 5; r = n += x; } if (x > 3) { static int n = 5; r += n ^= x; } else { static int n = 5; r += n ^= x; } return r; }" },
    // 97 of them are more than the tool has room for, so which one ours is isn't known.
    { "static_many_bad", 'n', "int static_many_bad(int x) { EQ_48(EQ_OWN, many_) EQ_48(EQ_OWN, more_) static int n = 5; n += x; n ^= 3; return n; }",
      "int static_many_bad(int x) { int r; EQ_48(EQ_OWN, many_) EQ_48(EQ_OWN, more_) { static int n = 5; n += x; } { static int n = 5; r = n ^= 3; } return r; }" },
    // Our code may load one that clang's code doesn't come to, but not change it.
    { "static_ahead", '=', "int static_ahead(int x) { int r; { static int n = 5; r = n += x; } if (x > 3) { static int n = 5; r += n ^= x; } return r; }",
      "int static_ahead(int x) { int r; { static int n = 5; r = n += x; } { static int n = 5; int v = *(volatile int*)&n; if (x > 3) { n = v ^ x; r += v ^ x; } } return r; }" },
    { "static_ahead_bad", '!', "int static_ahead_bad(int x) { int r; { static int n = 5; r = n += x; } if (x > 3) { static int n = 5; r += n ^= x; } return r; }",
      "int static_ahead_bad(int x) { int r; { static int n = 5; r = n += x; } { static int n = 5; int v = *(volatile int*)&n; n = v + 1; if (x > 3) { n = v ^ x; r += v ^ x; } } return r; }" },
    { "static_split_table", '=', "int static_split_table(int x) { static const int t[2] = { 3, 7 }; return t[x & 1] + t[x >> 1 & 1]; }",
      "int static_split_table(int x) { int r; { static const int t[2] = { 3, 7 }; r = t[x & 1]; } { static const int t[2] = { 3, 7 }; r += t[x >> 1 & 1]; } return r; }" },
    { "static_split_table_bad", '!', "void static_split_table_bad(int** p) { static const int t[2] = { 3, 7 }; p[0] = (int*)t; p[1] = (int*)t; }",
      "void static_split_table_bad(int** p) { { static const int t[2] = { 3, 7 }; p[0] = (int*)t; } { static const int t[2] = { 3, 7 }; p[1] = (int*)t; } }" },
    { "static_first_second", '=', "int static_first_second(int x) { if (x > 3) { static int n = 5; return n += x; } else { static int n = 5; return n ^= x; } }",
      "int static_first_second(int x) { if (x > 3) { static int n = 5; return n += x; } else { static int n = 5; return n ^= x; } }" },
    { "static_sections", '=', "int static_sections(int x) { int r; { static int n __attribute__((section(\"eq_one\"))) = 5; n += x; r = n; } { static int n __attribute__((section(\"eq_two\"))) = 5; n ^= x; r += n * 3; } return r; }",
      "int static_sections(int x) { int r; { static int n __attribute__((section(\"eq_one\"))) = 5; n += x; r = n; } { static int n __attribute__((section(\"eq_two\"))) = 5; n ^= x; r += n * 3; } return r; }" },
    { "static_tables", '=', "void static_tables(int x) { { static const int t[2] = { 3, 7 }; ext_i(t[x & 1]); } { static const int t[2] = { 3, 7 }; ext_i(t[x & 1]); } }", BUSTER_EQ_ASM("static_tables", BUSTER_EQ_TWO_TABLES("3, 7")) },
    { "static_tables_bad", '!', "void static_tables_bad(int x) { { static const int t[2] = { 3, 7 }; ext_i(t[x & 1]); } { static const int t[2] = { 3, 7 }; ext_i(t[x & 1]); } }", BUSTER_EQ_ASM("static_tables_bad", BUSTER_EQ_TWO_TABLES("3, 8")) },
    // Our compiler may have a literal that clang -O1 would take from an object with a name.
    { "shared_text_used", '=', "void shared_text_used(void) { ext_s(shared_text); ext_s(\"pair\"); }", BUSTER_EQ_ASM("shared_text_used", BUSTER_EQ_TWO_TEXTS) },
    { "shared_text_bad", '!', "void shared_text_bad(void) { ext_s(shared_text); ext_s(shared_text); }", BUSTER_EQ_ASM("shared_text_bad", BUSTER_EQ_TWO_TEXTS) },
    // The order of evaluation. What C leaves open...
    { "open_argument", 'c', "void open_argument(int* p) { ext_two(*p, ext_a()); }", "void open_argument(int* p) { int b = ext_a(); ext_two(*p, b); }" },
    { "open_operand", 'c', "int open_operand(void) { return ext_g - ext_a(); }", "int open_operand(void) { int b = ext_a(); return ext_g - b; }" },
    { "unneeded_operand_back", 'o', "int unneeded_operand_back(void) { return ext_a() - ext_g; }", "int unneeded_operand_back(void) { int b = ext_g; return ext_a() - b; }" },
    { "open_side", 'c', "void open_side(struct E* e) { e->p->x[0] = ext_a(); }", "void open_side(struct E* e) { struct T* p = e->p; p->x[0] = ext_a(); }" },
    { "unneeded_index", 'o', "int unneeded_index(int** p) { return (*p)[ext_a()]; }", "int unneeded_index(int** p) { int i = ext_a(); return (*p)[i]; }" },
    { "open_callee", 'c', "void open_callee(void (**f)(int)) { (*f)(ext_a()); }", "void open_callee(void (**f)(int)) { int b = ext_a(); (*f)(b); }" },
    { "unneeded_list", 'o', "void unneeded_list(int* p) { int a[2] = { *p, ext_a() }; ext_p(a); }", "void unneeded_list(int* p) { int a[2]; a[1] = ext_a(); a[0] = *p; ext_p(a); }" },
    { "open_two_calls", 'c', "int open_two_calls(void) { return ext_g + ext_a() * ext_i(3); }", "int open_two_calls(void) { int b = ext_a(); int c = ext_i(3); return ext_g + b * c; }" },
    { "open_choice", 'c', "int open_choice(int x) { return ext_g + (x ? ext_a() : 0); }", "int open_choice(int x) { int b = x ? ext_a() : 0; return ext_g + b; }" },
    // The body of a function that ours has written out comes as a whole.
    { "open_inside", 'c', "static int in_open(int x) { ext_v(); return ext_i(x); } int open_inside(int x) { return ext_g + in_open(x); }", "int open_inside(int x) { ext_v(); int b = ext_i(x); return ext_g + b; }" },
    { "ordered_amid", 'o', "static int in_inside(int x) { ext_v(); return ext_i(x); } int ordered_amid(int x) { return ext_g + in_inside(x); }", "int ordered_amid(int x) { ext_v(); int g = *(volatile int*)&ext_g; int b = ext_i(x); return g + b; }" },
    { "open_bodies", 'c', "static int in_bodies(int* p) { p[0] += 1; p[1] += 2; return 9; } int open_bodies(int* p, int* q) { return q[(in_bodies(p), 4)] ^ q[(in_bodies(p), 1)]; }", "int open_bodies(int* p, int* q) { p[0] += 1; p[1] += 2; p[0] += 1; p[1] += 2; int a = *(volatile int*)(q + 4); return a ^ q[1]; }" },
    { "ordered_bodies", 'o', "static int in_mixed(int* p) { p[0] += 1; p[1] += 2; return 9; } int ordered_bodies(int* p, int* q) { return q[(in_mixed(p), 4)] ^ q[(in_mixed(p), 1)]; }", "int ordered_bodies(int* p, int* q) { p[0] += 1; p[1] += 2; *(volatile int*)p += 1; int a = *(volatile int*)(q + 4); *(volatile int*)(p + 1) += 2; return a ^ q[1]; }" },
    { "open_again_around", 'c', "static int in_around(int* p) { *p += 1; return 9; } int open_again_around(int* p, signed char* q) { return (*q + in_around(p)) ^ *q; }", "int open_again_around(int* p, signed char* q) { int a = *(volatile signed char*)q; *p += 1; return (a + 9) ^ a; }" },
    // Our code may leave out a write that another one follows, and then the first one's time is over.
    { "open_left_out", 'c', "static int in_left(int* q) { *q = 1; *q = 2; return 7; } int open_left_out(int* p, int* q) { return *p + in_left(q); }", "int open_left_out(int* p, int* q) { *(volatile int*)q = 2; return *p + 7; }" },
    { "ordered_left_out", 'o', "int ordered_left_out(int* p, int* q) { int r; r = (ext_g = 1, *p) + (*q = 5), ext_g = 2; return r; }", "int ordered_left_out(int* p, int* q) { *(volatile int*)q = 5; ext_g = 2; return *(volatile int*)p + 5; }" },
    { "open_loop", 'c', "void open_loop(int n) { while (n-- > 0) { ext_two(ext_g, ext_a()); } }", "void open_loop(int n) { while (n-- > 0) { int b = ext_a(); ext_two(ext_g, b); } }" },
    { "open_store", 'c', "void open_store(int* t, int* n, int* p) { t[(*n)++] = *p; }", "void open_store(int* t, int* n, int* p) { int i = *n; *n = i + 1; int v = *p; t[i] = v; }" },
    { "unneeded_compare", 'o', "int unneeded_compare(int* p) { return ext_a() < *p; }", "int unneeded_compare(int* p) { int v = *p; return ext_a() < v; }" },
    { "open_twice", 'c', "void open_twice(void) { ext_three(ext_g, ext_a(), ext_g); }", "void open_twice(void) { int b = ext_a(); int g = ext_g; ext_three(g, b, g); }" },
    { "open_result", 'c', "struct T open_result(struct T* p) { return *p; }", "struct T open_result(struct T* p) { struct T t; __builtin_memcpy(&t, p, sizeof(t)); return t; }" },
    { "open_once", 'c', "void open_once(struct E* e) { e->p->x[0] = ext_i((int)e->p->x[1]); }", "void open_once(struct E* e) { struct T* p = e->p; p->x[0] = ext_i((int)p->x[1]); }" },
    { "open_before", 'c', "void open_before(struct E* e) { if (e->p) { e->p->x[0] = ext_a(); } }", "void open_before(struct E* e) { struct T* p = e->p; if (p) { p->x[0] = ext_a(); } }" },
    { "open_structure", 'c', "void open_structure(struct P* p) { ext_pair(*p, ext_a() + 1); }", "void open_structure(struct P* p) { struct P v = *p; ext_pair(v, ext_a() + 1); }" },
    { "open_pieces", 'c', "void open_pieces(struct E* e, int* n, int* p) { e->p->x[(*n)++] = *p; }", "void open_pieces(struct E* e, int* n, int* p) { int i = *n; *(unsigned short*)n = (unsigned short)(i + 1); ((unsigned short*)n)[1] = (unsigned short)((unsigned)(i + 1) >> 16); e->p->x[i] = *p; }" },
    { "open_part", 'c', "int open_part(long* p) { return (int)*p + ext_a(); }", "int open_part(long* p) { int b = ext_a(); return *(int*)p + b; }" },
    { "unneeded_which", 'o', "int unneeded_which(int* p) { return ext_a() + *p > 3 ? *p : 0; }", "int unneeded_which(int* p) { int v = *p; int b = ext_a(); return b + v > 3 ? *p : 0; }" },
    { "open_chain", 'c', "void open_chain(struct E** h) { (*h)->p->x[0] = (*h)->p->x[1] = (*h)->p->x[2] = ext_a(); }", "void open_chain(struct E** h) { struct E* volatile* v = h; struct T* a = *(struct T* volatile*)&(*v)->p; struct T* b = *(struct T* volatile*)&(*v)->p; struct T* c = *(struct T* volatile*)&(*v)->p; long r = ext_a(); *(volatile long*)&c->x[2] = r; *(volatile long*)&b->x[1] = r; *(volatile long*)&a->x[0] = r; }" },
    // Two reads at one place that aren't parts of a structure, and one of a value that was stored where the code reads later.
    { "open_through_call", 'c', "struct F { int* (*f)(int); }; int open_through_call(struct F* s) { return s->f(1)[0] ^ ext_a(); }", "struct F { int* (*f)(int); }; int open_through_call(struct F* s) { int* p = s->f(1); int b = ext_a(); return p[0] ^ b; }" },
    { "open_stored", 'c', "long open_stored(struct T* to, struct T* from) { *to = *from; ext_i((int)to->x[1]); return to->x[2]; }", "long open_stored(struct T* to, struct T* from) { struct T t = *from; *to = t; ext_i((int)to->x[1]); return to->x[2]; }" },
    { "open_first_late", 'c', "int open_first_late(int* p) { return *p ^ ext_i(*p); }", "int open_first_late(int* p) { int b = ext_i(*p); return *p ^ b; }" },
    { "open_between", 'c', "void open_between(int* p, int* t, int* n, int* s) { *p = 1; t[(*n)++] = *s; *p = 2; }", "void open_between(int* p, int* t, int* n, int* s) { *(volatile int*)p = 1; int i = *n; *n = i + 1; int v = *s; t[i] = v; *p = 2; }" },
    { "open_swapped", 'c', "int open_swapped(void) { return (ext_h ? ext_g : 5) ^ ext_a(); }", "int open_swapped(void) { int b = ext_a(); int g = *(volatile int*)&ext_g; int h = *(volatile int*)&ext_h; return (h ? g : 5) ^ b; }" },
    { "open_all_early", 'c', "int open_all_early(void) { return ext_a() ^ (ext_g & 7) ^ (ext_g ? ext_h : 5); }", "int open_all_early(void) { int h = *(volatile int*)&ext_h; int g = *(volatile int*)&ext_g; int b = ext_a(); return b ^ (g & 7) ^ (g ? h : 5); }" },
    { "open_again", 'c', "int open_again(void) { return (ext_g & 7) * 3 ^ ext_a(); }", "int open_again(void) { int b = ext_a(); int g = *(volatile int*)&ext_g & 7; return (*(volatile int*)&ext_g & 7) + g * 2 ^ b; }" },
    { "open_in_turn", 'c', "int open_in_turn(void) { int x = ext_g; return x ^ (ext_g & 1) ^ (ext_g & 2) ^ ((ext_g & 4) ^ ext_a()); }", "int open_in_turn(void) { volatile int* p = &ext_g; int x = *p; int g = *p; int h = *p; int b = ext_a(); return x ^ (g & 1) ^ (h & 2) ^ ((*p & 4) ^ b); }" },
    { "open_which_late", 'c', "void open_which_late(int* p) { if (*p == ext_a()) { ext_i(*p); } }", "void open_which_late(int* p) { int b = ext_a(); int v = *(volatile int*)p; if (v == b) { ext_i(*(volatile int*)p); } }" },
    // ... and what it doesn't
    { "ordered_structure", 'o', "void ordered_structure(struct P* p) { ext_pair(p[(ext_a(), 1)], 2); }", "void ordered_structure(struct P* p) { struct P v = p[1]; ext_a(); ext_pair(v, 2); }" },
    { "ordered_after", 'o', "void ordered_after(struct E* e) { e->p->x[0] = ext_a(); e->p->x[1] = 5; }", "void ordered_after(struct E* e) { struct T* p = e->p; p->x[0] = ext_a(); p->x[1] = 5; }" },
    { "ordered_and", 'o', "int ordered_and(void) { return ext_a() && ext_g; }", "int ordered_and(void) { int g = ext_g; return ext_a() && g; }" },
    { "ordered_element", '!', "static int in_element(int* p) { p[1] = 5; return 0; } int ordered_element(int* p) { return p[in_element(p + 1) + 2]; }", "int ordered_element(int* p) { int v = p[2]; p[2] = 5; return v; }" },
    { "ordered_index", 'o', "int ordered_index(int* p) { return p[(ext_a(), 1)]; }", "int ordered_index(int* p) { int v = p[1]; ext_a(); return v; }" },
    { "ordered_choice", 'o', "int ordered_choice(void) { return ext_a() ? ext_g : 0; }", "int ordered_choice(void) { int g = ext_g; return ext_a() ? g : 0; }" },
    { "ordered_comma", 'o', "int ordered_comma(void) { return (ext_a(), ext_g); }", "int ordered_comma(void) { int g = ext_g; ext_a(); return g; }" },
    { "ordered_statement", 'o', "int ordered_statement(void) { int x = ext_a(); return x + ext_g; }", "int ordered_statement(void) { int g = ext_g; return ext_a() + g; }" },
    { "ordered_declarator", 'o', "int ordered_declarator(void) { int x = ext_a(), y = ext_g; return x + y; }", "int ordered_declarator(void) { int g = ext_g; return ext_a() + g; }" },
    { "ordered_argument", 'o', "void ordered_argument(int* p) { ext_two(ext_a() + 1, 2); ext_two(*p, 3); }", "void ordered_argument(int* p) { int v = *p; ext_two(ext_a() + 1, 2); ext_two(v, 3); }" },
    { "ordered_test", 'o', "void ordered_test(void) { if (ext_g) { ext_v(); } ext_i(ext_g); }", "void ordered_test(void) { int g = ext_g; if (g) { ext_v(); } ext_i(g); }" },
    { "ordered_loop", 'o', "void ordered_loop(int n) { while (n-- > 0) { ext_two(ext_g, ext_a()); } }", "void ordered_loop(int n) { int g = ext_g; while (n-- > 0) { ext_two(g, ext_a()); } }" },
    { "ordered_turns", 'o', "int ordered_turns(void) { int x = 0; for (int i = 0; i < 2; i += 1) { x ^= ext_g ^ ext_a(); } return x; }", "int ordered_turns(void) { int x = 0; int g = ext_g; for (int i = 0; i < 2; i += 1) { x ^= g ^ ext_a(); } return x; }" },
    { "ordered_twice", 'o', "void ordered_twice(int** p) { **p += ext_a(); }", "void ordered_twice(int** p) { int v = **p; int b = ext_a(); **p = v + b; }" },
    { "ordered_again", 'o', "void ordered_again(void) { ext_three(ext_g, ext_a(), 1); }", "void ordered_again(void) { int g = ext_g; int b = ext_a(); ext_three(g == 5 ? 5 : ext_g, b, 1); }" },
    { "ordered_inside", 'o', "static int in_ordered(void) { return ext_g + ext_g * 2; } int ordered_inside(void) { return in_ordered() + ext_a(); }", "int ordered_inside(void) { int g = ext_g; int b = ext_a(); return g + *(volatile int*)&ext_g * 2 + b; }" },
    // One read for that of an expression and that of the next statement, which can't come as early.
    { "ordered_next", 'o', "void ordered_next(void) { int x = ext_a() ^ (ext_g & 7); ext_two(ext_g, x); }", "void ordered_next(void) { int g = ext_g; int x = ext_a() ^ (g & 7); ext_two(g, x); }" },
    // What is read at another time may be the address of a local that the call before has.
    { "ordered_local", 'o', "static int* in_local(int* p, int x) { return p; } int ordered_local(int** s) { int a; ext_p(&a); int* p = in_local(*s, ext_a()); a = 1; *p = 7; return a; }", "int ordered_local(int** s) { int a; ext_p(&a); ext_a(); int* p = *s; a = 1; *p = 7; return 1; }" },
    { "ordered_chain", 'o', "void ordered_chain(void) { int x = ext_i(ext_g & 2) ^ (ext_g & 5); ext_two(ext_g, x); }", "void ordered_chain(void) { int g = ext_g; int x = ext_i(g & 2) ^ (g & 5); ext_two(g, x); }" },
    // C puts no call between the read and the write of ++ and +=, nor anything between what a function does.
    // What our code wrote last tells how far it is: one place gets two and three values here, the first one again at the end.
    { "open_rewrite", 'c', "static int in_rewrite(int* p, int v) { int r = ext_a(); *p = 1; *p = v; return r; } int open_rewrite(int* p, int* q, int v) { return *q + in_rewrite(p, v); }", "int open_rewrite(int* p, int* q, int v) { int b = ext_a(); *(volatile int*)p = 1; *(volatile int*)p = v; return *q + b; }" },
    { "open_thrice", 'c', "static int in_thrice(int* p, int v) { int r = ext_a(); *p = 1; *p = v; *p = 1; return r; } int open_thrice(int* p, int* q, int v) { return *q + in_thrice(p, v); }", "int open_thrice(int* p, int* q, int v) { int b = ext_a(); *(volatile int*)p = 1; *(volatile int*)p = v; *(volatile int*)p = 1; return *q + b; }" },
    { "ordered_thrice", 'o', "static int in_third(int* p, int v) { int r = ext_a(); *p = 1; *p = v; *p = 1; return r; } int ordered_thrice(int* p, int* q, int v) { return *q + in_third(p, v); }", "int ordered_thrice(int* p, int* q, int v) { int b = ext_a(); *(volatile int*)p = 1; int g = *(volatile int*)q; *(volatile int*)p = v; *(volatile int*)p = 1; return g + b; }" },
    { "ordered_between", 'o', "static int in_between(int* p, int v) { int r = ext_a(); *p = v; return r; } int ordered_between(int* p, int* q, int v) { return *q + in_between(p, v); }", "int ordered_between(int* p, int* q, int v) { int b = ext_a(); int g = *(volatile int*)q; *(volatile int*)p = v; return g + b; }" },
    { "ordered_midway", 'o', "static int in_midway(int* p, int v) { int r = ext_a(); *p = v; return r; } void ordered_midway(int* p, int* q, int v) { ext_three(in_midway(p, v), *q, 0); }", "void ordered_midway(int* p, int* q, int v) { int b = ext_a(); int g = *(volatile int*)q; *(volatile int*)p = v; ext_three(b, g, 0); }" },
    { "open_nested", 'c', "static int in_inner(int* p, int v) { int r = ext_a(); *p = v; return r; } static int in_outer(int* p, int* q, int v) { return *q + in_inner(p, v); } int open_nested(int* p, int* q, int v) { return in_outer(p, q, v) ^ 1; }", "int open_nested(int* p, int* q, int v) { int b = ext_a(); *(volatile int*)p = v; return (*q + b) ^ 1; }" },
    // Our code writes back the whole unit of the bit-field, of which clang's writes one byte.
    { "ordered_field", 'W', "static int in_field(struct B* p, unsigned v) { int r = ext_a(); p->b = v; return r; } int ordered_field(struct B* p, int* q, unsigned v) { return *q + in_field(p, v); }", "int ordered_field(struct B* p, int* q, unsigned v) { int b = ext_a(); unsigned* u = (unsigned*)p; *u = (*u & ~0xf00u) | (v & 15) << 8; return *q + b; }" },
    { "ordered_step", 'o', "int ordered_step(void) { return ext_a() + (ext_g++ & 7); }", "int ordered_step(void) { int g = ext_g; int b = ext_a(); ext_g = g + 1; return b + (g & 7); }" },
    { "ordered_step_first", '!', "int ordered_step_first(void) { return (--ext_g & 7) + ext_a(); }", "int ordered_step_first(void) { int g = ext_g; int b = ext_a(); ext_g = g - 1; return (g - 1 & 7) + b; }" },
    { "ordered_sum", 'o', "int ordered_sum(void) { return ext_a() ^ (ext_g += 3); }", "int ordered_sum(void) { int g = ext_g; int b = ext_a(); ext_g = g + 3; return b ^ g + 3; }" },
    { "ordered_body", 'o', "static int in_body(int x) { int u = ext_a(); return ext_i(x) ^ u; } int ordered_body(int x) { return ext_g ^ in_body(x); }", "int ordered_body(int x) { int u = ext_a(); int g = ext_g; return ext_i(x) ^ u ^ g; }" },
    { "ordered_elements", 'o', "void ordered_elements(int* p) { int a[2] = { ext_g ^ *p, ext_a() }; ext_p(a); }", "void ordered_elements(int* p) { int g = ext_g; int b = ext_a(); int a[2] = { g ^ *p, b }; ext_p(a); }" },
    { "ordered_body_write", 'o', "static int in_write(int* p, int x) { *p = x; return ext_i(x); } int ordered_body_write(int* p, int* q) { return *q ^ in_write(p, 5); }", "int ordered_body_write(int* p, int* q) { *p = 5; int v = *q; return ext_i(5) ^ v; }" },
    // A read that C lets move, but not so far.
    { "ordered_earlier", 'o', "int ordered_earlier(void) { ext_v(); return ext_g ^ ext_a(); }", "int ordered_earlier(void) { int g = ext_g; ext_v(); return g ^ ext_a(); }" },
    { "ordered_later", 'o', "int ordered_later(void) { int x = ext_g ^ ext_a(); ext_v(); return x; }", "int ordered_later(void) { int b = ext_a(); ext_v(); return ext_g ^ b; }" },
    // The old value of a va_list is read and changed at one place, which isn't a structure's copy.
    { "ordered_va_arg", '!', "int ordered_va_arg(__builtin_va_list* v) { return __builtin_va_arg(*v, int); }", "struct V { unsigned gp, fp; char* over; char* save; }; int ordered_va_arg(struct V* v) { if (v->gp <= 40) { v->gp += 8; return *(int*)(v->save + *(volatile unsigned*)&v->gp); } int* p = (int*)v->over; v->over += 8; return *p; }" },
    // Our code writes something there for a while that a pointer could lead to.
    { "ordered_scratch", 'o', "int ordered_scratch(int* p, int* s) { int x = *s ^ ext_a(); *p = 5; return x; }", "int ordered_scratch(int* p, int* s) { int old = *p; *(volatile int*)p = 7; int v = *s; *(volatile int*)p = old; int x = v ^ ext_a(); *p = 5; return x; }" },
    { "ordered_while", 'o', "int ordered_while(int* p, int* q, int* s) { return (*q = 2, *p) + (*s = 5); }", "int ordered_while(int* p, int* q, int* s) { *(volatile int*)q = 99; int v = *(volatile int*)p; *(volatile int*)q = 2; *s = 5; return v + 5; }" },
    // Reads that C orders among themselves, on two sides of a call.
    { "ordered_reads", 'o', "int ordered_reads(int* p) { return (*p ? ext_g : 5) ^ ext_a(); }", "int ordered_reads(int* p) { int g = ext_g; int b = ext_a(); return (*p ? g : 5) ^ b; }" },
    { "ordered_reads_early", 'o', "int ordered_reads_early(int* p) { return ext_a() ^ (*p ? ext_g : 5); }", "int ordered_reads_early(int* p) { int g = ext_g; int b = ext_a(); return b ^ (*p ? g : 5); }" },
    { "ordered_reads_body", 'o', "static int in_reads(int* p) { return *p; } int ordered_reads_body(int* p) { return ext_a() ^ (in_reads(p) ? ext_g : 5); }", "int ordered_reads_body(int* p) { int g = ext_g; int b = ext_a(); return b ^ (*p ? g : 5); }" },
    { "ordered_reads_shared", 'o', "static int in_shared(int* p) { return *p; } int ordered_reads_shared(int* p) { return ext_g ^ ext_a() ^ (in_shared(p) ? ext_g : 5); }", "int ordered_reads_shared(int* p) { int g = ext_g; int b = ext_a(); return g ^ b ^ (*p ? g : 5); }" },
    { "ordered_reads_and", 'o', "int ordered_reads_and(int* p) { return (*p ^ ext_i(1) && ext_g) ^ ext_a(); }", "int ordered_reads_and(int* p) { int c = ext_i(1); int g = ext_g; int b = ext_a(); return ((*p ^ c) != 0 & g != 0) ^ b; }" },
    // Clang's instruction for the value of a comma has the comma's place.
    { "ordered_at_comma", 'o', "int ordered_at_comma(int* p) { if (ext_a() ^ 3, *p) { return 5; } return 6; }", "int ordered_at_comma(int* p) { int v = *p; ext_a(); return v ? 5 : 6; }" },
    // Clang's code has one instruction for both reads of ext_g, with the place of the first, where a switch follows.
    { "ordered_merged", 'o', "int ordered_merged(void) { int x = (ext_a() != ext_g, 1, ext_g); switch (ext_i(3)) { case 0: x += 5; break; case 1: x ^= 9; break; default: x -= 2; } return x; }", "int ordered_merged(void) { int x = ext_g; ext_a(); switch (ext_i(3)) { case 0: x += 5; break; case 1: x ^= 9; break; default: x -= 2; } return x; }" },
    // After a bracket that may be a cast, * is no product.
    { "ordered_cast", 'o', "long ordered_cast(int* p) { return (long)*(ext_a(), p); }", "long ordered_cast(int* p) { long v = *p; ext_a(); return v; }" },
    { "ordered_product", 'o', "int ordered_product(int* p, int* s) { ext_v(); return ((ext_g != ext_a()) == (ext_g != 7)) * (*s < *p); }", "int ordered_product(int* p, int* s) { int v = *p; ext_v(); int g = ext_g; int b = ext_a(); int h = ext_g; return ((h != b) == (g != 7)) * (*s < v); }" },
    { "ordered_twice_read", 'o', "int ordered_twice_read(int* p) { ext_v(); return (ext_g - ext_g + ext_a() * 0) * *p; }", "int ordered_twice_read(int* p) { int v = *p; ext_v(); int g = ext_g; ext_a(); return (ext_g - g) * v; }" },
    { "ordered_parts", 'o', "void ordered_parts(struct P* p) { ext_pair(*p, ext_a()); }", "void ordered_parts(struct P* p) { struct P v; v.a = p->a; int b = ext_a(); v.b = p->b; ext_pair(v, b); }" },
    { "ordered_halves", 'o', "long ordered_halves(unsigned long* p) { return *p + ext_a(); }", "long ordered_halves(unsigned long* p) { unsigned long v = *(unsigned*)p; int b = ext_a(); return (v | (unsigned long)((unsigned*)p)[1] << 32) + b; }" },
    { "ordered_store", 'o', "int ordered_store(int* p, int* q) { *p = 1; return *q; }", "int ordered_store(int* p, int* q) { int v = *q; *p = 1; return v; }" },
    { "ordered_bad", '!', "void ordered_bad(int* p) { ext_two(*p, ext_a()); }", "void ordered_bad(int* p) { int b = ext_a(); ext_two(*p + 1, b); }" },
    // A table of labels with null entries behind them, compared with null in memory and in a register.
    { "labels_null", '=', "int labels_null(int i) { static void* const t[4] = { &&a, &&b }; if (t[i] == 0) return 3; goto *t[i]; a: return 1; b: return 2; }",
      "int labels_null(int i) { static void* const t[4] = { &&a, &&b }; void* const p = t[i]; if (p == 0) return 3; goto *p; a: return 1; b: return 2; }" },
    { "labels_null_bad", '!', "int labels_null_bad(int i) { static void* const t[4] = { &&a, &&b }; if (t[i] == 0) return 3; goto *t[i]; a: return 1; b: return 2; }",
      "int labels_null_bad(int i) { static void* const t[4] = { &&a, &&b }; void* const p = t[i]; if (p == 0) return i; goto *p; a: return 1; b: return 2; }" },
    // And the first values of objects by themselves, with all that they lead to.
    { "data_literal", '=', "int* data_literal = (int[]){ 1, 2, 3 };", "int* data_literal = (int[]){ 1, 2, 3 };" },
    { "data_literal_bad", '!', "int* data_literal_bad = (int[]){ 1, 2, 3 };", "int* data_literal_bad = (int[]){ 1, 2, 4 };" },
    { "data_string_bad", '!', "const char* data_string_bad[2] = { \"one\", \"two\" };", "const char* data_string_bad[2] = { \"one\", \"twO\" };" },
    { "data_list", '=', "struct L1 { int v; struct L1* next; } data_list = { 1, &(struct L1){ 2, &(struct L1){ 3, &data_list } } };", "struct L1 { int v; struct L1* next; } data_list = { 1, &(struct L1){ 2, &(struct L1){ 3, &data_list } } };" },
    { "data_list_bad", '!', "struct L2 { int v; struct L2* next; } data_list_bad = { 1, &(struct L2){ 2, &(struct L2){ 3, 0 } } };", "struct L2 { int v; struct L2* next; } data_list_bad = { 1, &(struct L2){ 2, &(struct L2){ 4, 0 } } };" },
    { "data_function_bad", '!', "static int df1(int x) { return x; } static int df2(int x) { return -x; } int (*data_function_bad[2])(int) = { df1, df2 };", "static int df1(int x) { return x; } static int df2(int x) { return -x; } int (*data_function_bad[2])(int) = { df2, df1 };" },
    { "data_apart", '=', "int* data_apart[2] = { (int[]){ 1, 2 }, (int[]){ 2, 3 } };", BUSTER_EQ_DATA("data_apart", "16", ".quad 1f, 2f\\n 1: .long 1, 2\\n 2: .long 2, 3") },
    { "data_end", '=', "static int de[2] = { 1, 2 }; int* data_end[2] = { de, de + 2 };", "static int de[2] = { 1, 2 }; int* data_end[2] = { de, de + 2 };" },
    { "data_end_bad", '!', "static int db[2] = { 1, 2 }; int* data_end_bad[2] = { db, db + 2 };", "static int db[2] = { 1, 2 }; int* data_end_bad[2] = { db, db + 1 };" },
    { "data_shared", '!', "int* data_shared[2] = { (int[]){ 1, 2 }, (int[]){ 2, 3 } };", BUSTER_EQ_DATA("data_shared", "16", ".quad 1f, 1f + 4\\n 1: .long 1, 2, 3") },
};

#define BUSTER_EQ_PAIRS (sizeof(eq_pairs) / sizeof(eq_pairs[0]))

// Which order C leaves open, for the rule by itself: @ stands before the read, # before a call or another read, ` before a store,
// and ^ first where clang's code reads later though the read's place is first.
typedef struct EqOrderCase EqOrderCase;
struct EqOrderCase
{
    const char* text;
    bool open;
};

static const EqOrderCase eq_orders[] = {
    // Operands.
    { "x = @g + #f();", true },
    { "x = #f() + @g;", true },
    { "x = @g - 1 < #f() * 2;", true },
    { "x = (@g + 1) * (2 - #f());", true },
    { "x = -@g & ~#f();", true },
    { "x = #f() + -@g;", true },
    { "x = (long)@g | (long)#f();", true },
    { "x = (@g) * #f();", true },
    { "x = (T)@*p * #f();", true },
    { "x = (struct S){ @g + #f(), 1 }.x;", true },
    { "x = #f() + (T)@*p;", true },
    { "x = a.@g / b->ops->#f(1);", true },
    { "x = 1e+5 * @g + #f();", true },
    { "x = @g * 0x1p-3 + #f();", true },
    { "x = @g\n  +\n  #f();", true },
    { "x = @g + (c ? #f() : 0);", true },
    { "x = @g + (a && #f());", true },
    { "x = @g >= #f();", true },
    { "x = @g != #f() && b;", true },
    { "x = \";\"[@g] + #f();", true },
    { "x = ({ int y = @g + #f(); y; });", true },
    { "for (x = @g + #f(); ; ) {}", true },
    { "while (@g < #f()) {}", true },
    { "if (a) return @g + #f();", true },
    { "if (a) { b = 1; } return @g + #f();", true },
    { "do x = @g + #f(); while (c);", true },
    { "x = a ? (@g + #f()) : 0;", true },
    { "x = a && @g + #f();", true },
    { "x = b || @g == #f();", true },
    { "x = @g + #f() ? 1 : 0;", true },
    // Read by the operator's instruction. It is the right operand, but no code needs f() @- g.
    { "x = #f() * 2 @- g;", true },
    { "x = #f() < 1 @- g;", true },
    { "x = a @- g + #f();", true },
    { "x = a @== b + #f();", true },
    { "x = #f() @- g;", false },
    { "x = (#f(), g) @- 5;", false },
    { "x = #f() && a @- g;", false },
    { "x = a @- g && #f();", false },
    { "x = #f() ? a @- g : 0;", false },
    { "^x = g @- a[#f()];", false },
    { "^x = g @- h(#f());", false },
    { "^x = a @== (#f(), g);", false },
    { "^x = a @<= (#f(), g);", false },
    { "^x = a @<< (#f(), g);", false },
    { "^x = a @>= *#f();", false },
    { "x = #f() @&& g;", false },
    { "x = #f() + 1 @&& g;", false },
    { "x = 1 + (#f() @&& g);", false },
    { "if (#f() << 3@, *p) x = 1;", false },
    // Arguments and the function.
    { "h(@g, #f());", true },
    { "h(#f(), @g);", true },
    { "h((@g), (#f()));", true },
    { "h(1, @p->x, \"a,b\", #f(2), ',');", true },
    { "o->@h(#f());", true },
    { "o.h[3](@g, #f());", true },
    { "(*o->h)(@g, #f());", true },
    { "h(1)(@g, #f());", true },
    { "h(a, k(@g), k(#f()));", true },
    { "h(@g && a, #f());", true },
    { "if (h(@g, #f())) { q = 1; }", true },
    { "x = @g + #(*o->h)(1);", true },
    { "h((struct S){ @g, 1 }, #f());", true },
    { "h(#f(@g));", false },
    { "#h(@g, f());", false },
    { "#o->h(1, @g);", false },
    { "h(#f(1, k(@g)), 2);", false },
    { "x = 1 + #(f)(@g);", false },
    // A structure that is an argument, which clang's code reads at the call.
    { "^@h(s, #f());", true },
    { "^@h(s, 1 + #f(), 2);", true },
    { "^@h(s, #f(), 2);", true },
    { "^@h(s, k(#f()));", true },
    { "^@o->h(s, #f() < 2);", true },
    { "^@h(s, *k(#f()));", false },
    { "^@h(s, #f()->x);", false },
    { "^@h(s, a[#f()]);", false },
    { "^@h(s, (T)(#f()));", false },
    { "^@h(*#f(), s);", false },
    { "^@h((#f(), s), 1);", false },
    { "^@h(r = *#f(), 1);", false },
    { "^@h(#f() + 1 ? s : r, 1);", false },
    { "^@__builtin_memcpy(d + #f(), p, 8);", false },
    // The two sides of an assignment, and subscripts.
    { "a[@i] = #f();", true },
    { "@p->x = #f();", true },
    { "*@p += #f();", true },
    { "@p->x = q = #f();", true },
    { "a[#f()] = @g;", true },
    { "^x = a[@i] = #f();", true },
    { "^@a[i] = #f();", true },
    { "x = a[@g >= 2] >>= #f();", true },
    { "x = @p[#f()];", true },
    { "x = c ? @g : #f();", false },
    { "^x = @a[#f()];", false },
    { "^x = @a[i][#f()];", false },
    { "^x = @*(p + #f());", false },
    { "^x = @*p[#f()];", false },
    { "^x = @(long)a[#f()];", false },
    { "^x = @(#f(), g) ? 1 : 0;", false },
    { "^x = a[@b[#f()]];", false },
    { "^@p->x[#f()] = 1;", false },
    { "x = a[#f()].@x;", false },
    { "x = #f()->@x;", false },
    { "x = (T)@*#f();", false },
    { "^x = @(T)*(#f(), p);", false },
    { "^x = @(struct S*)-*(#f(), p);", false },
    { "^x = @(__typeof__(a + b))&p[(#f(), 1)];", false },
    { "^x = @(T)__real__ *(#f(), p);", false },
    // The old value that is changed.
    { "*p @+= #f();", false },
    { "*p @<<= #f() + 1;", false },
    { "h(x @+= 1, #f());", false },
    { "x = n@++ + #f();", false },
    { "x = #f() + n@--;", false },
    { "x = #f() + @++n;", false },
    { "x = (n @^= 1) + #f();", false },
    { "x = #f() + (s.b @= 1);", false },
    // What is ordered.
    { "x = @g && #f();", false },
    { "x = @g || #f();", false },
    { "x = #f() && @g;", false },
    { "x = @g + 1 > 2 || #f();", false },
    { "x = @g <= 1 || #f();", false },
    { "x = @g == 1 || b == #f() + 1;", false },
    { "x = @g ? #f() : 0;", false },
    { "x = @g ?: #f();", false },
    { "x = #f() ? @g : 1;", false },
    { "x = #f() ? 1 : @g;", false },
    { "x = @g ? a : b + #f();", false },
    { "x += @g ? #f() : 0;", false },
    { "c ? x = @g : #f();", false },
    { "x = @g ? y = #f() : 0;", false },
    { "x = (#f(), @g);", false },
    { "h((@g, #f()));", false },
    { "return (T)(#f(), @g);", false },
    { "x = sizeof(T) + (#f(), @g);", false },
    { "x = __real__ (#f(), @g);", false },
    { "@g, #f();", false },
    { "x = @g; #f();", false },
    { "#f(); x = @g;", false },
    { "if (@g) #f();", false },
    { "if (#f()) x = @g;", false },
    { "if (c) (@g); else (#f());", false },
    { "while (@g) #f();", false },
    { "do #f(); while (@g);", false },
    { "for (x = @g; #f(); ) {}", false },
    { "for (x = 0; x < @g; x += #f()) {}", false },
    { "for (;; #f()) { x = @g; }", false },
    { "switch (@g) { case 1: #f(); }", false },
    { "{ x = @g; } { #f(); }", false },
    { "if (c) { x = @g; } else { #f(); }", false },
    { "x = ({ int y = @g; #f(); y; });", false },
    { "x = (@g + f() #&& h) + k();", false },
    { "x = (@g + f()#, h) * k();", false },
    { "x = ({ @g; }) + #f();", false },
    { "int a = @g, b = #f();", false },
    { "int a[] = { @g }, b = #f();", false },
    // Where one instruction may stand for two reads.
    { "x = (#f() != @g, g);", false },
    { "x = @g + (n = g, #f());", false },
    { "h(@g, (n = g, #f()));", false },
    { "#f() != @g; h(g);", false },
    { "n = 1, #f() != @g; h(g);", false },
    { "(void)(#f() < @g); h(g);", false },
    { "x = (n = @g + #f(), g);", true },
    { "x = (h(@g, #f()), g);", true },
    { "int a = @g + #f(), b = g;", true },
    { "int a = 1, b = @g + #f();", true },
    { "x = @g + (k(), #f());", true },
    { "x = @g + _Generic((y), T: 1, default: 0) + #f();", true },
    // What C leaves open, but no code needs, or only as a whole.
    { "(*@h)(#f());", false },
    { "c ? a[@i] = #f() : 0;", false },
    { "x[#f()] = a @&& g;", false },
    { "h(#f(), a @&& g);", false },
    { "x = a[@i][#f()];", false },
    { "x = a[n`++].@x;", false },
    { "int a[2] = { @g, #f() };", false },
    { "struct S s = { .a = @g, .b = { 1, #f() } };", false },
    { "h(&(struct S){ @g, #f() });", false },
    // Stores.
    { "t[n`++] = @g;", true },
    { "t[(*n)`++] = *@p;", true },
    { "x = @g + n`++;", true },
    { "x = `--*n * @g;", true },
    { "x = (T)`--*@p;", false },
    { "h(@g, n`++);", true },
    { "h(n `= 5, @g);", true },
    { "x = @p[n`++];", true },
    { "x = (n `= 5) + @g;", true },
    { "x = a[@i] = b `= 5;", true },
    { "*p `= @g;", false },
    { "*p `= @g + 1;", false },
    { "*p `<<= @g;", false },
    { "a[@i] `= 5;", false },
    { "@p->n`++;", false },
    { "`++n[@p];", false },
    { "x = @g ? n`++ : 0;", false },
    { "x = c ? n `= 1 : @g;", false },
    { "x = (n`++, @g);", false },
    { "x = n`++ && @g;", false },
    { "x `= @g, n = 2;", false },
    { "int `x = @g;", false },
    { "int `x = 1, y = @g;", false },
};

static bool eq_test_order(void)
{
    uint32_t open = 0u;
    bool ok = true;
    for (size_t i = 0u; i < sizeof(eq_orders) / sizeof(eq_orders[0]); i += 1u)
    {
        static const char before[] = "void before(int a)\n{\n    if (a) { b[2] = 1; }\n}\n\nint f(int x)\n{\n    int q = 0;\n    ";
        const char* const text = eq_orders[i].text;
        char* const clean = (char*)malloc(sizeof(before) + strlen(text) + 32u);
        uint32_t length = (uint32_t)sizeof(before) - 1u;
        uint32_t read = 0u;
        uint32_t other = 0u;
        bool call = true;
        bool later = false;
        EqText t = { 0 };
        if (clean != NULL)
        {
            memcpy(clean, before, length);
            for (const char* c = text; *c != '\0'; c += 1)
            {
                const bool marks = strchr("^@#`", *c) != NULL;
                later = later || *c == '^';
                call = call && *c != '`';
                read = *c == '@' ? length : read;
                other = *c == '#' || *c == '`' ? length : other;
                clean[length] = *c;
                length += marks ? 0u : 1u;
            }
            memcpy(&clean[length], "\n    return 0;\n}\n", 18u);
            eq_mark_text(&t, clean);
        }
        const bool is_open = t.mark_count != 0u && eq_is_unordered(&t, read, other, call, later || read > other);
        open += is_open ? 1u : 0u;
        if (t.mark_count == 0u || is_open != eq_orders[i].open)
        {
            printf("wf_equiv: the order in '%s' is %s\n", text, t.mark_count == 0u ? "unreadable" : is_open ? "open" : "fixed");
            ok = false;
        }
        eq_free_text(&t);
    }
    printf("  order      %zu places in an expression, %u where C leaves the order open\n", sizeof(eq_orders) / sizeof(eq_orders[0]), open);
    return ok;
}

static const char eq_layout_text[] = "extern void ext_l(void*, void*, void*, void*); struct L { int x; char y; };\n"
                                     "long eq_layout(int n) { char a[10]; long b = n; struct L c; int d[7]; ext_l(a, &b, &c, d); return b; }\n";

static bool eq_write_text(const EqOptions* opt, const char* suffix, bool ours)
{
    char path[PATH_MAX];
    eq_unit_path(opt, 0u, suffix, path);
    FILE* const f = fopen(path, "w");
    bool ok = f != NULL;
    if (ok)
    {
        ok = fputs(eq_pair_head, f) >= 0;
        for (uint32_t i = 0u; i < BUSTER_EQ_PAIRS && ok; i += 1u)
        {
            ok = fprintf(f, "%s\n", ours ? eq_pairs[i].ours : eq_pairs[i].theirs) > 0;
        }
        ok = ok && fputs(eq_layout_text, f) >= 0;
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

static bool eq_test_pairs(const EqOptions* opt, EqLoaded* l)
{
    static EqRun run;
    EqUnit u = { .name = "pairs" };
    char why[2][160];
    char ours[PATH_MAX];
    char object[PATH_MAX];
    eq_unit_path(opt, 0u, "c", u.source);
    eq_unit_path(opt, 0u, "ours.c", ours);
    eq_unit_path(opt, 0u, eq_compilers[0], object);
    EqOptions alone = *opt;
    alone.ours[0] = NULL;
    alone.ours[1] = NULL;
    char* argv[] = { (char*)opt->clang, "-std=gnu17", "-w", "-O1", "-fno-strict-aliasing", "-fno-optimize-sibling-calls", "-fno-vectorize", "-fno-slp-vectorize", "-fcf-protection=none", "-fno-stack-protector", "-c", ours, "-o", object, NULL };
    bool ok = eq_write_text(opt, "c", false) && eq_write_text(opt, "ours.c", true) && eq_run_tool(argv, NULL, NULL);
    if (ok)
    {
        (void)eq_compile(&alone, 0u, &u, why);
        eq_list_units(opt, 0u, 1u);
    }
    const char* const wrong = !ok ? "the pairs don't compile" : why[0][0] != '\0' ? why[0] : eq_load_unit(opt, l, 0u, 0u);
    if (wrong != NULL)
    {
        printf("wf_equiv: %s\n", wrong);
    }
    eq_open_run(&run);
    uint32_t refused = 0u;
    uint32_t unsettled = 0u;
    ok = wrong == NULL;
    for (uint32_t i = 0u; i < BUSTER_EQ_PAIRS && wrong == NULL; i += 1u)
    {
        const EqPair* const p = &eq_pairs[i];
        uint32_t a = eq_function_by_name(&l->clang, p->name);
        for (uint32_t k = 0u; k < l->clang.data_count && a == UINT32_MAX; k += 1u)
        {
            a = strcmp(eq_symbol_name(&l->clang, l->clang.data[k]), p->name) == 0 ? l->clang.function_count + k : a;
        }
        EqResult r = { 0 };
        eq_judge_one(&run, l, a, NULL, &r);
        const enum EqVerdict v = (enum EqVerdict)r.verdict;
        const bool proved = v == EQ_PROVED || v == EQ_PROVED_TURNS;
        uint32_t data = 0u;
        for (uint32_t k = 0u; k < l->clang.data_count; k += 1u)
        {
            const char* const name = eq_symbol_name(&l->clang, l->clang.data[k]);
            const size_t length = strlen(p->name);
            EqResult d = { 0 };
            if (strncmp(name, p->name, length) == 0 && name[length] == '.')
            {
                eq_judge_one(&run, l, l->clang.function_count + k, NULL, &d);
                data += d.verdict == EQ_DIFFERS ? 1u : 0u;
            }
        }
        static const enum EqVerdict verdicts[128] = { ['='] = EQ_PROVED, ['3'] = EQ_PROVED_TURNS, ['p'] = EQ_PROVED_PART, ['!'] = EQ_DIFFERS, ['o'] = EQ_ORDER, ['w'] = EQ_WIDE, ['u'] = EQ_UNDEFINED, ['n'] = EQ_UNDECIDED };
        const char e = p->expected;
        const bool right = e == 'd' ? proved && data == 1u : data != 0u ? false : e == '?' ? !eq_is_proof(v) : e == 'c' ? proved && r.reordered : e == 'W' ? v == EQ_WIDE && r.reordered : v == verdicts[(uint8_t)e] && !r.reordered;
        refused += e != '=' && e != '3' && e != 'p' && e != 'c' && e != 'W' && right ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: the pair %s is '%s', %s\n", p->name, eq_verdict_names[v], r.why);
            ok = false;
        }
        // However few steps there are, two functions that are equal aren't different.
        for (uint64_t limit = 32u; limit <= 65536u && e == '=' && a < l->clang.function_count; limit += limit / 2u)
        {
            EqResult few = { 0 };
            run.limit = limit;
            eq_judge_one(&run, l, a, NULL, &few);
            unsettled += few.verdict == EQ_UNDECIDED ? 1u : 0u;
            if (few.verdict == EQ_DIFFERS || few.verdict == EQ_ORDER)
            {
                printf("wf_equiv: the pair %s with %llu steps is '%s', %s\n", p->name, (unsigned long long)limit, eq_verdict_names[few.verdict], few.why);
                ok = false;
            }
        }
        run.limit = BUSTER_EQ_TOTAL_STEPS;
    }
    printf("  pairs      %u pairs of functions or objects, %u of them refused, %u verdicts left open with too few steps\n", (uint32_t)BUSTER_EQ_PAIRS, refused, unsettled);
    return ok;
}

// Lines of clang's IR, and the call that must follow, if any.
typedef struct EqBoolCase EqBoolCase;
struct EqBoolCase
{
    const char* line;
    const char* call;
};

static const EqBoolCase eq_bool_cases[] = {
    { "  %loadedv = icmp ne i8 %0, 0, !dbg !7\n", "  call void @eq.is.bool(i8 zeroext %0), !dbg !7\n" },
    { "  %loadedv12 = icmp ne i8 %atomic-load3, 0\n", "  call void @eq.is.bool(i8 zeroext %atomic-load3)\n" },
    { "  %loadedv1.i.i7 = icmp ne i8 %12, 0, !dbg !7\n", "  call void @eq.is.bool(i8 zeroext %12), !dbg !7\n" }, // in an inlined function
    { "  %tobool = icmp ne i8 %0, 0, !dbg !7\n", "" },
    { "  %tobool = icmp ne i8 %loadedv, 0, !dbg !7\n", "" }, // a byte in a variable of that name
    { "  %loadedv.addr = icmp ne i8 %0, 0, !dbg !7\n", "" },
    { "  %loadedv = icmp ne i8 %0, 1, !dbg !7\n", "" },
    { "  %loadedv = icmp eq i8 %0, 0, !dbg !7\n", "" },
    { "  %loadedv = icmp ne i32 %0, 0, !dbg !7\n", "" },
    { "  %loadedv = trunc i8 %0 to i1, !dbg !7\n", "" }, // also of a _BitInt(1)
};

static bool eq_test_bools(void)
{
    static const char last[] = "declare void @eq.is.bool(i8 zeroext)\n";
    const uint32_t count = (uint32_t)(sizeof(eq_bool_cases) / sizeof(eq_bool_cases[0]));
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqBoolCase* const c = &eq_bool_cases[i];
        char wanted[256];
        char* marked = NULL;
        size_t length = 0u;
        FILE* const out = open_memstream(&marked, &length);
        const uint32_t calls = out != NULL ? eq_mark_bools(c->line, out) : 0u;
        const bool written = out != NULL && fclose(out) == 0;
        snprintf(wanted, sizeof(wanted), "%s%s%s", c->line, c->call, last);
        if (!written || strcmp(marked, wanted) != 0 || calls != (c->call[0] != '\0' ? 1u : 0u))
        {
            printf("wf_equiv: the IR with calls that tell the _Bools is %s", written ? marked : "missing\n");
            ok = false;
        }
        free(marked);
    }
    printf("  bools      %u lines of clang's IR, 3 of which load a _Bool\n", count);
    return ok;
}

// Reports of frames, and the least and the most that each slot has to be aligned to.
#define BUSTER_EQ_SLOTS 6u
typedef struct EqSlotCase EqSlotCase;
struct EqSlotCase
{
    const char* what;
    bool asks; // the unit's text has the word
    const char* ir;
    const char* report;
    uint32_t least[BUSTER_EQ_SLOTS];
    uint32_t most[BUSTER_EQ_SLOTS];
};

#define BUSTER_EQ_TWO_LONGS "define dso_local void @f() #0 {\n  %1 = alloca i64, align 16\n  %2 = alloca i64, align 8\n}\n"

// An array that clang aligns to 16 in any case, with what clang's debug information says of the variable and of the unit.
#define BUSTER_EQ_ARRAY(says, variable, kind) \
    "define dso_local void @f() #0 {\n  %a = alloca [16 x i8], align 16\n" says "}\n!0 = distinct !DICompileUnit(language: DW_LANG_C17, " kind ")\n" \
    "!1 = !DIBasicType(name: \"char\", size: 8)\n!2 = !DILocalVariable(name: \"a\", type: !1" variable ")\n"
#define BUSTER_EQ_SAYS "    #dbg_declare(ptr %a, !2, !DIExpression(), !0)\n"
#define BUSTER_EQ_FULL "emissionKind: FullDebug"
#define BUSTER_EQ_ARRAY_REPORT "Function: f\nOffset: [SP-8], Type: Spill, Align: 16, Size: 8\nOffset: [SP-32], Type: Variable, Align: 16, Size: 16\n"

static const EqSlotCase eq_slot_cases[] = {
    { "an array in a unit that asks for no alignment", false, BUSTER_EQ_ARRAY("", "", "emissionKind: NoDebug"), BUSTER_EQ_ARRAY_REPORT, { 1u, 1u }, { 1u, 1u } },
    { "an array that asks for none", true, BUSTER_EQ_ARRAY(BUSTER_EQ_SAYS, "", BUSTER_EQ_FULL), BUSTER_EQ_ARRAY_REPORT, { 1u, 1u }, { 1u, 1u } },
    { "an array that asks for 16", true, BUSTER_EQ_ARRAY(BUSTER_EQ_SAYS, ", align: 128", BUSTER_EQ_FULL), BUSTER_EQ_ARRAY_REPORT, { 1u, 16u }, { 1u, 16u } },
    // Where clang should say and doesn't, for the unit or for the variable, the array may ask for 16.
    { "an array without debug information", true, BUSTER_EQ_ARRAY("", "", "emissionKind: LineTablesOnly"), BUSTER_EQ_ARRAY_REPORT, { 1u, 1u }, { 1u, 16u } },
    { "an array in debug information of another form", true, BUSTER_EQ_ARRAY(BUSTER_EQ_SAYS, "", "emissionKind: Full"), BUSTER_EQ_ARRAY_REPORT, { 1u, 1u }, { 1u, 16u } },
    { "an array that isn't declared", true, BUSTER_EQ_ARRAY("", "", BUSTER_EQ_FULL), BUSTER_EQ_ARRAY_REPORT, { 1u, 1u }, { 1u, 16u } },
    { "registers and temporaries as large as the locals", false, BUSTER_EQ_TWO_LONGS,
      "Function: f\nOffset: [SP-8], Type: Spill, Align: 16, Size: 8\nOffset: [SP-16], Type: Spill, Align: 16, Size: 8\nOffset: [SP-32], Type: Variable, Align: 16, Size: 8\n"
      "Offset: [SP-40], Type: Variable, Align: 8, Size: 8\nOffset: [SP-48], Type: Spill, Align: 8, Size: 8\n",
      { 1u, 1u, 16u, 8u, 1u }, { 1u, 1u, 16u, 8u, 1u } },
    { "the same in a report with other names", false, BUSTER_EQ_TWO_LONGS,
      "Function: f\nOffset: [SP-8], Type: S, Align: 16, Size: 8\nOffset: [SP-16], Type: S, Align: 16, Size: 8\nOffset: [SP-32], Type: V, Align: 16, Size: 8\n"
      "Offset: [SP-40], Type: V, Align: 8, Size: 8\nOffset: [SP-48], Type: S, Align: 8, Size: 8\n",
      { 1u, 1u, 1u, 1u, 1u }, { 1u, 16u, 16u, 16u, 8u } },
    { "a local without a size", false, "%struct.E = type {}\ndefine dso_local void @f() #0 {\n  %1 = alloca %struct.E, align 1\n  %2 = alloca i64, align 16\n  %3 = alloca i64, align 8\n}\n",
      "Function: f\nOffset: [SP-8], Type: Spill, Align: 16, Size: 8\nOffset: [SP-9], Type: Variable, Align: 1, Size: 1\nOffset: [SP-32], Type: Variable, Align: 16, Size: 8\n"
      "Offset: [SP-40], Type: Variable, Align: 8, Size: 8\n",
      { 1u, 1u, 16u, 8u }, { 1u, 1u, 16u, 8u } },
    { "a slot that isn't in the IR", false, BUSTER_EQ_TWO_LONGS,
      "Function: f\nOffset: [SP-8], Type: Spill, Align: 16, Size: 8\nOffset: [SP-16], Type: Variable, Align: 16, Size: 8\nOffset: [SP-20], Type: Variable, Align: 4, Size: 4\n"
      "Offset: [SP-32], Type: Variable, Align: 8, Size: 8\n",
      { 8u, 8u, 1u, 8u }, { 16u, 16u, 1u, 16u } },
    { "an argument on the stack", false, "%struct.T = type { [3 x i64] }\ndefine dso_local void @f(ptr noundef byval(%struct.T) align 8 %0) #0 {\n  %2 = alloca [3 x i64], align 16\n}\n",
      "Function: f\nOffset: [SP+0], Type: Variable, Align: 16, Size: 24\nOffset: [SP-8], Type: Spill, Align: 16, Size: 8\nOffset: [SP-32], Type: Variable, Align: 16, Size: 24\n",
      { 8u, 1u, 8u }, { 8u, 1u, 8u } },
};

// Which local a slot is has to be found by its size, so it is open sometimes, and then the most that it can ask for has to be known as well.
static bool eq_test_slots(void)
{
    const uint32_t count = (uint32_t)(sizeof(eq_slot_cases) / sizeof(eq_slot_cases[0]));
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqSlotCase* const c = &eq_slot_cases[i];
        EqFacts f = { .asks = c->asks };
        eq_read_ir(&f, strdup(c->ir));
        eq_read_layout(&f, strdup(c->report));
        const EqIrFunction* const fn = eq_find_function(&f, "f", 1u);
        bool same = fn != NULL && fn->slot_count != 0u && fn->slot_count <= BUSTER_EQ_SLOTS;
        for (uint32_t k = 0u; k < BUSTER_EQ_SLOTS && same; k += 1u)
        {
            const EqSlot* const slot = k < fn->slot_count ? &((const EqSlot*)f.slots.data)[fn->slot_first + k] : NULL;
            same = (slot != NULL ? slot->align : 0u) == c->least[k] && (slot != NULL ? slot->most : 0u) == c->most[k];
            if (!same)
            {
                printf("wf_equiv: %s: slot %u has to be aligned to %u at least and %u at most, not %u and %u\n", c->what, k, slot != NULL ? slot->align : 0u, slot != NULL ? slot->most : 0u,
                       c->least[k], c->most[k]);
            }
        }
        if (fn == NULL)
        {
            printf("wf_equiv: %s: the function isn't found\n", c->what);
        }
        ok = ok && same;
        eq_free_facts(&f);
    }
    printf("  slots      how far those of %u frames have to be aligned, four of which leave that open\n", count);
    return ok;
}

// clang's report of a frame must have a slot of each local's size, apart from the others, where the code has the local.
static bool eq_test_layout(const EqLoaded* l)
{
    static const uint32_t sizes[4] = { 10u, 8u, 8u, 28u };
    static const uint8_t registers[4] = { EQ_RDI, EQ_RSI, EQ_RDX, EQ_RCX };
    const EqIrFunction* const fn = eq_find_function(&l->facts, "eq_layout", 9u);
    const uint32_t f = eq_function_by_name(&l->clang, "eq_layout");
    bool ok = fn != NULL && f != UINT32_MAX;
    uint32_t found = 0u;
    for (uint32_t k = 0u; k < 4u && ok; k += 1u)
    {
        // The argument of the call is the local's address, from %rbp, which is 8 below the stack pointer at entry.
        const EqFunction* const code = &l->clang.functions[f];
        int64_t at = 0;
        for (uint32_t i = 0u; i < code->count; i += 1u)
        {
            const EqInsn* const in = &l->clang.insns[code->first + i];
            at = in->op == EQ_X_LEA && in->v[0].base == EQ_RBP && in->v[1].reg == registers[k] ? in->v[0].value - 8 : at;
        }
        for (uint32_t i = 0u; i < fn->slot_count; i += 1u)
        {
            const EqSlot* const slot = &((const EqSlot*)l->facts.slots.data)[fn->slot_first + i];
            found += slot->at == at && slot->bytes == sizes[k] ? 1u : 0u;
        }
    }
    ok = ok && found == 4u;
    // The pairs' text has `_Alignas`, so the IR has to say what asks for it.
    const bool says = l->facts.asks && l->facts.tells;
    if (!says)
    {
        printf("wf_equiv: %s\n", l->facts.asks ? "clang's debug information isn't in the IR" : "nothing in the pairs' text asks for an alignment");
    }
    printf(ok ? "  layout     clang's report has the four locals of a frame, each with its size where the code has it\n" : "wf_equiv: clang's report of the frame isn't as expected (%u of 4 locals)\n", found);
    return ok && says;
}

// The instructions of the pairs' two objects, and of those that UNITS give, on this processor.
static bool eq_test_processor(const EqOptions* opt, const EqLoaded* pairs, const EqUnit* units, uint32_t unit_count)
{
    static EqCpuTest t;
    static EqRun run;
    char name[64];
    eq_open_run(&run);
    run.explain = opt->all;
    eq_open_cpu_test(&t, &run);
    eq_cpu_test_object(&t, &pairs->clang);
    eq_cpu_test_object(&t, &pairs->ours);
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        char why[2][160];
        (void)eq_compile(opt, u + 1u, &units[u], why);
        eq_list_units(opt, u + 1u, 1u);
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            EqObject ob;
            char path[PATH_MAX];
            eq_unit_path(opt, u + 1u, k == 0u ? "clang.o" : eq_compilers[k - 1u], path);
            if (access(path, R_OK) == 0)
            {
                eq_open_object(&ob, path);
                if (ob.o.error[0] == '\0')
                {
                    eq_cpu_test_object(&t, &ob);
                }
                eq_close_object(&ob);
            }
        }
    }
    eq_cpu_name(name);
    printf("  processor  %u forms of instructions, %u that aren't tested, on %s\n", t.tested, t.skipped, name);
    return t.failed == 0u && t.tested > 100u;
}

// ---------------------------------------------------------------------------
// The report and the list of known differences
// ---------------------------------------------------------------------------

// Results of five functions, EQ_VERDICTS for one that ours leaves out, and whether they are as eq_report_list expects.
typedef struct EqReportCase EqReportCase;
struct EqReportCase
{
    const char* what;
    uint8_t verdicts[5];
    bool expected;
};

static const char eq_report_list[] = "# a comment\n"
                                     "g/u\tcc\ta_*2\tdiffers\ttwo functions\n"
                                     "g/u\tboth\tb\torder\tone\n"
                                     "g\tcc\t-\tat least\t1\n"
                                     "g\tcc\t-\tat least to 3 turns\t2\n";

static const EqReportCase eq_report_cases[] = {
    { "just what the list has", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_PROVED_TURNS }, true },
    { "a function that ours leaves out", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_VERDICTS, EQ_PROVED_TURNS }, true },
    { "a function more that differs", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_DIFFERS }, false },
    { "one fewer of a name with *", { EQ_DIFFERS, EQ_PROVED, EQ_ORDER, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "another class than the line's", { EQ_DIFFERS, EQ_DIFFERS, EQ_DIFFERS, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a line that doesn't happen", { EQ_DIFFERS, EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a weaker proof", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED_TURNS, EQ_PROVED_TURNS }, false },
    { "a lost proof to 3 turns", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_UNDECIDED }, false },
    { "an input that can't be read", { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_UNREADABLE }, false },
};

static bool eq_write_file(const char* path, const char* text)
{
    FILE* const f = fopen(path, "w");
    const bool put = f != NULL && fputs(text, f) >= 0;
    return f != NULL && fclose(f) == 0 && put;
}

// Runs a report in a process of its own, without its output. Returns what it returned, or false if it didn't end.
static bool eq_is_fine(const EqOptions* opt, const EqUnit* units, const EqResult* results, uint32_t count)
{
    static const EqUnitState states[1];
    int status = 1;
    (void)fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0)
    {
        const bool quiet = freopen("/dev/null", "w", stdout) != NULL;
        const bool fine = results != NULL ? eq_report(opt, units, 1u, states, results, count) : eq_run_units(opt, units, 1u);
        _exit(quiet && fine ? 0 : 1);
    }
    return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Whether each fault fails the run: one in the results, or a file of a unit that can't be read.
static bool eq_test_reports(const EqOptions* opt)
{
    static const char* const names[5] = { "a_1", "a_2", "b", "c", "d" };
    static const char* const spoils[] = { NULL, "ll", "layout", "clang.o", "cc" };
    static const char text[] = "extern void use(int*); int f(int x) { int a[4] = { x }; use(a); return a[1]; }\n";
    const uint32_t cases = sizeof(eq_report_cases) / sizeof(eq_report_cases[0]);
    const uint32_t files = sizeof(spoils) / sizeof(spoils[0]);
    char list[PATH_MAX];
    EqUnit unit = { .name = "g/u" };
    snprintf(list, sizeof(list), "%s/known", opt->dir);
    snprintf(unit.source, sizeof(unit.source), "%s/report.c", opt->dir);
    bool ok = eq_write_file(list, eq_report_list) && eq_write_file(unit.source, text);
    uint32_t planted = 0u;
    uint32_t caught = 0u;
    for (uint32_t i = 0u; i < cases; i += 1u)
    {
        EqResult results[5];
        memset(results, 0, sizeof(results));
        for (uint32_t k = 0u; k < 5u; k += 1u)
        {
            results[k].verdict = eq_report_cases[i].verdicts[k];
            results[k].left_out = results[k].verdict == EQ_VERDICTS;
            results[k].used = !results[k].left_out;
            snprintf(results[k].name, sizeof(results[k].name), "%s", names[k]);
        }
        const EqOptions o = { .clang = opt->clang, .ours = { opt->clang, NULL }, .known = list };
        const bool right = eq_is_fine(&o, &unit, results, 5u) == eq_report_cases[i].expected;
        ok = ok && right;
        planted += eq_report_cases[i].expected ? 0u : 1u;
        caught += right && !eq_report_cases[i].expected ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: the report is wrong for %s\n", eq_report_cases[i].what);
        }
    }
    for (uint32_t i = 0u; i < files; i += 1u)
    {
        EqOptions o = { .clang = opt->clang, .ours = { opt->clang, NULL }, .objdump = opt->objdump, .jobs = 1u, .spoil = spoils[i] };
        snprintf(o.dir, sizeof(o.dir), "%s", opt->dir);
        const bool right = eq_is_fine(&o, &unit, NULL, 0u) == (spoils[i] == NULL);
        ok = ok && right;
        planted += spoils[i] != NULL ? 1u : 0u;
        caught += right && spoils[i] != NULL ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: a run %s%s\n", spoils[i] != NULL ? "passes without the file " : "fails with all its files", spoils[i] != NULL ? spoils[i] : "");
        }
    }
    printf("  reports    %u of %u planted faults fail the run\n", caught, planted);
    return ok;
}

// ---------------------------------------------------------------------------
// Symbols
// ---------------------------------------------------------------------------

// Two files, and whether the second one's object has the right symbols and needs no wrong one.
typedef struct EqSymbolCase EqSymbolCase;
struct EqSymbolCase
{
    const char* what;
    const char* theirs;
    const char* ours;
    bool expected;
};

#define BUSTER_EQ_STATIC "static int h(int x) { return x + 1; } int f(int x) { return h(x); }"

static const EqSymbolCase eq_symbol_cases[] = {
    { "a function that ours inlines", BUSTER_EQ_STATIC, "int f(int x) { return x + 1; }", true },
    { "a function that ours calls and doesn't have", BUSTER_EQ_STATIC, "int h(int); int f(int x) { return h(x); }", false },
    { "a function that ours makes public", BUSTER_EQ_STATIC, "int h(int x) { return x + 1; } int f(int x) { return h(x); }", false },
    { "a public function that ours leaves out", "int h(void) { return 1; } int f(void) { return 2; }", "int f(void) { return 2; }", false },
    { "an object that ours uses and doesn't have", "static int v[9]; int* f(void) { return v; }", "extern int v[]; int* f(void) { return v; }", false },
    { "a call that never runs", "int h(int); int f(int x) { return x; }", "int h(int); int f(int x) { while (0) { h(x); } return x; }", false },
    { "a call in a function that only ours has", "int f(int x) { return x; }", "int h(int); static __attribute__((used)) int g(int x) { return h(x); } int f(int x) { return x; }", true },
    { "a call of memcpy instead of loads", "void f(long* a, long* b) { *a = *b; }", "void f(long* a, long* b) { __builtin_memcpy(a, b, *b); }", true },
    { "a weak function that ours makes strong", "__attribute__((weak)) int f(void) { return 2; }", "int f(void) { return 2; }", false },
    { "a weak function of others that ours has to have", "__attribute__((weak)) int h(void); int f(void) { return h != 0 ? h() : 0; }", "int h(void); int f(void) { return h(); }", false },
    { "a hidden function that ours shows", "__attribute__((visibility(\"hidden\"))) int f(void) { return 2; }", "int f(void) { return 2; }", false },
    { "an object that ours makes a thread's", "int v; int f(void) { return v; }", "_Thread_local int v; int f(void) { return v; }", false },
};

static bool eq_test_symbols(const EqOptions* opt)
{
    const uint32_t cases = sizeof(eq_symbol_cases) / sizeof(eq_symbol_cases[0]);
    char source[PATH_MAX + 16];
    char object[PATH_MAX + 16];
    uint32_t refused = 0u;
    bool ok = true;
    snprintf(source, sizeof(source), "%s/symbols.c", opt->dir);
    snprintf(object, sizeof(object), "%s/symbols.o", opt->dir);
    for (uint32_t i = 0u; i < cases; i += 1u)
    {
        const EqSymbolCase* const p = &eq_symbol_cases[i];
        char* argv[] = { (char*)opt->clang, "-w", "-c", source, "-o", object, NULL };
        EqObject obs[2];
        char why[160] = "an object can't be read";
        bool have = true;
        memset(obs, 0, sizeof(obs));
        for (uint32_t s = 0u; s < 2u && have; s += 1u)
        {
            have = eq_write_file(source, s == 0u ? p->theirs : p->ours) && eq_run_tool(argv, NULL, NULL);
            obs[s].o.file = have ? wf_corpus_read_file(object, &obs[s].o.file_bytes) : NULL;
            const uint32_t symtab = obs[s].o.file != NULL ? eq_read_sections(&obs[s]) : 0u;
            have = symtab != 0u;
            if (have)
            {
                eq_read_symbols(&obs[s]);
                eq_read_relocations(&obs[s], symtab);
                have = obs[s].o.error[0] == '\0';
            }
        }
        const bool right = have && eq_same_symbols(&obs[0], &obs[1], why, sizeof(why)) == p->expected;
        ok = ok && right;
        refused += right && !p->expected ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: %s is %s: %s\n", p->what, p->expected ? "refused" : "accepted", why);
        }
        eq_close_object(&obs[0]);
        eq_close_object(&obs[1]);
    }
    printf("  symbols    %u pairs of objects, %u of them refused\n", cases, refused);
    return ok;
}

static bool eq_self_test(const EqOptions* opt, const EqUnit* units, uint32_t unit_count)
{
    static EqLoaded l;
    bool ok = eq_test_rules(opt->jobs);
    ok = eq_test_pairs(opt, &l) && ok;
    ok = eq_test_bools() && ok;
    ok = eq_test_slots() && ok;
    ok = eq_test_layout(&l) && ok;
    ok = eq_test_order() && ok;
    ok = eq_test_reports(opt) && ok;
    ok = eq_test_symbols(opt) && ok;
    ok = eq_test_processor(opt, &l, units, unit_count) && ok;
    printf("[SELF-TEST wf_equiv] %s\n", ok ? "PASS" : "FAIL");
    return ok;
}
