// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The self-test of wf_equiv (#6249), which includes this file.
//
//   eq_test_rules       values, memory and conditions made at random, together with what they are in one world where every
//                       variable has a value: no rule may say anything that is wrong there
//   eq_test_pairs       pairs of functions or static objects that are equal, and pairs that aren't: one for each rule, which must
//                       refuse it
//   eq_test_versions    pairs of two versions of a kernel, in the same way
//   eq_test_signals     what a proof doesn't say of a comparison of floating-point numbers, on the processor
//   eq_test_layers      small vector layers and lists of them, and eq_test_proofs, eq_test_written_layer and eq_test_immediates the parts of
//                       that: which proofs an operation needs, what is written for it, and which immediates there are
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
    q->lanes = (eq_random() & 1u) != 0u; // as for kernels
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
// static object, 'u' undefined on every path, 'n' not known, 'j' not known because of an indirect jump.
typedef struct EqPair EqPair;
struct EqPair
{
    const char* name;
    char expected;
    const char* theirs;
    const char* ours;
};

#define BUSTER_EQ_ASM(name, body) "__asm__(\".text\\n.globl " name "\\n.type " name ",@function\\n" name ":\\n" body "\\n.size " name ", . - " name "\\n\");"

// Points p to the byte FIRST, before SECOND, in a section whose entries of one byte the linker may fold.
#define BUSTER_EQ_ONE_BYTE(label, first, second) \
    "__asm__(\".pushsection .rodata.cst1,\\\"aM\\\",@progbits,1\\n.L" label ": .byte " first ", " second "\\n.popsection\\n leaq .L" label "(%%rip), %0\" : \"=r\"(p));"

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
    // A quotient by a constant as a product: with the right factor and shift, one too small, one too far, without what a negative number needs, and for more
    // numbers than the factor is good for.
    { "product", '=', "unsigned product(unsigned x) { return x / 10; }", "unsigned product(unsigned x) { return (unsigned)((ul)x * 0xcccccccdul >> 35); }" },
    { "product_factor", '!', "unsigned product_factor(unsigned x) { return x / 10; }", "unsigned product_factor(unsigned x) { return (unsigned)((ul)x * 0xccccccccul >> 35); }" },
    { "product_shift", '!', "unsigned product_shift(unsigned x) { return x / 10; }", "unsigned product_shift(unsigned x) { return (unsigned)((ul)x * 0xcccccccdul >> 36); }" },
    { "product_near", '?', "unsigned product_near(unsigned x) { return x / 7; }", "unsigned product_near(unsigned x) { return (unsigned)((ul)x * 0x92492493ul >> 34); }" },
    { "product_signed", '=', "int product_signed(int x) { return x / 7; }", "int product_signed(int x) { return (int)(((long)x * 0x92492493l >> 34) + (long)((unsigned)x >> 31)); }" },
    { "product_down", '!', "int product_down(int x) { return x / 7; }", "int product_down(int x) { return (int)((long)x * 0x92492493l >> 34); }" },
    { "product_wide", '=', "ul product_wide(ul x) { return x / 10; }", "ul product_wide(ul x) { return (ul)((unsigned __int128)x * 0xcccccccccccccccdul >> 64) >> 3; }" },
    { "product_wide_near", '?', "ul product_wide_near(ul x) { return x / 10; }", "ul product_wide_near(ul x) { return (ul)((unsigned __int128)x * 0xccccccccccccccccul >> 64) >> 3; }" },
    { "product_carry", '=', "ul product_carry(ul x) { return x / 7; }", "ul product_carry(ul x) { return (((x - (ul)((unsigned __int128)x * 0x2492492492492493ul >> 64)) >> 1) + (ul)((unsigned __int128)x * 0x2492492492492493ul >> 64)) >> 2; }" },
    { "product_no_carry", '!', "ul product_no_carry(ul x) { return x / 7; }", "ul product_no_carry(ul x) { return (ul)((unsigned __int128)x * 0x2492492492492493ul >> 64) >> 2; }" },
    { "product_three", '=', "long product_three(long x) { return x / 3; }", "long product_three(long x) { return (long)((__int128)x * 0x5555555555555556l >> 64) + (long)((ul)x >> 63); }" },
    { "product_minus", '=', "long product_minus(long x) { return x / -3; }", "long product_minus(long x) { return -((long)((__int128)x * 0x5555555555555556l >> 64) + (long)((ul)x >> 63)); }" },
    // 4 times this number less 2^66 is 1 (#7223), but it is more than a signed number can be, and as one it is negative.
    { "product_large", '!', "long product_large(long x) { return x / -3689348814741910323l; }",
      BUSTER_EQ_ASM("product_large", "movl $5, %eax\\n imulq %rdi\\n sarq $2, %rdx\\n shrq $63, %rdi\\n leaq (%rdx,%rdi), %rax\\n retq") },
    { "product_byte", '=', "unsigned product_byte(unsigned x) { return (x & 255) / 10u; }", "unsigned product_byte(unsigned x) { return (unsigned)((ul)(x & 255) * 205ul >> 11); }" },
    { "product_short", '!', "unsigned product_short(unsigned x) { return (x & 65535) / 10u; }", "unsigned product_short(unsigned x) { return (unsigned)((ul)(x & 65535) * 205ul >> 11); }" },
    { "product_rest", '=', "unsigned product_rest(unsigned x) { return x % 1000; }", "unsigned product_rest(unsigned x) { return x - (unsigned)((ul)x * 0x10624dd3ul >> 38) * 1000; }" },
    { "product_rest_bad", '!', "unsigned product_rest_bad(unsigned x) { return x % 1000; }", "unsigned product_rest_bad(unsigned x) { return x - (unsigned)((ul)x * 0x10624dd3ul >> 38) * 1001; }" },
    { "product_even", '=', "ul product_even(ul x) { return x / 28; }", "ul product_even(ul x) { return (ul)((unsigned __int128)(x >> 2) * 0x4924924924924925ul >> 64) >> 1; }" },
    { "product_twice", '!', "ul product_twice(ul x) { return x / 28; }", "ul product_twice(ul x) { return (ul)((unsigned __int128)(x >> 2) * 0x4924924924924925ul >> 64); }" },
    { "code_missing", '!', "int code_missing(int x) { return x; }", BUSTER_EQ_ASM("code_missing", "") },
    // A conditional move between two places of one array is the branch that clang's code has, and leaves the array in the frame (#7020).
    { "place_moved", '=', "int place_moved(int c) { int a[2]; int* p = c >= 0 ? a + 1 : a; return (int)((char*)p - (char*)a); }",
      BUSTER_EQ_ASM("place_moved", "leaq -16(%rsp), %rax\\n leaq -12(%rsp), %rcx\\n testl %edi, %edi\\n cmovnsq %rcx, %rax\\n leaq -16(%rsp), %rdx\\n subq %rdx, %rax\\n retq") },
    { "place_moved_back", '!', "int place_moved_back(int c) { int a[2]; int* p = c >= 0 ? a + 1 : a; return (int)((char*)p - (char*)a); }",
      BUSTER_EQ_ASM("place_moved_back", "leaq -16(%rsp), %rax\\n leaq -12(%rsp), %rcx\\n testl %edi, %edi\\n cmovsq %rcx, %rax\\n leaq -16(%rsp), %rdx\\n subq %rdx, %rax\\n retq") },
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
    // Constants of clang's without a name that start with the same bytes and a zero: its tables for ?: beside a vector, whose sum the checker
    // leaves open, and wide strings.
    { "choices", 'n', "typedef float V4f __attribute__((vector_size(16))); V4f choices(V4f v, int a, int b) { v += a ? 1.0f : 2.0f; v += b ? 3.0f : 4.0f; return v; }",
      BUSTER_EQ_ASM("choices", "movl $0x3f800000, %eax\\n movl $0x40000000, %ecx\\n testl %edi, %edi\\n cmovel %ecx, %eax\\n movd %eax, %xmm1\\n shufps $0, %xmm1, %xmm1\\n addps %xmm1, %xmm0\\n"
                               " movl $0x40400000, %eax\\n movl $0x40800000, %ecx\\n testl %esi, %esi\\n cmovel %ecx, %eax\\n movd %eax, %xmm1\\n shufps $0, %xmm1, %xmm1\\n addps %xmm1, %xmm0\\n retq") },
    { "wide_texts", '=', "void wide_texts(void) { ext_p((int*)L\"ab\"); ext_p((int*)L\"ac\"); }", "void wide_texts(void) { int* p = (int*)L\"ac\"; ext_p((int*)L\"ab\"); ext_p(p); }" },
    { "wide_texts_bad", '!', "void wide_texts_bad(void) { ext_p((int*)L\"ab\"); ext_p((int*)L\"ac\"); }", "void wide_texts_bad(void) { ext_p((int*)L\"ac\"); ext_p((int*)L\"ab\"); }" },
    // Zeros inside, in sections that the linker folds by entries of 4 and 16 bytes and in one that it doesn't fold. The last start with one.
    { "split_texts", '=', "void split_texts(void) { ext_s(\"a\\0b\"); ext_s(\"a\\0c\"); ext_s(\"a\\0bcd\"); ext_s(\"a\\0bce\"); }", "void split_texts(void) { const char* p = \"a\\0bce\"; ext_s(\"a\\0b\"); ext_s(\"a\\0c\"); ext_s(\"a\\0bcd\"); ext_s(p); }" },
    { "split_text_4_bad", '!', "void split_text_4_bad(void) { ext_s(\"a\\0b\"); ext_s(\"a\\0c\"); }", "void split_text_4_bad(void) { ext_s(\"a\\0c\"); ext_s(\"a\\0b\"); }" },
    { "split_text_6_bad", '!', "void split_text_6_bad(void) { ext_s(\"a\\0bcd\"); ext_s(\"a\\0bce\"); }", "void split_text_6_bad(void) { ext_s(\"a\\0bce\"); ext_s(\"a\\0bcd\"); }" },
    { "split_text_one_bad", '!', "void split_text_one_bad(void) { ext_s(\"\\0abcd\"); }", "void split_text_one_bad(void) { ext_s(\"\\0abce\"); }" },
    { "split_text_end_bad", '!', "void split_text_end_bad(void) { ext_s(\"xy\\0bcd\" + 1); }", "void split_text_end_bad(void) { ext_s(\"xy\\0bce\" + 1); }" },
    { "split_wide_bad", '!', "void split_wide_bad(void) { ext_p((int*)L\"a\\0bcd\"); }", "void split_wide_bad(void) { ext_p((int*)L\"a\\0bce\"); }" },
    // Ours points into a string of its own, whose end isn't known.
    { "text_rest", '=', "void text_rest(void) { ext_s(\"XY\" + 1); ext_s(\"rs\\0tuvw\" + 1); }", "void text_rest(void) { ext_s(\"Y\"); ext_s(\"qrs\\0tuvw\" + 2); }" },
    { "text_rest_bad", '!', "void text_rest_bad(void) { ext_s(\"rs\\0tuvw\" + 1); }", "void text_rest_bad(void) { ext_s(\"qrs\\0tuvx\" + 2); }" },
    // Ours are entries of their own, which the linker may put apart: together they have the bytes of clang's one constant.
    { "text_apart_bad", '!', "void text_apart_bad(void) { ext_s(\"ab\\0xy\"); }", BUSTER_EQ_ASM("text_apart_bad", "pushq %rax\\n leaq 1f(%rip), %rdi\\n callq ext_s@PLT\\n popq %rax\\n retq\\n .pushsection .rodata.str1.1, \\\"aMS\\\", @progbits, 1\\n 1: .asciz \\\"ab\\\"\\n .asciz \\\"xy\\\"\\n .popsection") },
    { "text_together", '=', "void text_together(void) { ext_s(\"ab\\0xy\"); }", BUSTER_EQ_ASM("text_together", "pushq %rax\\n leaq 1f(%rip), %rdi\\n callq ext_s@PLT\\n popq %rax\\n retq\\n .pushsection .rodata, \\\"a\\\", @progbits\\n 1: .ascii \\\"ab\\\\0xy\\\\0\\\"\\n .popsection") },
    // Entries of one byte have neither a zero nor what comes next.
    { "one_byte", '=', "void one_byte(void) { const char* p; " BUSTER_EQ_ONE_BYTE("one_byte_a", "5", "7") " ext_s(p); }", "void one_byte(void) { const char* p; " BUSTER_EQ_ONE_BYTE("one_byte_a", "5", "9") " ext_s(p); }" },
    { "one_byte_bad", '!', "void one_byte_bad(void) { const char* p; " BUSTER_EQ_ONE_BYTE("one_byte_b", "0", "7") " ext_s(p); }", "void one_byte_bad(void) { const char* p; " BUSTER_EQ_ONE_BYTE("one_byte_b", "6", "7") " ext_s(p); }" },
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
    // Unlike a constant table, the load alone doesn't tell us that these are the only two destinations.
    { "labels_volatile", '=', "int labels_volatile(unsigned i) { static void* volatile t[2] = { &&a, &&b }; goto *t[i & 1]; a: return 1; b: return 2; }",
      "int labels_volatile(unsigned i) { static void* volatile t[2] = { &&a, &&b }; goto *t[i & 1]; a: return 1; b: return 2; }" },
    // And the first values of objects by themselves, with all that they lead to.
    { "data_literal", '=', "int* data_literal = (int[]){ 1, 2, 3 };", "int* data_literal = (int[]){ 1, 2, 3 };" },
    { "data_literal_bad", '!', "int* data_literal_bad = (int[]){ 1, 2, 3 };", "int* data_literal_bad = (int[]){ 1, 2, 4 };" },
    { "data_string_bad", '!', "const char* data_string_bad[2] = { \"one\", \"two\" };", "const char* data_string_bad[2] = { \"one\", \"twO\" };" },
    // As text_apart_bad: the linker may move what is behind the first of ours.
    { "data_text_apart_bad", '!', "const char* data_text_apart_bad[1] = { \"ab\\0xy\" };", BUSTER_EQ_DATA("data_text_apart_bad", "8", ".quad 1f\\n .pushsection .rodata.str1.1, \\\"aMS\\\", @progbits, 1\\n 1: .asciz \\\"ab\\\"\\n .asciz \\\"xy\\\"\\n .popsection") },
    { "data_text_together", '=', "const char* data_text_together[1] = { \"ab\\0xy\" };", BUSTER_EQ_DATA("data_text_together", "8", ".quad 1f\\n .pushsection .rodata, \\\"a\\\", @progbits\\n 1: .ascii \\\"ab\\\\0xy\\\\0\\\"\\n .popsection") },
    { "data_list", '=', "struct L1 { int v; struct L1* next; } data_list = { 1, &(struct L1){ 2, &(struct L1){ 3, &data_list } } };", "struct L1 { int v; struct L1* next; } data_list = { 1, &(struct L1){ 2, &(struct L1){ 3, &data_list } } };" },
    { "data_list_bad", '!', "struct L2 { int v; struct L2* next; } data_list_bad = { 1, &(struct L2){ 2, &(struct L2){ 3, 0 } } };", "struct L2 { int v; struct L2* next; } data_list_bad = { 1, &(struct L2){ 2, &(struct L2){ 4, 0 } } };" },
    { "data_function_bad", '!', "static int df1(int x) { return x; } static int df2(int x) { return -x; } int (*data_function_bad[2])(int) = { df1, df2 };", "static int df1(int x) { return x; } static int df2(int x) { return -x; } int (*data_function_bad[2])(int) = { df2, df1 };" },
    { "data_apart", '=', "int* data_apart[2] = { (int[]){ 1, 2 }, (int[]){ 2, 3 } };", BUSTER_EQ_DATA("data_apart", "16", ".quad 1f, 2f\\n 1: .long 1, 2\\n 2: .long 2, 3") },
    { "data_end", '=', "static int de[2] = { 1, 2 }; int* data_end[2] = { de, de + 2 };", "static int de[2] = { 1, 2 }; int* data_end[2] = { de, de + 2 };" },
    { "data_end_bad", '!', "static int db[2] = { 1, 2 }; int* data_end_bad[2] = { db, db + 2 };", "static int db[2] = { 1, 2 }; int* data_end_bad[2] = { db, db + 1 };" },
    { "data_shared", '!', "int* data_shared[2] = { (int[]){ 1, 2 }, (int[]){ 2, 3 } };", BUSTER_EQ_DATA("data_shared", "16", ".quad 1f, 1f + 4\\n 1: .long 1, 2, 3") },
    // Variable-count rotations, double shifts and SSE vector shifts (#6469).
    { "rotl32_var", '=', "unsigned rotl32_var(unsigned x, unsigned n) { return __builtin_rotateleft32(x, n); }", "unsigned rotl32_var(unsigned x, unsigned n) { return (x << (n & 31u)) | (x >> ((0u - n) & 31u)); }" },
    { "rotl32_var_bad_dir", '!', "unsigned rotl32_var_bad_dir(unsigned x, unsigned n) { return __builtin_rotateleft32(x, n); }", "unsigned rotl32_var_bad_dir(unsigned x, unsigned n) { return __builtin_rotateright32(x, n); }" },
    { "rotl32_var_bad_cnt", '!', "unsigned rotl32_var_bad_cnt(unsigned x, unsigned n) { return __builtin_rotateleft32(x, n); }", "unsigned rotl32_var_bad_cnt(unsigned x, unsigned n) { return __builtin_rotateleft32(x, n + 1u); }" },
    { "rotr64_var", '=', "unsigned long rotr64_var(unsigned long x, unsigned n) { return __builtin_rotateright64(x, n); }", "unsigned long rotr64_var(unsigned long x, unsigned n) { return (x >> (n & 63u)) | (x << ((0u - n) & 63u)); }" },
    { "rotr64_var_bad_mask", '!', "unsigned long rotr64_var_bad_mask(unsigned long x, unsigned n) { return __builtin_rotateright64(x, n); }", "unsigned long rotr64_var_bad_mask(unsigned long x, unsigned n) { return (x >> (n & 31u)) | (x << ((0u - n) & 31u)); }" },
    { "rotl16_var", '=', "unsigned short rotl16_var(unsigned short x, unsigned n) { return __builtin_rotateleft16(x, n); }", "unsigned short rotl16_var(unsigned short x, unsigned n) { return (unsigned short)((x << (n & 15u)) | (x >> ((0u - n) & 15u))); }" },
    { "rotl16_var_bad_width", '!', "unsigned short rotl16_var_bad_width(unsigned short x, unsigned n) { return __builtin_rotateleft16(x, n); }", "unsigned short rotl16_var_bad_width(unsigned short x, unsigned n) { return (unsigned short)((x << (n & 7u)) | (x >> ((0u - n) & 7u))); }" },
    { "rotr8_var", '=', "unsigned char rotr8_var(unsigned char x, unsigned n) { return __builtin_rotateright8(x, n); }", "unsigned char rotr8_var(unsigned char x, unsigned n) { return (unsigned char)((x >> (n & 7u)) | (x << ((0u - n) & 7u))); }" },
    { "rotr8_var_bad_dir", '!', "unsigned char rotr8_var_bad_dir(unsigned char x, unsigned n) { return __builtin_rotateright8(x, n); }", "unsigned char rotr8_var_bad_dir(unsigned char x, unsigned n) { return __builtin_rotateleft8(x, n); }" },
    { "shld32_var", '=', "unsigned shld32_var(unsigned x, unsigned y, unsigned n) { unsigned k = n & 31u; return k ? (x << k) | (y >> (32u - k)) : x; }", BUSTER_EQ_ASM("shld32_var", "movl %edx, %ecx\\n movl %edi, %eax\\n shldl %cl, %esi, %eax\\n retq") },
    { "shld32_var_bad_zero", '!', "unsigned shld32_var_bad_zero(unsigned x, unsigned y, unsigned n) { return (x << (n & 31u)) | (y >> ((0u - n) & 31u)); }", BUSTER_EQ_ASM("shld32_var_bad_zero", "movl %edx, %ecx\\n movl %edi, %eax\\n shldl %cl, %esi, %eax\\n retq") },
    { "shld32_var_bad_swap", '!', "unsigned shld32_var_bad_swap(unsigned x, unsigned y, unsigned n) { unsigned k = n & 31u; return k ? (x << k) | (y >> (32u - k)) : x; }", BUSTER_EQ_ASM("shld32_var_bad_swap", "movl %edx, %ecx\\n movl %esi, %eax\\n shldl %cl, %edi, %eax\\n retq") },
    { "shrd64_var", '=', "unsigned long shrd64_var(unsigned long x, unsigned long y, unsigned n) { unsigned k = n & 63u; return k ? (x >> k) | (y << (64u - k)) : x; }", BUSTER_EQ_ASM("shrd64_var", "movl %edx, %ecx\\n movq %rdi, %rax\\n shrdq %cl, %rsi, %rax\\n retq") },
    { "shrd64_var_bad_dir", '!', "unsigned long shrd64_var_bad_dir(unsigned long x, unsigned long y, unsigned n) { unsigned k = n & 63u; return k ? (x >> k) | (y << (64u - k)) : x; }", BUSTER_EQ_ASM("shrd64_var_bad_dir", "movl %edx, %ecx\\n movq %rdi, %rax\\n shldq %cl, %rsi, %rax\\n retq") },
    { "sse_psllq_var", '=', "void sse_psllq_var(unsigned long* p, unsigned long n) { p[0] = n < 64u ? p[0] << n : 0u; p[1] = n < 64u ? p[1] << n : 0u; }", BUSTER_EQ_ASM("sse_psllq_var", "movdqu (%rdi), %xmm0\\n movq %rsi, %xmm1\\n psllq %xmm1, %xmm0\\n movdqu %xmm0, (%rdi)\\n retq") },
    { "sse_psllq_var_bad_cnt", '!', "void sse_psllq_var_bad_cnt(unsigned long* p, unsigned long n) { p[0] = n < 64u ? p[0] << n : 0u; p[1] = n < 64u ? p[1] << n : 0u; }", BUSTER_EQ_ASM("sse_psllq_var_bad_cnt", "movdqu (%rdi), %xmm0\\n addq $1, %rsi\\n movq %rsi, %xmm1\\n psllq %xmm1, %xmm0\\n movdqu %xmm0, (%rdi)\\n retq") },
    { "sse_psrlw_var", '=', "typedef unsigned short Us8 __attribute__((vector_size(16))); Us8 sse_psrlw_var(Us8 v, unsigned long n) { return n < 16u ? (v >> (unsigned short)n) : (Us8){ 0 }; }", BUSTER_EQ_ASM("sse_psrlw_var", "movq %rdi, %xmm1\\n psrlw %xmm1, %xmm0\\n retq") },
    { "sse_psrlw_var_bad_width", '!', "typedef unsigned short Us8 __attribute__((vector_size(16))); Us8 sse_psrlw_var_bad_width(Us8 v, unsigned long n) { return n < 16u ? (v >> (unsigned short)n) : (Us8){ 0 }; }", BUSTER_EQ_ASM("sse_psrlw_var_bad_width", "movq %rdi, %xmm1\\n psrld %xmm1, %xmm0\\n retq") },
    { "sse_psrad_var", '=', "typedef int I4s __attribute__((vector_size(16))); I4s sse_psrad_var(I4s v, unsigned long n) { return n < 32u ? (I4s){ v[0] >> n, v[1] >> n, v[2] >> n, v[3] >> n } : (I4s){ v[0] >> 31, v[1] >> 31, v[2] >> 31, v[3] >> 31 }; }", BUSTER_EQ_ASM("sse_psrad_var", "movq %rdi, %xmm1\\n psrad %xmm1, %xmm0\\n retq") },
    { "sse_psrad_var_bad_sign", '!', "typedef int I4s __attribute__((vector_size(16))); I4s sse_psrad_var_bad_sign(I4s v, unsigned long n) { return n < 32u ? (I4s){ v[0] >> n, v[1] >> n, v[2] >> n, v[3] >> n } : (I4s){ v[0] >> 31, v[1] >> 31, v[2] >> 31, v[3] >> 31 }; }", BUSTER_EQ_ASM("sse_psrad_var_bad_sign", "movq %rdi, %xmm1\\n psrld %xmm1, %xmm0\\n retq") },
    // __float128 places, runtime calls and comparison rules (#6468).
    { "f128_add", '=', "__float128 f128_add(__float128 a, __float128 b) { return a + b; }", "__float128 f128_add(__float128 a, __float128 b) { return b + a; }" },
    { "f128_add_bad", '!', "__float128 f128_add_bad(__float128 a, __float128 b) { return a + b; }", "__float128 f128_add_bad(__float128 a, __float128 b) { return a - b; }" },
    { "f128_sub_neg", '=', "__float128 f128_sub_neg(__float128 a, __float128 b) { return a - b; }", "__float128 f128_sub_neg(__float128 a, __float128 b) { return a + (-b); }" },
    { "f128_sub_bad_swap", '!', "__float128 f128_sub_bad_swap(__float128 a, __float128 b) { return a - b; }", "__float128 f128_sub_bad_swap(__float128 a, __float128 b) { return b - a; }" },
    { "f128_mul_two", '=', "__float128 f128_mul_two(__float128 a) { return a * 2.0q; }", "__float128 f128_mul_two(__float128 a) { return a + a; }" },
    { "f128_div_two", '=', "__float128 f128_div_two(__float128 a) { return a / 2.0q; }", "__float128 f128_div_two(__float128 a) { return a * 0.5q; }" },
    { "f128_div_bad_swap", '!', "__float128 f128_div_bad_swap(__float128 a, __float128 b) { return a / b; }", "__float128 f128_div_bad_swap(__float128 a, __float128 b) { return b / a; }" },
    { "f128_neg_call", '=', "__float128 f128_neg_call(__float128 a) { return -a; }", BUSTER_EQ_ASM("f128_neg_call", "subq $8, %rsp\\n callq __negtf2\\n addq $8, %rsp\\n retq") },
    { "f128_neg_bad", '!', "__float128 f128_neg_bad(__float128 a) { return -a; }", "__float128 f128_neg_bad(__float128 a) { return a; }" },
    { "f128_stack", '=', "__float128 f128_stack(__float128 a0, __float128 a1, __float128 a2, __float128 a3, __float128 a4, __float128 a5, __float128 a6, __float128 a7, __float128 a8, __float128 a9) { return a0 + a8 + a9; }", "__float128 f128_stack(__float128 a0, __float128 a1, __float128 a2, __float128 a3, __float128 a4, __float128 a5, __float128 a6, __float128 a7, __float128 a8, __float128 a9) { return (a8 + a0) + a9; }" },
    { "f128_stack_bad", '!', "__float128 f128_stack_bad(__float128 a0, __float128 a1, __float128 a2, __float128 a3, __float128 a4, __float128 a5, __float128 a6, __float128 a7, __float128 a8, __float128 a9) { return a0 + a8 + a9; }", "__float128 f128_stack_bad(__float128 a0, __float128 a1, __float128 a2, __float128 a3, __float128 a4, __float128 a5, __float128 a6, __float128 a7, __float128 a8, __float128 a9) { return a0 + a8 + a8; }" },
    { "f128_eq_via_ne", '=', "int f128_eq_via_ne(__float128 a, __float128 b) { return a == b; }", BUSTER_EQ_ASM("f128_eq_via_ne", "subq $8, %rsp\\n callq __netf2\\n testl %eax, %eax\\n sete %al\\n movzbl %al, %eax\\n addq $8, %rsp\\n retq") },
    { "f128_eq_swap", '=', "int f128_eq_swap(__float128 a, __float128 b) { return a == b; }", "int f128_eq_swap(__float128 a, __float128 b) { return b == a; }" },
    { "f128_eq_bad_ne", '!', "int f128_eq_bad_ne(__float128 a, __float128 b) { return a == b; }", "int f128_eq_bad_ne(__float128 a, __float128 b) { return a != b; }" },
    { "f128_eq_bad_raw", '!', "extern int __eqtf2(__float128, __float128); int f128_eq_bad_raw(__float128 a, __float128 b) { return __eqtf2(a, b); }", BUSTER_EQ_ASM("f128_eq_bad_raw", "subq $8, %rsp\\n callq __netf2\\n addq $8, %rsp\\n retq") },
    { "f128_eq_bad_sign", '!', "extern int __eqtf2(__float128, __float128); int f128_eq_bad_sign(__float128 a, __float128 b) { return __eqtf2(a, b) < 0; }", BUSTER_EQ_ASM("f128_eq_bad_sign", "subq $8, %rsp\\n callq __netf2\\n testl %eax, %eax\\n sets %al\\n movzbl %al, %eax\\n addq $8, %rsp\\n retq") },
    { "f128_lt", '=', "int f128_lt(__float128 a, __float128 b) { return a < b; }", BUSTER_EQ_ASM("f128_lt", "subq $8, %rsp\\n callq __lttf2\\n testl %eax, %eax\\n setl %al\\n movzbl %al, %eax\\n addq $8, %rsp\\n retq") },
    { "f128_lt_bad_swap", '!', "int f128_lt_bad_swap(__float128 a, __float128 b) { return a < b; }", "int f128_lt_bad_swap(__float128 a, __float128 b) { return b < a; }" },
    { "f128_lt_bad_nan", '!', "int f128_lt_bad_nan(__float128 a, __float128 b) { return a < b; }", "int f128_lt_bad_nan(__float128 a, __float128 b) { return !(a >= b); }" },
    { "f128_le_bad_lt", '!', "int f128_le_bad_lt(int x) { __float128 a = x; return a <= 1.0q; }", "int f128_le_bad_lt(int x) { __float128 a = x; return a < 1.0q; }" },
    { "f128_from_bool", '=', "__float128 f128_from_bool(_Bool x) { return x; }", BUSTER_EQ_ASM("f128_from_bool", "subq $8, %rsp\\n movzbl %dil, %edi\\n callq __floatsitf\\n addq $8, %rsp\\n retq") },
    { "f128_from_i32_bad_sign", '!', "__float128 f128_from_i32_bad_sign(int x) { return x; }", "__float128 f128_from_i32_bad_sign(int x) { return (unsigned)x; }" },
    { "f128_from_i64_bad_sign", '!', "__float128 f128_from_i64_bad_sign(long x) { return x; }", "__float128 f128_from_i64_bad_sign(long x) { return (unsigned long)x; }" },
    { "f128_from_i128_bad_sign", '!', "__float128 f128_from_i128_bad_sign(__int128 x) { return x; }", "__float128 f128_from_i128_bad_sign(__int128 x) { return (unsigned __int128)x; }" },
    { "f128_to_i32", '=', "int f128_to_i32(__float128 x) { return (int)x; }", BUSTER_EQ_ASM("f128_to_i32", "subq $8, %rsp\\n callq __fixtfsi\\n addq $8, %rsp\\n retq") },
    { "f128_to_i32_bad_sign", '!', "int f128_to_i32_bad_sign(__float128 x) { return (int)x; }", BUSTER_EQ_ASM("f128_to_i32_bad_sign", "subq $8, %rsp\\n callq __fixunstfsi\\n addq $8, %rsp\\n retq") },
    { "f128_to_i32_min", '=', "int f128_to_i32_min(void) { __float128 x = -2147483648.5q; return (int)x; }", "int f128_to_i32_min(void) { return -2147483647 - 1; }" },
    { "f128_to_i32_min_bad", '!', "int f128_to_i32_min_bad(void) { __float128 x = -2147483648.5q; return (int)x; }", "int f128_to_i32_min_bad(void) { return 0; }" },
    { "f128_to_i32_max", '=', "int f128_to_i32_max(void) { __float128 x = 2147483647.5q; return (int)x; }", "int f128_to_i32_max(void) { return 2147483647; }" },
    { "f128_to_i32_max_bad", '!', "int f128_to_i32_max_bad(void) { __float128 x = 2147483647.5q; return (int)x; }", "int f128_to_i32_max_bad(void) { return 0; }" },
    { "f128_to_i64", '=', "long f128_to_i64(__float128 x) { return (long)x; }", BUSTER_EQ_ASM("f128_to_i64", "subq $8, %rsp\\n callq __fixtfdi\\n addq $8, %rsp\\n retq") },
    { "f128_to_i64_bad_width", '!', "long f128_to_i64_bad_width(__float128 x) { return (long)x; }", BUSTER_EQ_ASM("f128_to_i64_bad_width", "subq $8, %rsp\\n callq __fixtfsi\\n cltq\\n addq $8, %rsp\\n retq") },
    { "f128_to_i64_min", '=', "long f128_to_i64_min(void) { __float128 x = -9223372036854775808.5q; return (long)x; }", "long f128_to_i64_min(void) { return -9223372036854775807l - 1l; }" },
    { "f128_to_i64_min_bad", '!', "long f128_to_i64_min_bad(void) { __float128 x = -9223372036854775808.5q; return (long)x; }", "long f128_to_i64_min_bad(void) { return 0l; }" },
    { "f128_to_i64_max", '=', "long f128_to_i64_max(void) { __float128 x = 9223372036854775807.5q; return (long)x; }", "long f128_to_i64_max(void) { return 9223372036854775807l; }" },
    { "f128_to_i64_max_bad", '!', "long f128_to_i64_max_bad(void) { __float128 x = 9223372036854775807.5q; return (long)x; }", "long f128_to_i64_max_bad(void) { return 0l; }" },
    { "f128_to_u128", '=', "unsigned __int128 f128_to_u128(__float128 x) { return (unsigned __int128)x; }", BUSTER_EQ_ASM("f128_to_u128", "subq $8, %rsp\\n callq __fixunstfti\\n addq $8, %rsp\\n retq") },
    { "f128_to_u128_bad_sign", '!', "__int128 f128_to_u128_bad_sign(__float128 x) { return (__int128)x; }", BUSTER_EQ_ASM("f128_to_u128_bad_sign", "subq $8, %rsp\\n callq __fixunstfti\\n addq $8, %rsp\\n retq") },
    { "f128_to_d", '=', "double f128_to_d(__float128 x) { return (double)x; }", BUSTER_EQ_ASM("f128_to_d", "subq $8, %rsp\\n callq __trunctfdf2\\n addq $8, %rsp\\n retq") },
    { "f128_to_d_bad_width", '!', "double f128_to_d_bad_width(__float128 x) { return (double)x; }", "double f128_to_d_bad_width(__float128 x) { return (double)(float)x; }" },
    // cpuid, xgetbv, SSE/VEX bridged forms, cvttps2dq, cmpxchg16b, extra result types and syscall forms (#6471).
    { "cpuid_two", '=', "unsigned cpuid_two(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub)); return a ^ (b * 3u) ^ (c * 5u) ^ (d * 7u); }",
      BUSTER_EQ_ASM("cpuid_two", "pushq %rbx\\n movl %edi, %eax\\n movl %esi, %ecx\\n cpuid\\n leal (%rbx,%rbx,2), %r8d\\n xorl %r8d, %eax\\n leal (%rcx,%rcx,4), %r8d\\n xorl %r8d, %eax\\n imull $7, %edx, %edx\\n xorl %edx, %eax\\n popq %rbx\\n retq") },
    { "cpuid_leaf1", '=', "unsigned cpuid_leaf1(void) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(1u)); return a ^ b; }",
      BUSTER_EQ_ASM("cpuid_leaf1", "pushq %rbx\\n movl $1, %eax\\n movl $123, %ecx\\n cpuid\\n xorl %ebx, %eax\\n popq %rbx\\n retq") },
    { "cpuid_leaf0", '=', "unsigned cpuid_leaf0(void) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(0), \"c\"(0)); return a ^ d; }",
      BUSTER_EQ_ASM("cpuid_leaf0", "pushq %rbx\\n xorl %eax, %eax\\n movl $77, %ecx\\n cpuid\\n xorl %edx, %eax\\n popq %rbx\\n retq") },
    { "cpuid_bad_asm_ecx", '!', "unsigned cpuid_bad_asm_ecx(void) { unsigned a, b, c, d; __asm__(\"movl $0, %%ecx\\n cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(7u)); return b; }",
      "unsigned cpuid_bad_asm_ecx(void) { unsigned a, b, c, d; __asm__(\"movl $1, %%ecx\\n cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(7u)); return b; }" },
    { "cpuid_bad_xor_ecx", '!', "unsigned cpuid_bad_xor_ecx(void) { unsigned a, b, c, d; __asm__(\"xorl %%ecx, %%ecx\\n cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(7u)); return b; }",
      "unsigned cpuid_bad_xor_ecx(void) { unsigned a, b, c, d; __asm__(\"movl $1, %%ecx\\n cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(7u)); return b; }" },
    { "cpuid_bad_varleaf_ecx", '!', "unsigned cpuid_bad_varleaf_ecx(unsigned leaf) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf)); return a ^ b; }",
      BUSTER_EQ_ASM("cpuid_bad_varleaf_ecx", "pushq %rbx\\n movl %edi, %eax\\n movl $123, %ecx\\n cpuid\\n xorl %ebx, %eax\\n popq %rbx\\n retq") },
    { "cpuid_bad_leaf", '!', "unsigned cpuid_bad_leaf(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub)); return a; }",
      "unsigned cpuid_bad_leaf(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf + 1u), \"c\"(sub)); return a; }" },
    { "cpuid_bad_subleaf", '!', "unsigned cpuid_bad_subleaf(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub)); return a; }",
      "unsigned cpuid_bad_subleaf(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub + 1u)); return a; }" },
    { "cpuid_bad_out", '!', "unsigned cpuid_bad_out(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub)); return c; }",
      "unsigned cpuid_bad_out(unsigned leaf, unsigned sub) { unsigned a, b, c, d; __asm__(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c), \"=d\"(d) : \"a\"(leaf), \"c\"(sub)); return d; }" },
    { "xgetbv_eq", '=', "ul xgetbv_eq(unsigned idx) { unsigned a, d; __asm__(\"xgetbv\" : \"=a\"(a), \"=d\"(d) : \"c\"(idx)); return ((ul)d << 32) | a; }",
      BUSTER_EQ_ASM("xgetbv_eq", "movl %edi, %ecx\\n xgetbv\\n shlq $32, %rdx\\n orq %rdx, %rax\\n retq") },
    { "xgetbv_bad_idx", '!', "ul xgetbv_bad_idx(unsigned idx) { unsigned a, d; __asm__(\"xgetbv\" : \"=a\"(a), \"=d\"(d) : \"c\"(idx)); return ((ul)d << 32) | a; }",
      "ul xgetbv_bad_idx(unsigned idx) { unsigned a, d; __asm__(\"xgetbv\" : \"=a\"(a), \"=d\"(d) : \"c\"(idx + 1u)); return ((ul)d << 32) | a; }" },
    { "xgetbv_bad_swap", '!', "ul xgetbv_bad_swap(unsigned idx) { unsigned a, d; __asm__(\"xgetbv\" : \"=a\"(a), \"=d\"(d) : \"c\"(idx)); return ((ul)d << 32) | a; }",
      "ul xgetbv_bad_swap(unsigned idx) { unsigned a, d; __asm__(\"xgetbv\" : \"=a\"(a), \"=d\"(d) : \"c\"(idx)); return ((ul)a << 32) | d; }" },
    { "sse_packuswb", '=', "typedef short S8 __attribute__((vector_size(16))); typedef unsigned char U16 __attribute__((vector_size(16))); static unsigned char clamp_u8(short v) { int t = v; t &= ~(t >> 31); t -= (t - 255) & ((255 - t) >> 31); return (unsigned char)t; } U16 sse_packuswb(S8 a, S8 b) { U16 r; for (int i = 0; i < 8; i++) { r[i] = clamp_u8(a[i]); r[i + 8] = clamp_u8(b[i]); } return r; }",
      BUSTER_EQ_ASM("sse_packuswb", "packuswb %xmm1, %xmm0\\n retq") },
    { "sse_packuswb_bad_swap", '!', "typedef short S8 __attribute__((vector_size(16))); typedef unsigned char U16 __attribute__((vector_size(16))); static unsigned char clamp_u8b(short v) { int t = v; t &= ~(t >> 31); t -= (t - 255) & ((255 - t) >> 31); return (unsigned char)t; } U16 sse_packuswb_bad_swap(S8 a, S8 b) { U16 r; for (int i = 0; i < 8; i++) { r[i] = clamp_u8b(a[i]); r[i + 8] = clamp_u8b(b[i]); } return r; }",
      BUSTER_EQ_ASM("sse_packuswb_bad_swap", "movdqa %xmm0, %xmm2\\n movdqa %xmm1, %xmm0\\n packuswb %xmm2, %xmm0\\n retq") },
    { "sse_packssdw", '=', "typedef int I4p __attribute__((vector_size(16))); typedef short S8p __attribute__((vector_size(16))); static short clamp_s16(int v) { long d = v; d += (-32768l - d) & ((d - -32768l) >> 63); d -= (d - 32767l) & ((32767l - d) >> 63); return (short)d; } S8p sse_packssdw(I4p a, I4p b) { S8p r; for (int i = 0; i < 4; i++) { r[i] = clamp_s16(a[i]); r[i + 4] = clamp_s16(b[i]); } return r; }",
      BUSTER_EQ_ASM("sse_packssdw", "packssdw %xmm1, %xmm0\\n retq") },
    { "sse_packssdw_bad_sign", '!', "typedef int I4p __attribute__((vector_size(16))); typedef short S8p __attribute__((vector_size(16))); static short clamp_s16b(int v) { long d = v; d += (-32768l - d) & ((d - -32768l) >> 63); d -= (d - 32767l) & ((32767l - d) >> 63); return (short)d; } S8p sse_packssdw_bad_sign(I4p a, I4p b) { S8p r; for (int i = 0; i < 4; i++) { r[i] = clamp_s16b(a[i]); r[i + 4] = clamp_s16b(b[i]); } return r; }",
      BUSTER_EQ_ASM("sse_packssdw_bad_sign", "packusdw %xmm1, %xmm0\\n retq") },
    { "sse_pshufb", '=', "typedef unsigned char B16 __attribute__((vector_size(16))); B16 sse_pshufb(B16 a) { return (B16){ a[15], a[0], 0, a[7], a[3], 0, a[12], a[1], a[8], a[9], 0, a[2], a[14], a[6], a[5], a[4] }; }",
      BUSTER_EQ_ASM("sse_pshufb", "movdqa 1f(%rip), %xmm1\\n pshufb %xmm1, %xmm0\\n retq\\n .section .rodata\\n .p2align 4\\n 1: .byte 15, 0, 0x80, 7, 3, 0xff, 12, 1, 8, 9, 0x81, 2, 14, 6, 5, 4\\n .text") },
    { "sse_pshufb_bad_swap", '!', "typedef unsigned char B16 __attribute__((vector_size(16))); B16 sse_pshufb_bad_swap(B16 a, B16 m) { B16 r; for (int i = 0; i < 16; i++) { r[i] = (unsigned char)(a[m[i] & 15u] & (unsigned char)~((signed char)m[i] >> 7)); } return r; }",
      BUSTER_EQ_ASM("sse_pshufb_bad_swap", "movdqa %xmm0, %xmm2\\n movdqa %xmm1, %xmm0\\n pshufb %xmm2, %xmm0\\n retq") },
    { "sse_pmulhw", '=', "typedef short S8m __attribute__((vector_size(16))); S8m sse_pmulhw(S8m a, S8m b) { S8m r; for (int i = 0; i < 8; i++) { r[i] = (short)(((int)a[i] * (int)b[i]) >> 16); } return r; }",
      BUSTER_EQ_ASM("sse_pmulhw", "pmulhw %xmm1, %xmm0\\n retq") },
    { "sse_pmulhw_bad_sign", '!', "typedef short S8m __attribute__((vector_size(16))); S8m sse_pmulhw_bad_sign(S8m a, S8m b) { S8m r; for (int i = 0; i < 8; i++) { r[i] = (short)(((int)a[i] * (int)b[i]) >> 16); } return r; }",
      BUSTER_EQ_ASM("sse_pmulhw_bad_sign", "pmulhuw %xmm1, %xmm0\\n retq") },
    { "sse_pmulhuw", '=', "typedef unsigned short U8m __attribute__((vector_size(16))); U8m sse_pmulhuw(U8m a, U8m b) { U8m r; for (int i = 0; i < 8; i++) { r[i] = (unsigned short)(((unsigned)a[i] * (unsigned)b[i]) >> 16); } return r; }",
      BUSTER_EQ_ASM("sse_pmulhuw", "pmulhuw %xmm1, %xmm0\\n retq") },
    { "sse_pmulhuw_bad_sign", '!', "typedef unsigned short U8m __attribute__((vector_size(16))); U8m sse_pmulhuw_bad_sign(U8m a, U8m b) { U8m r; for (int i = 0; i < 8; i++) { r[i] = (unsigned short)(((unsigned)a[i] * (unsigned)b[i]) >> 16); } return r; }",
      BUSTER_EQ_ASM("sse_pmulhuw_bad_sign", "pmulhw %xmm1, %xmm0\\n retq") },
    { "sse_keep_high_bad", '!', "typedef long L4k __attribute__((vector_size(32))); __attribute__((target(\"avx2\"))) L4k sse_keep_high_bad(L4k a, L4k b) { __asm__(\"packuswb %x1, %x0\" : \"+x\"(a) : \"x\"(b)); return a; }",
      BUSTER_EQ_ASM("sse_keep_high_bad", "vpackuswb %xmm1, %xmm0, %xmm0\\n retq") },
    { "sse_packuswb_bad_rodata_align", '!',
      "typedef unsigned char U16r __attribute__((vector_size(16))); static const unsigned char tbl_p[16] __attribute__((aligned(16))) = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 }; U16r sse_packuswb_bad_rodata_align(U16r a) { U16r b = *(const U16r*)tbl_p; __asm__(\"packuswb %1, %0\" : \"+x\"(a) : \"x\"(b)); return a; }",
      BUSTER_EQ_ASM("sse_packuswb_bad_rodata_align", "packuswb 1f(%rip), %xmm0\\n retq\\n .section .rodata\\n .p2align 4\\n .byte 0\\n 1: .byte 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16\\n .text") },
    { "sse_cvttps2dq_bad_rodata_align", '!',
      "typedef int I4r __attribute__((vector_size(16))); static const float ftbl[4] __attribute__((aligned(16))) = { 1.0f, 2.0f, 3.0f, 4.0f }; I4r sse_cvttps2dq_bad_rodata_align(void) { I4r r; __asm__(\"cvttps2dq %1, %0\" : \"=x\"(r) : \"m\"(ftbl)); return r; }",
      BUSTER_EQ_ASM("sse_cvttps2dq_bad_rodata_align", "cvttps2dq 1f(%rip), %xmm0\\n retq\\n .section .rodata\\n .p2align 4\\n .byte 0\\n 1: .long 0x3f800000, 0x40000000, 0x40400000, 0x40800000\\n .text") },
    { "sse_packuswb_bad_data_align", '!',
      "typedef short S8d __attribute__((vector_size(16))); typedef unsigned char U16d __attribute__((vector_size(16))); struct GpD { char pad; short v[10]; } g_p = { 1, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 } }; U16d sse_packuswb_bad_data_align(S8d a) { S8d b; __asm__(\"movdqu g_p+2(%%rip), %0\" : \"=x\"(b)); __asm__(\"packuswb %1, %0\" : \"+x\"(a) : \"x\"(b)); return (U16d)a; }",
      "typedef short S8d __attribute__((vector_size(16))); typedef unsigned char U16d __attribute__((vector_size(16))); struct GpD { char pad; short v[10]; } g_p = { 1, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 } }; U16d sse_packuswb_bad_data_align(S8d a) { __asm__(\"packuswb g_p+2(%%rip), %0\" : \"+x\"(a)); return (U16d)a; }" },
    { "sse_packuswb_bad_local_skew", '!',
      "typedef short S8l __attribute__((vector_size(16))); typedef unsigned char U16l __attribute__((vector_size(16))); struct PairL { short v[8]; }; U16l sse_packuswb_bad_local_skew(S8l a, void** gp) { struct PairL y = { { 1, 2, 3, 4, 5, 6, 7, 8 } }; *gp = &y; void* p = *gp; S8l b; __asm__(\"movdqu (%1), %0\" : \"=x\"(b) : \"r\"(p) : \"memory\"); __asm__(\"packuswb %1, %0\" : \"+x\"(a) : \"x\"(b)); return (U16l)a; }",
      BUSTER_EQ_ASM("sse_packuswb_bad_local_skew", "subq $56, %rsp\\n movdqa 1f(%rip), %xmm1\\n movdqu %xmm1, 24(%rsp)\\n leaq 24(%rsp), %rax\\n movq %rax, (%rdi)\\n movq (%rdi), %rax\\n packuswb (%rax), %xmm0\\n addq $56, %rsp\\n retq\\n .section .rodata\\n .p2align 4\\n 1: .short 1, 2, 3, 4, 5, 6, 7, 8\\n .text") },
    { "syscall_bad_tied_in", '!',
      "long syscall_bad_tied_in(long n, long a) { __asm__(\"syscall\" : \"+a\"(n) : \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return n; }",
      "long syscall_bad_tied_in(long n, long a) { long m = n + 1; __asm__(\"syscall\" : \"+a\"(m) : \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return m; }" },
    { "syscall_bad_tied_vol", '!',
      "long syscall_bad_tied_vol(long n, long a) { long r; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"0\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }",
      "long syscall_bad_tied_vol(long n, long a) { long r; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"0\"(n + 1), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }" },
    { "syscall_bad_void_no_ax", '?',
      "void syscall_bad_void_no_ax(long a) { __asm__ volatile(\"syscall\" : : \"D\"(a) : \"rax\", \"rcx\", \"r11\", \"memory\"); }",
      "void syscall_bad_void_no_ax(long a) { __asm__ volatile(\"movl $60, %%eax\\n syscall\" : : \"D\"(a) : \"rax\", \"rcx\", \"r11\", \"memory\"); }" },
    { "vex_vcomisd_vs_vucomisd", '!',
      "int fetestexcept(int); int vex_vcomisd_vs_vucomisd(double a, double b) { unsigned char c = 0; __asm__ volatile(\"vucomisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }",
      "int fetestexcept(int); int vex_vcomisd_vs_vucomisd(double a, double b) { unsigned char c = 0; __asm__ volatile(\"vcomisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }" },
    { "vex_vucomisd", '=', "int vex_vucomisd(double a, double b) { return a < b; }",
      BUSTER_EQ_ASM("vex_vucomisd", "vucomisd %xmm0, %xmm1\\n seta %al\\n movzbl %al, %eax\\n retq") },
    { "vex_vucomisd_bad_swap", '!', "int vex_vucomisd_bad_swap(double a, double b) { return a < b; }",
      BUSTER_EQ_ASM("vex_vucomisd_bad_swap", "vucomisd %xmm1, %xmm0\\n seta %al\\n movzbl %al, %eax\\n retq") },
    { "vex_vucomiss", '=', "int vex_vucomiss(float a, float b) { return a == b; }",
      BUSTER_EQ_ASM("vex_vucomiss", "vucomiss %xmm1, %xmm0\\n setnp %al\\n sete %cl\\n andb %cl, %al\\n movzbl %al, %eax\\n retq") },
    { "vex_vucomiss_bad_nan", '!', "int vex_vucomiss_bad_nan(float a, float b) { return a == b; }",
      BUSTER_EQ_ASM("vex_vucomiss_bad_nan", "vucomiss %xmm1, %xmm0\\n sete %al\\n movzbl %al, %eax\\n retq") },
    { "vex_vcvtsi2sd", '=', "typedef double D2v __attribute__((vector_size(16))); D2v vex_vcvtsi2sd(D2v a, long n) { return (D2v){ (double)n, a[1] }; }",
      BUSTER_EQ_ASM("vex_vcvtsi2sd", "vcvtsi2sdq %rdi, %xmm0, %xmm0\\n retq") },
    { "vex_vcvtsi2sd_bad_width", '!', "typedef double D2v __attribute__((vector_size(16))); D2v vex_vcvtsi2sd_bad_width(D2v a, long n) { return (D2v){ (double)n, a[1] }; }",
      BUSTER_EQ_ASM("vex_vcvtsi2sd_bad_width", "vcvtsi2sdl %edi, %xmm0, %xmm0\\n retq") },
    { "vex_vcvtsi2sd_bad_merge", '!', "typedef double D2v __attribute__((vector_size(16))); D2v vex_vcvtsi2sd_bad_merge(D2v a, D2v b, long n) { return (D2v){ (double)n, a[1] }; }",
      BUSTER_EQ_ASM("vex_vcvtsi2sd_bad_merge", "vcvtsi2sdq %rdi, %xmm1, %xmm0\\n retq") },
    { "vex_vcvttsd2usi", '=', "__attribute__((target(\"avx512f\"))) ul vex_vcvttsd2usi(double d) { return (ul)d; }",
      BUSTER_EQ_ASM("vex_vcvttsd2usi", "movabsq $0x43e0000000000000, %rax\\n movq %rax, %xmm1\\n ucomisd %xmm1, %xmm0\\n jae 1f\\n cvttsd2si %xmm0, %rax\\n retq\\n 1: subsd %xmm1, %xmm0\\n cvttsd2si %xmm0, %rax\\n btsq $63, %rax\\n retq") },
    { "vex_vcvttsd2usi_bad", '!', "__attribute__((target(\"avx512f\"))) ul vex_vcvttsd2usi_bad(double d) { return (ul)d; }",
      "ul vex_vcvttsd2usi_bad(double d) { return (ul)(long)d; }" },
    { "vex_vcvttss2usi", '=', "__attribute__((target(\"avx512f\"))) unsigned vex_vcvttss2usi(float f) { return (unsigned)f; }",
      "unsigned vex_vcvttss2usi(float f) { return (unsigned)(long)f; }" },
    { "vex_vcvttss2usi_bad", '!', "__attribute__((target(\"avx512f\"))) unsigned vex_vcvttss2usi_bad(float f) { return (unsigned)f; }",
      "unsigned vex_vcvttss2usi_bad(float f) { return (unsigned)(int)f; }" },
    { "sse_cvttps2dq", '=', "typedef float F4c __attribute__((vector_size(16))); typedef int I4c __attribute__((vector_size(16))); I4c sse_cvttps2dq(F4c f) { return (I4c){ (int)f[0], (int)f[1], (int)f[2], (int)f[3] }; }",
      BUSTER_EQ_ASM("sse_cvttps2dq", "cvttps2dq %xmm0, %xmm0\\n retq") },
    { "sse_cvttps2dq_bad_lane", '!', "typedef float F4c __attribute__((vector_size(16))); typedef int I4c __attribute__((vector_size(16))); I4c sse_cvttps2dq_bad_lane(F4c f) { return (I4c){ (int)f[0], (int)f[1], (int)f[2], (int)f[3] }; }",
      BUSTER_EQ_ASM("sse_cvttps2dq_bad_lane", "cvttps2dq %xmm0, %xmm0\\n pshufd $0x1b, %xmm0, %xmm0\\n retq") },
    { "sse_cvttps2dq_pow2", '=', "typedef unsigned U4c __attribute__((vector_size(16))); U4c sse_cvttps2dq_pow2(U4c k) { U4c m = k & 31u; return (U4c){ 1u << m[0], 1u << m[1], 1u << m[2], 1u << m[3] }; }",
      BUSTER_EQ_ASM("sse_cvttps2dq_pow2", "movdqa 1f(%rip), %xmm1\\n pand %xmm1, %xmm0\\n pslld $23, %xmm0\\n paddd 2f(%rip), %xmm0\\n cvttps2dq %xmm0, %xmm0\\n retq\\n .section .rodata\\n .p2align 4\\n 1: .long 31, 31, 31, 31\\n 2: .long 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000\\n .text") },
    { "sse_cvttps2dq_pow2_bad", '!', "typedef unsigned U4c __attribute__((vector_size(16))); U4c sse_cvttps2dq_pow2_bad(U4c k) { U4c m = k & 31u; return (U4c){ 1u << m[0], 1u << m[1], 1u << m[2], 1u << m[3] }; }",
      BUSTER_EQ_ASM("sse_cvttps2dq_pow2_bad", "movdqa 1f(%rip), %xmm1\\n pand %xmm1, %xmm0\\n pslld $23, %xmm0\\n paddd 2f(%rip), %xmm0\\n cvttps2dq %xmm0, %xmm0\\n retq\\n .section .rodata\\n .p2align 4\\n 1: .long 15, 15, 15, 15\\n 2: .long 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000\\n .text") },
    { "cas16_eq", '=', "__attribute__((target(\"cx16\"))) int cas16_eq(unsigned __int128* p, unsigned __int128* e, unsigned __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }",
      BUSTER_EQ_ASM("cas16_eq", "pushq %rbx\\n movq %rdx, %rbx\\n movq (%rsi), %rax\\n movq 8(%rsi), %rdx\\n lock cmpxchg16b (%rdi)\\n sete %r8b\\n je 1f\\n movq %rax, (%rsi)\\n movq %rdx, 8(%rsi)\\n 1: movzbl %r8b, %eax\\n popq %rbx\\n retq") },
    { "cas16_bad_exp", '!', "__attribute__((target(\"cx16\"))) int cas16_bad_exp(unsigned __int128* p, unsigned __int128* e, unsigned __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }",
      BUSTER_EQ_ASM("cas16_bad_exp", "pushq %rbx\\n movq %rdx, %rbx\\n movq 8(%rsi), %rax\\n movq (%rsi), %rdx\\n lock cmpxchg16b (%rdi)\\n sete %al\\n je 1f\\n movq %rax, (%rsi)\\n movq %rdx, 8(%rsi)\\n 1: movzbl %al, %eax\\n popq %rbx\\n retq") },
    { "cas16_bad_des", '!', "__attribute__((target(\"cx16\"))) int cas16_bad_des(unsigned __int128* p, unsigned __int128* e, unsigned __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }",
      BUSTER_EQ_ASM("cas16_bad_des", "pushq %rbx\\n movq %rcx, %rbx\\n movq %rdx, %rcx\\n movq (%rsi), %rax\\n movq 8(%rsi), %rdx\\n lock cmpxchg16b (%rdi)\\n sete %al\\n je 1f\\n movq %rax, (%rsi)\\n movq %rdx, 8(%rsi)\\n 1: movzbl %al, %eax\\n popq %rbx\\n retq") },
    { "cas16_bad_nolock", '!', "__attribute__((target(\"cx16\"))) int cas16_bad_nolock(unsigned __int128* p, unsigned __int128* e, unsigned __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }",
      BUSTER_EQ_ASM("cas16_bad_nolock", "pushq %rbx\\n movq %rdx, %rbx\\n movq (%rsi), %rax\\n movq 8(%rsi), %rdx\\n cmpxchg16b (%rdi)\\n sete %al\\n je 1f\\n movq %rax, (%rsi)\\n movq %rdx, 8(%rsi)\\n 1: movzbl %al, %eax\\n popq %rbx\\n retq") },
    { "cas16_local", '=', "__attribute__((target(\"cx16\"))) unsigned __int128 cas16_local(unsigned __int128 a, unsigned __int128 e, unsigned __int128 d) { __atomic_compare_exchange_n(&a, &e, d, 0, 5, 5); return a ^ e; }",
      "unsigned __int128 cas16_local(unsigned __int128 a, unsigned __int128 e, unsigned __int128 d) { if (a == e) { a = d; } else { e = a; } return a ^ e; }" },
    { "cas16_local_bad", '!', "__attribute__((target(\"cx16\"))) unsigned __int128 cas16_local_bad(unsigned __int128 a, unsigned __int128 e, unsigned __int128 d) { __atomic_compare_exchange_n(&a, &e, d, 0, 5, 5); return a ^ e; }",
      "unsigned __int128 cas16_local_bad(unsigned __int128 a, unsigned __int128 e, unsigned __int128 d) { if (a == e) { a = d; } return a ^ e; }" },
    { "vec1_i64", '=', "typedef long V1q __attribute__((vector_size(8))); V1q vec1_i64(V1q a, long k) { return (V1q){ a[0] + k }; }",
      "typedef long V1q __attribute__((vector_size(8))); V1q vec1_i64(V1q a, long k) { return (V1q){ k + a[0] }; }" },
    { "vec1_i64_bad", '!', "typedef long V1q __attribute__((vector_size(8))); V1q vec1_i64_bad(V1q a, long k) { return (V1q){ a[0] + k }; }",
      "typedef long V1q __attribute__((vector_size(8))); V1q vec1_i64_bad(V1q a, long k) { return (V1q){ a[0] - k }; }" },
    { "vec4_d64_sse", '=', "typedef double D4s __attribute__((vector_size(32))); D4s vec4_d64_sse(const D4s* p) { D4s v = *p; return (D4s){ v[0], v[1], v[2], v[3] }; }",
      "typedef double D4s __attribute__((vector_size(32))); D4s vec4_d64_sse(const D4s* p) { return *p; }" },
    { "vec4_d64_sse_bad", '!', "typedef double D4s __attribute__((vector_size(32))); D4s vec4_d64_sse_bad(const D4s* p) { return *p; }",
      "typedef double D4s __attribute__((vector_size(32))); D4s vec4_d64_sse_bad(const D4s* p) { D4s v = *p; v[3] = v[2]; return v; }" },
    { "vec4_i64_avx", '=', "typedef long L4a __attribute__((vector_size(32))); __attribute__((target(\"avx2\"))) L4a vec4_i64_avx(L4a a, L4a b) { return a ^ b; }",
      "typedef long L4a __attribute__((vector_size(32))); __attribute__((target(\"avx2\"))) L4a vec4_i64_avx(L4a a, L4a b) { return b ^ a; }" },
    { "vec4_i64_avx_bad", '!', "typedef long L4a __attribute__((vector_size(32))); __attribute__((target(\"avx2\"))) L4a vec4_i64_avx_bad(L4a a, L4a b) { return a ^ b; }",
      "typedef long L4a __attribute__((vector_size(32))); __attribute__((target(\"avx2\"))) L4a vec4_i64_avx_bad(L4a a, L4a b) { L4a r = a ^ b; r[3] ^= 1; return r; }" },
    { "vec8_i64_avx512", '=', "typedef long L8a __attribute__((vector_size(64))); __attribute__((target(\"avx512f\"))) L8a vec8_i64_avx512(L8a a, L8a b) { return a ^ b; }",
      "typedef long L8a __attribute__((vector_size(64))); __attribute__((target(\"avx512f\"))) L8a vec8_i64_avx512(L8a a, L8a b) { return b ^ a; }" },
    { "vec8_i64_avx512_bad", '!', "typedef long L8a __attribute__((vector_size(64))); __attribute__((target(\"avx512f\"))) L8a vec8_i64_avx512_bad(L8a a, L8a b) { return a ^ b; }",
      "typedef long L8a __attribute__((vector_size(64))); __attribute__((target(\"avx512f\"))) L8a vec8_i64_avx512_bad(L8a a, L8a b) { L8a r = a ^ b; r[7] ^= 1; return r; }" },
    { "vec8_i64_avx2", '=', "typedef long L8b __attribute__((vector_size(64))); __attribute__((target(\"avx2\"))) L8b vec8_i64_avx2(const L8b* p, const L8b* q) { return *p ^ *q; }",
      "typedef long L8b __attribute__((vector_size(64))); __attribute__((target(\"avx2\"))) L8b vec8_i64_avx2(const L8b* p, const L8b* q) { return *q ^ *p; }" },
    { "vec8_i64_avx2_bad", '!', "typedef long L8b __attribute__((vector_size(64))); __attribute__((target(\"avx2\"))) L8b vec8_i64_avx2_bad(const L8b* p, const L8b* q) { return *p ^ *q; }",
      "typedef long L8b __attribute__((vector_size(64))); __attribute__((target(\"avx2\"))) L8b vec8_i64_avx2_bad(const L8b* p, const L8b* q) { L8b r = *p ^ *q; r[7] ^= 1; return r; }" },
    { "vec8_i64_sse", '=', "typedef long L8s __attribute__((vector_size(64))); L8s vec8_i64_sse(const L8s* p, const L8s* q) { return *p ^ *q; }",
      "typedef long L8s __attribute__((vector_size(64))); L8s vec8_i64_sse(const L8s* p, const L8s* q) { return *q ^ *p; }" },
    { "vec8_i64_sse_bad", '!', "typedef long L8s __attribute__((vector_size(64))); L8s vec8_i64_sse_bad(const L8s* p, const L8s* q) { return *p ^ *q; }",
      "typedef long L8s __attribute__((vector_size(64))); L8s vec8_i64_sse_bad(const L8s* p, const L8s* q) { L8s r = *p ^ *q; r[7] ^= 1; return r; }" },
    { "vec4_i128", '=', "typedef unsigned __int128 Q4 __attribute__((vector_size(64))); Q4 vec4_i128(Q4 a, Q4 b) { return a + b; }",
      "typedef unsigned __int128 Q4 __attribute__((vector_size(64))); Q4 vec4_i128(Q4 a, Q4 b) { return b + a; }" },
    { "vec4_i128_bad", '!', "typedef unsigned __int128 Q4 __attribute__((vector_size(64))); Q4 vec4_i128_bad(Q4 a, Q4 b) { return a + b; }",
      "typedef unsigned __int128 Q4 __attribute__((vector_size(64))); Q4 vec4_i128_bad(Q4 a, Q4 b) { Q4 r = a + b; r[3] += 1; return r; }" },
    { "sys_void", '=', "void sys_void(long n, long a) { __asm__ volatile(\"syscall\" : : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); }",
      BUSTER_EQ_ASM("sys_void", "movq %rdi, %rax\\n movq %rsi, %rdi\\n syscall\\n retq") },
    { "sys_void_bad", '!', "void sys_void_bad(long n, long a) { __asm__ volatile(\"syscall\" : : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); }",
      BUSTER_EQ_ASM("sys_void_bad", "movq %rdi, %rax\\n leaq 1(%rsi), %rdi\\n syscall\\n retq") },
    { "sys_plain", '=', "long sys_plain(long n, long a) { long r; __asm__(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }",
      BUSTER_EQ_ASM("sys_plain", "movq %rdi, %rax\\n movq %rsi, %rdi\\n syscall\\n retq") },
    { "sys_plain_bad", '!', "long sys_plain_bad(long n, long a) { long r; __asm__(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }",
      BUSTER_EQ_ASM("sys_plain_bad", "leaq 1(%rdi), %rax\\n movq %rsi, %rdi\\n syscall\\n retq") },
    { "sys_ws", '=', "long sys_ws(long n, long a) { long r; __asm__ volatile(\"\\n\\tsyscall\\n\" : \"=a\"(r) : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }",
      BUSTER_EQ_ASM("sys_ws", "movq %rdi, %rax\\n movq %rsi, %rdi\\n syscall\\n retq") },
    { "sys_ws_bad", '!', "long sys_ws_bad(long n, long a) { long r; __asm__ volatile(\"\\n\\tsyscall\\n\" : \"=a\"(r) : \"a\"(n), \"D\"(a) : \"rcx\", \"r11\", \"memory\"); return r; }",
      BUSTER_EQ_ASM("sys_ws_bad", "movq %rdi, %rax\\n xorl %edi, %edi\\n syscall\\n retq") },
    // Negative displacement folded into a local's base address stays inside the same local and version.
    { "local_neg_disp", '=', "void local_neg_disp(int c, unsigned char x) { unsigned char a[128]; a[63] = 0; a[127] = 0; ext_p((int*)a); long n = c < 56 ? 1 : 2; a[n * 64 - 1] = x; ext_p((int*)a); }",
      "void local_neg_disp(int c, unsigned char x) { unsigned char a[128]; a[63] = 0; a[127] = 0; ext_p((int*)a); if (c < 56) { a[63] = x; } else { a[127] = x; } ext_p((int*)a); }" },
    { "local_neg_disp_bad", '!', "void local_neg_disp_bad(int c, unsigned char x) { unsigned char a[128]; a[63] = 0; a[127] = 0; ext_p((int*)a); long n = c < 56 ? 1 : 2; a[n * 64 - 1] = x; ext_p((int*)a); }",
      "void local_neg_disp_bad(int c, unsigned char x) { unsigned char a[128]; a[63] = 0; a[127] = 0; ext_p((int*)a); if (c < 56) { a[63] = (unsigned char)(x ^ 1u); } else { a[127] = x; } ext_p((int*)a); }" },
};

#define BUSTER_EQ_PAIRS ((uint32_t)(sizeof(eq_pairs) / sizeof(eq_pairs[0])))

// Two versions of a kernel, both from clang. The second one is built for AVX2.
static const char eq_version_head[] = "typedef unsigned long ul; typedef unsigned char V __attribute__((vector_size(32), aligned(1), may_alias));\n"
                                      "extern unsigned (*action)(unsigned);\n"
                                      "typedef int L __attribute__((vector_size(64))); typedef int U __attribute__((vector_size(64), aligned(4), may_alias));\n"
                                      "typedef double D __attribute__((vector_size(16), aligned(8), may_alias));\n"
                                      "#define E4(i) (i) ^ (i) >> 1, (i) + 1 ^ (i) + 1 >> 1, (i) + 2 ^ (i) + 2 >> 1, (i) + 3 ^ (i) + 3 >> 1\n"
                                      "#define E16(i) E4(i), E4(i + 4), E4(i + 8), E4(i + 12)\n#define E128 E16(0), E16(16), E16(32), E16(48), E16(64), E16(80), E16(96), E16(112)\n"
                                      "#define E256(i) E16(i), E16(i + 16), E16(i + 32), E16(i + 48), E16(i + 64), E16(i + 80), E16(i + 96), E16(i + 112), E16(i + 128), E16(i + 144), E16(i + 160), "
                                      "E16(i + 176), E16(i + 192), E16(i + 208), E16(i + 224), E16(i + 240)\n"
                                      "#define E2048 E256(0), E256(256), E256(512), E256(768), E256(1024), E256(1280), E256(1536), E256(1792)\n";

static const EqPair eq_versions[] = {
    // With action(n) = n + 1, choose(1) returns 2 in the first version and 9 in the second (#7178).
    { "choose", 'j', "unsigned choose(unsigned n) { if (n == 0) return 7; __attribute__((musttail)) return action(n); }",
      "unsigned choose(unsigned n) { return n ? 9 : 7; }" },
    { "choose_call", '!', "unsigned choose_call(unsigned n) { if (n == 0) return 7; return action(n); }",
      "unsigned choose_call(unsigned n) { return n ? 9 : 7; }" },
    { "choose_zero", '!', "unsigned choose_zero(unsigned n) { if (n == 0) return 7; __attribute__((musttail)) return action(n); }",
      "unsigned choose_zero(unsigned n) { return n ? 9 : 8; }" },
    // The last table entry is tried first. Check that the local jump reaches zero before the other path's tail call
    // leaves the result undecided. Stopping at the local jump would miss the changed return in choose_mixed_zero.
    { "choose_mixed", 'j', "unsigned choose_mixed(unsigned n) { static void* const t[] = { &&call, &&zero }; goto *t[n == 0]; zero: return 7; call: { __attribute__((musttail)) return action(n); } }",
      "unsigned choose_mixed(unsigned n) { return n ? 9 : 7; }" },
    { "choose_mixed_zero", '!', "unsigned choose_mixed_zero(unsigned n) { static void* const t[] = { &&call, &&zero }; goto *t[n == 0]; zero: return 7; call: { __attribute__((musttail)) return action(n); } }",
      "unsigned choose_mixed_zero(unsigned n) { return n ? 9 : 8; }" },
    // The second version may read another byte only from a page that the first one uses.
    { "page_block", '=', "int page_block(const unsigned char* p) { return p[0]; }", "int page_block(const unsigned char* p) { (void)*(const volatile V*)((ul)p & ~31ul); return p[0]; }" },
    { "page_next_bad", '!', "int page_next_bad(const unsigned char* p) { return p[0]; }", "int page_next_bad(const unsigned char* p) { (void)*(const volatile unsigned char*)(p + 1); return p[0]; }" },
    { "page_before_bad", '!', "int page_before_bad(const unsigned char* p) { return p[0]; }", "int page_before_bad(const unsigned char* p) { (void)*(const volatile unsigned char*)(p - 1); return p[0]; }" },
    { "page_rest", '=', "int page_rest(const unsigned char* p) { return ((ul)p & 4095) <= 4064 ? p[0] : 0; }", "int page_rest(const unsigned char* p) { if (((ul)p & 4095) <= 4064) { return ((const volatile V*)p)[0][0]; } return 0; }" },
    { "page_rest_bad", '!', "int page_rest_bad(const unsigned char* p) { return ((ul)p & 4095) <= 4065 ? p[0] : 0; }", "int page_rest_bad(const unsigned char* p) { if (((ul)p & 4095) <= 4065) { return ((const volatile V*)p)[0][0]; } return 0; }" },
    { "page_start", '=', "int page_start(const unsigned char* p) { return ((ul)p & 4095) >= 24 ? p[0] : 0; }", "int page_start(const unsigned char* p) { if (((ul)p & 4095) >= 24) { (void)*(const volatile unsigned char*)(p - 24); return p[0]; } return 0; }" },
    { "page_start_bad", '!', "int page_start_bad(const unsigned char* p) { return ((ul)p & 4095) >= 23 ? p[0] : 0; }", "int page_start_bad(const unsigned char* p) { if (((ul)p & 4095) >= 23) { (void)*(const volatile unsigned char*)(p - 24); return p[0]; } return 0; }" },
    { "page_between", '=', "int page_between(const unsigned char* p) { return p[0] + p[4000]; }", "int page_between(const unsigned char* p) { (void)*(const volatile unsigned char*)(p + 2000); return p[0] + p[4000]; }" },
    { "page_between_bad", '!', "int page_between_bad(const unsigned char* p) { return p[0] + p[4200]; }", "int page_between_bad(const unsigned char* p) { (void)*(const volatile unsigned char*)(p + 2000); return p[0] + p[4200]; }" },
    { "page_index", '=', "int page_index(const unsigned char* p, long i) { return p[i]; }", "int page_index(const unsigned char* p, long i) { (void)*(const volatile V*)((ul)(p + i) & ~31ul); return p[i]; }" },
    { "page_index_bad", '!', "int page_index_bad(const unsigned char* p, long i) { return p[i]; }", "int page_index_bad(const unsigned char* p, long i) { (void)*(const volatile V*)(((ul)(p + i) & ~31ul) + 32); return p[i]; }" },
    { "page_few", '=', "int page_few(const unsigned char* p, unsigned i) { return p[i & 7]; }", "int page_few(const unsigned char* p, unsigned i) { return p[(i ^ 5) % 8 ^ 5]; }" },
    { "page_few_bad", '!', "int page_few_bad(const unsigned char* p, unsigned i) { return p[i & 7]; }", "int page_few_bad(const unsigned char* p, unsigned i) { (void)*(const volatile unsigned char*)(p + 7); return p[i & 7]; }" },
    { "page_path_bad", '!', "int page_path_bad(const unsigned char* p, int k) { return k ? p[0] : 0; }", "int page_path_bad(const unsigned char* p, int k) { int v = *(const volatile unsigned char*)p; return k ? v : 0; }" },
    { "page_far_bad", '!', "int page_far_bad(const unsigned char* p) { return p[0]; }", "int page_far_bad(const unsigned char* p) { (void)*(const volatile unsigned char*)(p + 8192); return p[0]; }" },
    { "page_ones", '=', "int page_ones(const unsigned char* p, unsigned i) { return p[(i & 3) | 4]; }", "int page_ones(const unsigned char* p, unsigned i) { i &= 3; int a = i & 1 ? *(const volatile unsigned char*)(p + 5 + (i & 2)) : *(const volatile unsigned char*)(p + 4 + (i & 2)); return a; }" },
    { "page_many", '=', "int page_many(const unsigned char* p, unsigned i) { return p[i & 127]; }", "int page_many(const unsigned char* p, unsigned i) { return p[(i ^ 90) % 128 ^ 90]; }" },
    { "page_many_bad", '?', "int page_many_bad(const unsigned char* p, unsigned i) { return p[i & 127]; }", "int page_many_bad(const unsigned char* p, unsigned i) { i &= 127; return p[i == 100 ? 101 : i]; }" },
    // Which lanes a mask chooses counts together with the place.
    { "page_masked", '=', "void page_masked(int* o, const int* p, unsigned i, unsigned short k) { *(U*)o = (U)__builtin_ia32_loaddqusi512_mask(p + (i & 1), (L){ 0 }, k & 5); }", "void page_masked(int* o, const int* p, unsigned i, unsigned short k) { p += i & 1; int a = k & 1 ? *(const volatile int*)p : 0, b = k & 4 ? *(const volatile int*)(p + 2) : 0; __builtin_memset(o, 0, 64); o[0] = a; o[2] = b; }" },
    { "page_masked_bad", '!', "void page_masked_bad(int* o, const int* p, unsigned i, unsigned short k) { *(U*)o = (U)__builtin_ia32_loaddqusi512_mask(p + (i & 1), (L){ 0 }, k & 5); }", "void page_masked_bad(int* o, const int* p, unsigned i, unsigned short k) { p += i & 1; int a = *(const volatile int*)p, b = k & 4 ? *(const volatile int*)(p + 2) : 0; __builtin_memset(o, 0, 64); o[0] = k & 1 ? a : 0; o[2] = b; }" },
    // And it writes the bytes that the first one writes, and no others.
    { "write_few", '=', "int write_few(unsigned char* p, unsigned i, int v) { p[i & 7] = v; return p[3]; }", "int write_few(unsigned char* p, unsigned i, int v) { int r = i % 8 == 3 ? (unsigned char)v : p[3]; p[i & 7] = v; return r; }" },
    { "write_few_bad", '!', "int write_few_bad(unsigned char* p, unsigned i, int v) { p[i & 7] = v; return p[3]; }", "int write_few_bad(unsigned char* p, unsigned i, int v) { int r = p[3]; p[i & 7] = v; return r; }" },
    { "write_back_bad", '!', "void write_back_bad(unsigned char* p, unsigned i, unsigned char v) { p[i & 7] = v; }", "void write_back_bad(unsigned char* p, unsigned i, unsigned char v) { ul w; __builtin_memcpy(&w, p, 8); w = (w & ~(255ul << 8 * (i & 7))) | (ul)v << 8 * (i & 7); __builtin_memcpy(p, &w, 8); }" },
    { "write_more_bad", '!', "void write_more_bad(unsigned char* p) { p[0] = p[1]; }", "void write_more_bad(unsigned char* p) { unsigned char v = p[1]; *(volatile unsigned char*)(p + 1) = v; p[0] = v; }" },
    { "write_page_bad", '!', "void write_page_bad(unsigned char* p) { if (((ul)p & 4095) < 4000) { p[0] = p[1]; } }", "void write_page_bad(unsigned char* p) { if (((ul)p & 4095) < 4000) { unsigned char v = p[1]; *(volatile unsigned char*)(p + 1) = v; p[0] = v; } }" },
    { "write_near_bad", '!', "int write_near_bad(unsigned char* p, long i, long j, int v) { int r = p[j]; p[i] = v; return r; }", "int write_near_bad(unsigned char* p, long i, long j, int v) { int r = *(volatile unsigned char*)(p + j); p[i] = v; long d = j - i; __asm__(\"\" : \"+r\"(d)); if (d == 1) { *(volatile unsigned char*)(p + j) = r; } return r; }" },
    // A table that only the second version has.
    { "table_sums", '=', "int table_sums(unsigned x) { return (x & 7) + (x & 3); }", "static const unsigned char ts[8] = { 0, 2, 4, 6, 4, 6, 8, 10 }; int table_sums(unsigned x) { return ts[x & 7]; }" },
    { "table_sums_bad", '!', "int table_sums_bad(unsigned x) { return (x & 7) + (x & 3); }", "static const unsigned char tb[8] = { 0, 2, 4, 6, 4, 6, 8, 11 }; int table_sums_bad(unsigned x) { return tb[x & 7]; }" },
    { "table_beyond_bad", '!', "int table_beyond_bad(unsigned x) { return x & 8 ? 0 : (x & 7) + 1; }", "static const unsigned char te[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; static const unsigned char tf[24] = { 1 }; int table_beyond_bad(unsigned x) { int v = *(const volatile unsigned char*)&te[x & 15]; return x & 8 ? tf[x & 7 | 8] : v; }" },
    { "table_large", '=', "int table_large(unsigned x) { x &= 127; return x ^ x >> 1; }", "static const unsigned char tl[128] = { E128 }; int table_large(unsigned x) { return tl[x & 127]; }" },
    { "table_large_bad", '!', "int table_large_bad(unsigned x) { x &= 127; return x ^ x >> 1; }", "static const unsigned char tm[128] = { E128, [77] = 1 }; int table_large_bad(unsigned x) { return tm[x & 127]; }" },
    // The largest table has 4,096 bytes, and of a larger one nothing is said.
    { "table_largest", '=', "int table_largest(unsigned x) { x &= 2047; return (x ^ x >> 1) + 5; }", "static const unsigned short tlg[2048] = { E2048 }; int table_largest(unsigned x) { return tlg[x & 2047] + 5; }" },
    { "table_largest_bad", '!', "int table_largest_bad(unsigned x) { x &= 2047; return x ^ x >> 1; }", "static const unsigned short tlb[2048] = { E2048, [0] = 9 }; int table_largest_bad(unsigned x) { return tlb[x & 2047]; }" },
    { "table_too_large", 'n', "int table_too_large(unsigned x) { x &= 2047; return x ^ x >> 1; }", "static const unsigned short ttl[2049] = { E2048 }; int table_too_large(unsigned x) { return ttl[x & 2047]; }" },
    { "table_of_one", '=', "int table_of_one(unsigned x) { return 6; }", "static const volatile unsigned char tone[1] = { 6 }; int table_of_one(unsigned x) { return tone[x & 0]; }" },
    { "table_unused", '=', "int table_unused(int x) { return x; }", "static const int tu[4] = { 1, 2, 3, 4 }; int table_unused(int x) { (void)*(const volatile int*)&tu[x & 3]; return x; }" },
    // A variable is one, even if the first version doesn't have it or has a constant in its place.
    { "variable_unused_bad", '!', "int variable_unused_bad(int x) { return x; }", "static int vu[4]; void vu_use(int i) { vu[i] += 1; } int variable_unused_bad(int x) { (void)*(volatile int*)&vu[x & 3]; return x; }" },
    { "variable_own_bad", '!', "int variable_own_bad(int x) { return x; }", "static int vo; void vo_use(int i) { vo += i; } int variable_own_bad(int x) { return x + vo; }" },
    { "variable_first_bad", '!', "int variable_first_bad(int x) { return x + 5; }", "static int vf = 5; void vf_use(int i) { vf += i; } int variable_first_bad(int x) { return x + vf; }" },
    { "variable_constant_bad", '!', "static const int vc[2] = { 5, 6 }; int variable_constant_bad(int x) { return x + vc[x & 1]; }", "static int vc[2] = { 5, 6 }; void vc_use(int i) { vc[i] = i; } int variable_constant_bad(int x) { return x + vc[x & 1]; }" },
    { "variable_nameless", 'n', "int variable_nameless(int x) { return x + 5; }", BUSTER_EQ_ASM("variable_nameless", "movl 1f(%rip), %eax\\n addl %edi, %eax\\n retq\\n .data\\n 1: .long 5\\n .text") },
    { "variable_shared", '=', "static int vs; void vs_use(int i) { vs = i; } int variable_shared(int x) { return x + vs; }", "static int vs; void vs_use(int i) { vs = i; } int variable_shared(int x) { return vs + x; }" },
    { "table_past_bad", '!', "int table_past_bad(unsigned x) { x &= 255; return x < 128 ? x ^ x >> 1 : 5; }", "static const unsigned char tn[128] = { E128 }; static const unsigned char tp[128] = { E128, [3] = 9 }; int table_past_bad(unsigned x) { int v = *(const volatile unsigned char*)&tn[x & 255]; return x & 128 ? tp[x & 127] * 0 + 5 : v; }" },
    { "table_end_bad", '!', "int table_end_bad(void) { return 0x0807; }", "static const unsigned char tq[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; static const unsigned char tr[24] = { 1 }; int tr_use(int i) { return tr[i]; } int table_end_bad(void) { return *(const volatile unsigned __attribute__((aligned(1)))*)(tq + 6) & 0xFFFF; }" },
    // Loops that only one version has.
    { "loop_second", '3', "int loop_second(unsigned x) { return __builtin_popcount(x); }", "int loop_second(unsigned x) { int n = 0; while (x != 0) { x &= x - 1; n += 1; __asm__(\"\" : \"+r\"(x)); } return n; }" },
    { "loop_second_bad", '!', "int loop_second_bad(unsigned x) { return __builtin_popcount(x); }", "int loop_second_bad(unsigned x) { int n = 0; while (x != 0) { x &= x - 1; n += n < 2; __asm__(\"\" : \"+r\"(x)); } return n; }" },
    { "loop_first", '3', "int loop_first(unsigned x) { int n = 0; while (x != 0) { x &= x - 1; n += 1; } return n; }", "int loop_first(unsigned x) { return __builtin_popcount(x); }" },
    { "loop_first_bad", '!', "int loop_first_bad(unsigned x) { int n = 0; while (x != 0) { x &= x - 1; n += 1; } return n; }", "int loop_first_bad(unsigned x) { return __builtin_popcount(x >> 1) + (x & 1 & ~(x >> 31)); }" },
    { "loop_second_late", 'p', "int loop_second_late(unsigned x) { return __builtin_popcount(x); }", "int loop_second_late(unsigned x) { int n = 0; _Pragma(\"clang loop unroll(disable)\") while (x != 0) { x &= x - 1; n += 1; __asm__(\"\" : \"+r\"(x)); if (n == 20) { __asm__ volatile(\"nop\"); } } return n; }" },
    { "loop_hangs", 'p', "int loop_hangs(int x) { return x; }", BUSTER_EQ_ASM("loop_hangs", "1: cmpl $77, %edi\\n je 1b\\n movl %edi, %eax\\n retq") },
    { "loop_forever", '?', "int loop_forever(int x) { return x; }", BUSTER_EQ_ASM("loop_forever", "1: jmp 1b\\n movl %edi, %eax\\n retq") },
    // Both versions are clang's, whose code relies on it that a caller extends narrow arguments.
    { "narrow_mask", '=', "ul narrow_mask(unsigned short a, unsigned short b) { return a & b; }", "ul narrow_mask(unsigned short a, unsigned short b) { return a & b; }" },
    { "narrow_signed", '=', "long narrow_signed(int a, int b, int c, int d, int e, int f, signed char g, short h) { return g * 3 + h; }", "long narrow_signed(int a, int b, int c, int d, int e, int f, signed char g, short h) { return g + h + 2 * g; }" },
    { "narrow_kept", '=', "ul narrow_kept(unsigned short a) { return a; }", BUSTER_EQ_ASM("narrow_kept", "movl %edi, %eax\\n retq") },
    { "narrow_bad", '!', "long narrow_bad(short a) { return (unsigned short)a; }", BUSTER_EQ_ASM("narrow_bad", "movl %edi, %eax\\n retq") },
    { "narrow_above_bad", '!', "ul narrow_above_bad(unsigned short a) { return a; }", BUSTER_EQ_ASM("narrow_above_bad", "movq %rdi, %rax\\n retq") },
    // AVX2 compares with a sign only.
    { "below_turned", '=', "int below_turned(unsigned a, unsigned b) { return a < b; }", "int below_turned(unsigned a, unsigned b) { a ^= 1u << 31; __asm__(\"\" : \"+r\"(a)); b ^= 1u << 31; __asm__(\"\" : \"+r\"(b)); return (int)a < (int)b; }" },
    { "below_turned_bad", '!', "int below_turned_bad(unsigned a, unsigned b) { return a < b; }", "int below_turned_bad(unsigned a, unsigned b) { a ^= 1u << 31; __asm__(\"\" : \"+r\"(a)); b ^= 1u << 30; __asm__(\"\" : \"+r\"(b)); return (int)a < (int)b; }" },
    { "small_signed_bad", '!', "int small_signed_bad(unsigned a, unsigned b) { return (signed char)((a & 127) + (b & 127)); }", "int small_signed_bad(unsigned a, unsigned b) { return (a & 127) + (b & 127); }" },
    // Where the bits of a load need those of its address first, in the middle of others. And the least of two is one of them.
    { "rounded", '=', "ul rounded(ul p) { return *(ul*)(p & ~63ul); }", "ul rounded(ul p) { const unsigned* q = (const unsigned*)(p & ~63ul); ul a = *(const volatile unsigned*)(q + 1); return a << 32 | *(const volatile unsigned*)q; }" },
    { "rounded_bad", '!', "ul rounded_bad(ul p) { const unsigned* q = (const unsigned*)(p & ~63ul); return (ul)q[1] << 32 | q[0]; }", "ul rounded_bad(ul p) { const unsigned* q = (const unsigned*)(p & ~63ul); ul a = *(const volatile unsigned*)q; return a << 32 | *(const volatile unsigned*)(q + 1); }" },
    { "least", '=', "int least(unsigned a, unsigned b) { return a <= b; }", "int least(unsigned a, unsigned b) { unsigned m = a < b ? a : b; __asm__(\"\" : \"+r\"(m)); return m == a; }" },
    { "least_bad", '!', "int least_bad(unsigned a, unsigned b) { return a < b; }", "int least_bad(unsigned a, unsigned b) { unsigned m = a < b ? a : b; __asm__(\"\" : \"+r\"(m)); return m == a; }" },
    // A static function that is still called, and registers that nothing is known of.
    { "static_kept", '=', "int static_kept(int x) { return (x * 3 + 1) ^ (x * 15 + 16); }", "__attribute__((noinline)) static int in_kept(int x) { return x * 3 + 1; } int static_kept(int x) { return in_kept(x) ^ in_kept(5 * x + 5); }" },
    { "static_kept_bad", '!', "int static_kept_bad(int x) { return (x * 3 + 1) ^ (x * 15 + 16); }", "__attribute__((noinline)) static int in_kept_bad(int x) { return x * 3 + (x != 99); } int static_kept_bad(int x) { return in_kept_bad(x) ^ in_kept_bad(5 * x + 5); }" },
    { "static_both_bad", '!', "__attribute__((noinline)) static int in_both(int x) { return x * 3 + 1; } int static_both_bad(int x) { return in_both(x); }", "__attribute__((noinline)) static int in_both(int x) { return x * 3 + 2; } int static_both_bad(int x) { return in_both(x); }" },
    { "code_none_bad", '!', "int code_none_bad(int x) { return x; }", BUSTER_EQ_ASM("code_none_bad", "") },
    { "register_unset_bad", '!', "int register_unset_bad(int x) { return x; }", BUSTER_EQ_ASM("register_unset_bad", "vmovd %xmm9, %eax\\n retq") },
    { "mask_unset_bad", '!', "int mask_unset_bad(int x) { return 0; }", BUSTER_EQ_ASM("mask_unset_bad", "kmovd %k3, %eax\\n retq") },
    // A helper whose call the second version has written out, which only a comparison shows here. Without the steps to look again, that is
    // no difference yet.
    { "helper_pointer", '=', "int hp_more(int x) { return x + 1; } int helper_pointer(int x) { int (*f)(int) = hp_more; return f(x); }", "int hp_more(int x) { return x + 1; } int helper_pointer(int x) { return x + 1; }" },
    // One of these raises an exception for a quiet NaN, and the other doesn't. That is no part of a proof (eq_test_signals), and the bits of the result are.
    { "compare_signals", '=', "int compare_signals(const D* a, const D* b) { return __builtin_ia32_movmskpd(__builtin_ia32_cmpsd(*a, *b, 0)) & 1; }",
      "int compare_signals(const D* a, const D* b) { return __builtin_ia32_movmskpd(__builtin_ia32_cmpsd(*a, *b, 16)) & 1; }" },
    { "compare_signals_bad", '!', "int compare_signals_bad(const D* a, const D* b) { return __builtin_ia32_movmskpd(__builtin_ia32_cmpsd(*a, *b, 0)) & 1; }",
      "int compare_signals_bad(const D* a, const D* b) { return __builtin_ia32_movmskpd(__builtin_ia32_cmpsd(*a, *b, 8)) & 1; }" },
    // Where a function reads FP exception flags (fetestexcept or stmxcsr), signalling comis* and quiet ucomis* differ on NaN (#6796).
    { "fenv_compare_same", '=',
      "int fetestexcept(int); int fenv_compare_same(double a, double b) { unsigned char c = 0; __asm__ volatile(\"comisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }",
      "int fetestexcept(int); int fenv_compare_same(double a, double b) { unsigned char c = 0; __asm__ volatile(\"comisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }" },
    { "fenv_compare_bad", '!',
      "int fetestexcept(int); int fenv_compare_bad(double a, double b) { unsigned char c = 0; __asm__ volatile(\"comisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }",
      "int fetestexcept(int); int fenv_compare_bad(double a, double b) { unsigned char c = 0; __asm__ volatile(\"ucomisd %2, %1; seta %0\" : \"=q\"(c) : \"x\"(b), \"x\"(a)); return fetestexcept(1) + c; }" },
    { "fenv_mxcsr_bad", '!',
      "unsigned fenv_mxcsr_bad(double a, double b) { unsigned m = 0u; __asm__ volatile(\"comisd %2, %1; stmxcsr %0\" : \"=m\"(m) : \"x\"(b), \"x\"(a)); return m & 1u; }",
      "unsigned fenv_mxcsr_bad(double a, double b) { unsigned m = 0u; __asm__ volatile(\"ucomisd %2, %1; stmxcsr %0\" : \"=m\"(m) : \"x\"(b), \"x\"(a)); return m & 1u; }" },
    { "fenv_vcomis_bad", '!',
      "unsigned fenv_vcomis_bad(double a, double b) { unsigned m = 0u; __asm__ volatile(\"vcomisd %2, %1; vstmxcsr %0\" : \"=m\"(m) : \"x\"(b), \"x\"(a)); return m & 1u; }",
      "unsigned fenv_vcomis_bad(double a, double b) { unsigned m = 0u; __asm__ volatile(\"vucomisd %2, %1; vstmxcsr %0\" : \"=m\"(m) : \"x\"(b), \"x\"(a)); return m & 1u; }" },
    // clang aligns both arrays of the first version to 16, and says in its debug information which one asks for that.
    { "array_kernel", '=', "void ext_p(int*); void array_kernel(void) { char a[16]; a[0] = 1; ext_p((int*)a); }",
      "void ext_p(int*); void array_kernel(void) { struct { _Alignas(16) char x[8]; char a[16]; } s; s.a[0] = 1; ext_p((int*)s.a); }" },
    { "array_kernel_bad", '!', "void ext_p(int*); void array_kernel_bad(void) { _Alignas(16) char a[16]; a[0] = 1; ext_p((int*)a); }",
      "void ext_p(int*); void array_kernel_bad(void) { struct { _Alignas(16) char x[8]; char a[16]; } s; s.a[0] = 1; ext_p((int*)s.a); }" },
    { "helper_pointer_bad", '!', "int hb_more(int x) { return x + 1; } int helper_pointer_bad(int x) { int (*f)(int) = hb_more; return f(x); }", "int hb_more(int x) { return x + 1; } int helper_pointer_bad(int x) { return x + 2; }" },
};

#define BUSTER_EQ_VERSIONS ((uint32_t)(sizeof(eq_versions) / sizeof(eq_versions[0])))

// Asks the processor whether the comparison TEST holds for number K of eq_test_signals, and whether it raises the invalid exception.
#define BUSTER_EQ_ASK(test) \
    { \
        uint32_t status = 0x1F80u; \
        __m128d holds; \
        __asm__ volatile("vldmxcsr %1\n vcmpsd %4, %3, %2, %0\n vstmxcsr %1" : "=x"(holds), "+m"(status) : "x"(_mm_set_sd(numbers[k][0])), "m"(numbers[k][1]), "i"(test)); \
        answers[test] |= ((uint32_t)_mm_movemask_pd(holds) & 1u) << k; \
        raised[test] |= (status & 1u) << k; \
    }
#define BUSTER_EQ_ASK_FOUR(test) BUSTER_EQ_ASK(test) BUSTER_EQ_ASK(test + 1) BUSTER_EQ_ASK(test + 2) BUSTER_EQ_ASK(test + 3)

// The 32 comparisons of floating-point numbers ask 16 questions, which eq_float_answers has. The two that ask the same give the same bits, and one of them
// raises the invalid exception for a quiet NaN. The tool doesn't look at that: compare_signals is a pair of such two, and is proved. The guide says so,
// and has to change with this if the tool ever does look.
static bool eq_test_signals(void)
{
    static const double numbers[4][2] = { { 1.0, 2.0 }, { 2.0, 2.0 }, { 2.0, 1.0 }, { __builtin_nan(""), 1.0 } }; // less, equal, greater, and no number
    uint32_t answers[32] = { 0u };
    uint32_t raised[32] = { 0u };
    bool ok = true;
    const uint32_t before = _mm_getcsr();
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        BUSTER_EQ_ASK_FOUR(0)
        BUSTER_EQ_ASK_FOUR(4)
        BUSTER_EQ_ASK_FOUR(8)
        BUSTER_EQ_ASK_FOUR(12)
        BUSTER_EQ_ASK_FOUR(16)
        BUSTER_EQ_ASK_FOUR(20)
        BUSTER_EQ_ASK_FOUR(24)
        BUSTER_EQ_ASK_FOUR(28)
    }
    _mm_setcsr(before);
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        const bool same = answers[i] == eq_float_answers[i] && answers[i + 16u] == eq_float_answers[i];
        const bool one = (raised[i] ^ raised[i + 16u]) == 8u && (raised[i] & raised[i + 16u]) == 0u;
        if (!same || !one)
        {
            printf("wf_equiv: the comparisons %u and %u hold for %x and %x, not %x, and raise exceptions for %x and %x\n", i, i + 16u, answers[i], answers[i + 16u], eq_float_answers[i],
                   raised[i], raised[i + 16u]);
        }
        ok = ok && same && one;
    }
    printf("  signals    the 32 comparisons of floating-point numbers answer 16 questions, and one of each two raises an exception for a quiet NaN, which isn't compared\n");
    return ok;
}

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

// Writes one side of the COUNT PAIRS into PATH, after HEAD and before TAIL.
static bool eq_write_text(const char* path, const char* head, const EqPair* pairs, uint32_t count, const char* tail, bool ours)
{
    FILE* const f = fopen(path, "w");
    bool ok = f != NULL;
    if (ok)
    {
        ok = fputs(head, f) >= 0;
        for (uint32_t i = 0u; i < count && ok; i += 1u)
        {
            ok = fprintf(f, "%s\n", ours ? pairs[i].ours : pairs[i].theirs) > 0;
        }
        ok = ok && fputs(tail, f) >= 0;
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

// However few steps there are, two functions that are equal aren't different. Judges function A of clang's with numbers of them up to
// what a pair takes. Returns whether that is so, and adds to UNSETTLED how many of the verdicts are open.
static bool eq_judge_with_few_steps(EqRun* run, EqLoaded* l, uint32_t a, const char* name, uint32_t* unsettled)
{
    const uint64_t all = run->limit;
    bool ok = true;
    for (uint64_t limit = 32u; limit <= 65536u; limit += limit / 2u)
    {
        EqResult few = { 0 };
        run->limit = limit;
        eq_judge_one(run, l, a, NULL, &few);
        *unsettled += few.verdict == EQ_UNDECIDED ? 1u : 0u;
        if (few.verdict == EQ_DIFFERS || few.verdict == EQ_ORDER)
        {
            printf("wf_equiv: the pair %s with %llu steps is '%s', %s\n", name, (unsigned long long)limit, eq_verdict_names[few.verdict], few.why);
            ok = false;
        }
    }
    run->limit = all;
    return ok;
}

// What eq_judge_pairs counts besides the verdicts that are as expected.
typedef struct EqPairCounts EqPairCounts;
struct EqPairCounts
{
    uint32_t refused;   // as expected, and no proof
    uint32_t unsettled; // open with too few steps
};

// What judging a pair found.
typedef struct EqPairFound EqPairFound;
struct EqPairFound
{
    uint32_t unsettled;
    bool fine; // as expected, with all steps and with fewer
    bool refused;
    bool done; // a process got to the end of it
};

// The pairs whose objects are in LOADED, with what was found for each.
typedef struct EqPairWork EqPairWork;
struct EqPairWork
{
    EqRun* run;
    EqLoaded* loaded;
    const EqPair* pairs;
    EqPairFound* found;
};

static void eq_work_pair(void* of, uint32_t number)
{
    static const enum EqVerdict verdicts[128] = { ['='] = EQ_PROVED, ['3'] = EQ_PROVED_TURNS, ['p'] = EQ_PROVED_PART, ['!'] = EQ_DIFFERS, ['o'] = EQ_ORDER, ['w'] = EQ_WIDE, ['u'] = EQ_UNDEFINED, ['n'] = EQ_UNDECIDED, ['j'] = EQ_UNDECIDED };
    const EqPairWork* const w = (const EqPairWork*)of;
    EqLoaded* const l = w->loaded;
    const EqPair* const p = &w->pairs[number];
    EqPairFound* const found = &w->found[number];
    uint32_t a = eq_function_by_name(&l->clang, p->name);
    for (uint32_t k = 0u; k < l->clang.data_count && a == UINT32_MAX; k += 1u)
    {
        a = strcmp(eq_symbol_name(&l->clang, l->clang.data[k]), p->name) == 0 ? l->clang.function_count + k : a;
    }
    EqResult r = { 0 };
    eq_judge_one(w->run, l, a, NULL, &r);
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
            eq_judge_one(w->run, l, l->clang.function_count + k, NULL, &d);
            data += d.verdict == EQ_DIFFERS ? 1u : 0u;
        }
    }
    const char e = p->expected;
    const bool reason = e != 'j' || strcmp(r.why, "an indirect jump may leave the function or reach an unknown label") == 0;
    const bool right = e == 'd' ? proved && data == 1u : data != 0u ? false : e == '?' ? !eq_is_proof(v) : e == 'c' ? proved && r.reordered : e == 'W' ? v == EQ_WIDE && r.reordered : v == verdicts[(uint8_t)e] && !r.reordered && reason;
    const bool equal = (e == '=' || e == '3') && a < l->clang.function_count;
    const bool few = !equal || eq_judge_with_few_steps(w->run, l, a, p->name, &found->unsettled);
    found->refused = e != '=' && e != '3' && e != 'p' && e != 'c' && e != 'W' && right;
    if (!right)
    {
        printf("wf_equiv: the pair %s is '%s', %s\n", p->name, eq_verdict_names[v], r.why);
    }
    found->fine = right && few;
    found->done = true;
}

// Adds up what was found for COUNT PAIRS. Returns how many verdicts are the expected ones, which takes that a process got to the end of the pair.
static uint32_t eq_count_pairs(const EqPairFound* found, const EqPair* pairs, uint32_t count, EqPairCounts* counts, bool quiet)
{
    uint32_t fine = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        fine += found[i].done && found[i].fine ? 1u : 0u;
        counts->refused += found[i].done && found[i].refused ? 1u : 0u;
        counts->unsettled += found[i].unsettled;
        if (!found[i].done && !quiet)
        {
            printf("wf_equiv: no process got to the end of the pair %s\n", pairs[i].name);
        }
    }
    return fine;
}

// Judges the COUNT PAIRS, whose objects are in L, in JOBS processes. Returns how many verdicts are the expected ones, with all steps and with
// fewer.
static uint32_t eq_judge_pairs(uint32_t jobs, EqRun* run, EqLoaded* l, const EqPair* pairs, uint32_t count, EqPairCounts* counts)
{
    EqShared* const shared = (EqShared*)eq_share(sizeof(EqShared));
    EqPairWork w = { .run = run, .loaded = l, .pairs = pairs, .found = (EqPairFound*)eq_share(count * sizeof(EqPairFound)) };
    const bool ran = eq_in_processes(jobs, count, shared, eq_work_pair, &w);
    const uint32_t fine = eq_count_pairs(w.found, pairs, count, counts, false);
    if (!ran)
    {
        printf("wf_equiv: a process that judges the pairs failed\n");
    }
    return ran ? fine : 0u;
}

static bool eq_test_pairs(const EqOptions* opt, EqLoaded* l)
{
    static EqRun run;
    EqUnit u = { .name = "pairs" };
    EqUnitState s = { 0 };
    char ours[PATH_MAX];
    char object[PATH_MAX];
    eq_unit_path(opt, 0u, "c", u.source);
    eq_unit_path(opt, 0u, "ours.c", ours);
    eq_unit_path(opt, 0u, eq_compilers[0], object);
    EqOptions alone = *opt;
    alone.ours[0] = NULL;
    alone.ours[1] = NULL;
    char* argv[] = { (char*)opt->clang, "-std=gnu17", "-w", "-O1", "-fno-strict-aliasing", "-fno-optimize-sibling-calls", "-fno-vectorize", "-fno-slp-vectorize", "-fcf-protection=none", "-fno-stack-protector", "-c", ours, "-o", object, NULL };
    bool ok = eq_write_text(u.source, eq_pair_head, eq_pairs, BUSTER_EQ_PAIRS, eq_layout_text, false) && eq_write_text(ours, eq_pair_head, eq_pairs, BUSTER_EQ_PAIRS, eq_layout_text, true) &&
              eq_run_tool(argv, NULL, NULL);
    if (ok)
    {
        eq_compile(&alone, 0u, &u, &s);
        eq_list_units(opt, 0u, 1u);
    }
    const char* const wrong = !ok ? "the pairs don't compile" : s.why[0][0] != '\0' ? s.why[0] : eq_load_unit(opt, l, 0u, 0u);
    if (wrong != NULL)
    {
        printf("wf_equiv: %s\n", wrong);
    }
    eq_open_run(&run);
    EqPairCounts counts = { 0 };
    ok = wrong == NULL && eq_judge_pairs(opt->jobs, &run, l, eq_pairs, BUSTER_EQ_PAIRS, &counts) == BUSTER_EQ_PAIRS;
    printf("  pairs      %u pairs of functions or objects, %u of them refused, %u verdicts left open with too few steps\n", BUSTER_EQ_PAIRS, counts.refused, counts.unsettled);
    return ok;
}

#define BUSTER_EQ_TEST_FEW_STEPS UINT64_C(30000) // loop_first takes 18,000 for one turn and 27,000 more for three

// The same for two versions of a kernel, compared as `wf_equiv pair` does.
static bool eq_test_versions(const EqOptions* opt)
{
    static EqRun run;
    static EqLoaded l;
    const uint32_t unit = 1u;
    EqUnit u = { .name = "versions" };
    char why[2][160] = { "" };
    char second[PATH_MAX];
    eq_unit_path(opt, unit, "c", u.source);
    eq_unit_path(opt, unit, "second.c", second);
    EqOptions alone = *opt;
    alone.second = second;
    alone.flags[0] = NULL;
    alone.flags[1] = NULL;
    const bool written = eq_write_text(u.source, eq_version_head, eq_versions, BUSTER_EQ_VERSIONS, "", false) && eq_write_text(second, eq_version_head, eq_versions, BUSTER_EQ_VERSIONS, "", true);
    if (written)
    {
        eq_compile_pair(&alone, unit, &u, why);
        eq_list_units(opt, unit, 1u);
    }
    const char* const wrong = !written ? "the versions can't be written" : why[0][0] != '\0' ? why[0] : eq_load_unit(&alone, &l, unit, 0u);
    if (wrong != NULL)
    {
        printf("wf_equiv: %s\n", wrong);
    }
    eq_open_run(&run);
    run.pair = true;
    EqPairCounts counts = { 0 };
    bool ok = wrong == NULL && eq_judge_pairs(opt->jobs, &run, &l, eq_versions, BUSTER_EQ_VERSIONS, &counts) == BUSTER_EQ_VERSIONS;
    if (wrong == NULL)
    {
        // With steps for one turn of its loop and not for three, a proof has to say so.
        EqResult r = { 0 };
        run.limit = BUSTER_EQ_TEST_FEW_STEPS;
        eq_judge_one(&run, &l, eq_function_by_name(&l.clang, "loop_first"), NULL, &r);
        const bool right = r.verdict == EQ_PROVED_PART && strcmp(r.why, "for 1 turn of each loop") == 0;
        if (!right)
        {
            printf("wf_equiv: with few steps the pair loop_first is '%s', %s\n", eq_verdict_names[r.verdict], r.why);
        }
        ok = ok && right;
    }
    printf("  versions   %u pairs of versions of a kernel, %u of them refused, %u verdicts left open with too few steps\n", BUSTER_EQ_VERSIONS, counts.refused, counts.unsettled);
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

// The operands that vector instructions may have, for a test of every form. @ stands for the letter of the vectors' length, # for an
// immediate, M for a place in memory and N for how often a lane there is repeated. The first letter says who gets it: v vectors
// alone, i with an immediate, g gathers and k masks.
#define BUSTER_EQ_FORMS 8u // of so many forms of vector instructions the gate tests one. Those beside it differ in masks and lengths

static const char* const eq_wide_shapes[] = {
    "v",
    "v%@mm1, %@mm0",
    "vM, %@mm0",
    "v%@mm1, M",
    "v%@mm2, %@mm1, %@mm0",
    "v%@mm18, %@mm17, %@mm16",
    "vM, %@mm1, %@mm0",
    "vM{1toN}, %@mm1, %@mm0",
    "v%@mm2, %@mm1, %k2",
    "vM, %@mm1, %k2",
    "vM{1toN}, %@mm1, %k2",
    "v%xmm1, %@mm0",
    "v%ymm1, %@mm0",
    "v%@mm1, %xmm0",
    "v%@mm1, %ymm0",
    "v%eax, %@mm0",
    "v%rax, %@mm0",
    "v%@mm1, %eax",
    "v%@mm1, %rax",
    "v%k1, %@mm0",
    "v%@mm1, %k2",
    "v%xmm2, %@mm1, %@mm0",
    "v%@mm2, %@mm1, M",
    "v%@mm3, %@mm2, %@mm1, %@mm0",
    "i%@mm2, %@mm1, %@mm0",
    "i%xmm2, %@mm1, %@mm0",
    "i$#, %@mm1, %@mm0",
    "i$#, %@mm2, %@mm1, %@mm0",
    "i$#, M, %@mm1, %@mm0",
    "i$#, %@mm1, %xmm0",
    "i$#, %@mm1, %ymm0",
    "i$#, %@mm1, M",
    "i$#, %xmm2, %@mm1, %@mm0",
    "i$#, %ymm2, %@mm1, %@mm0",
    "i$#, %eax, %xmm1, %xmm0",
    "i$#, %rax, %xmm1, %xmm0",
    "i$#, %xmm1, %eax",
    "i$#, %xmm1, %rax",
    "g(%rax,%@mm1,4), %xmm0",
    "g(%rax,%@mm1,4), %ymm0",
    "g8(%rax,%@mm1,8), %zmm0",
    "g%xmm2, (%rax,%@mm1,4), %xmm0",
    "g%ymm2, (%rax,%@mm1,4), %ymm0",
    "k%k1, %k2",
    "k%k1, %k2, %k3",
    "k$#, %k1, %k2",
    "k%eax, %k2",
    "k%rax, %k2",
    "k%k1, %eax",
    "k%k1, %rax",
    "kM, %k2",
    "k%k1, M",
};

static bool eq_is_wanted_form(const uint8_t* bad, uint32_t line)
{
    return bad == NULL || (bad[line / 8u] >> (line % 8u) & 1u) == 0u;
}

// Writes a line of assembly for each form of a vector instruction to PATH, without those that BAD says, by their numbers. Returns how
// many there are.
static uint32_t eq_write_wide_forms(const char* path, const uint8_t* bad)
{
    // The scalar instructions that come with them. @ stands for the width, M for an operand in memory.
    static const char* const bits[] = {
        "popcnt", "lzcnt", "tzcnt", "blsi", "blsmsk", "blsr", // from S to D
        "andn", "mulx", "pdep", "pext",                       // from S and T to D
        "bextr", "bzhi", "sarx", "shlx", "shrx",              // T says how, from S to D
        "rorx",                                               // or a number does
    };
    static const char* const masks[3] = { "", " {%k1}", " {%k1} {z}" };
    static const uint8_t numbers[6] = { 0u, 1u, 0x1Bu, 0x4Eu, 0x93u, 0xE8u };
    FILE* const out = fopen(path, "w");
    uint32_t line = 0u;
    if (out != NULL)
    {
        fprintf(out, ".type forms,@function; .globl forms; forms:\n");
    }
    for (uint32_t n = 0u; n < sizeof(eq_wide_names) / sizeof(eq_wide_names[0]) + 48u + 128u && out != NULL; n += 1u)
    {
        // After the names in the table come the comparisons.
        const uint32_t extra = n - (uint32_t)(sizeof(eq_wide_names) / sizeof(eq_wide_names[0]));
        char name[24];
        EqWideName w;
        uint8_t test;
        if (extra < 48u)
        {
            snprintf(name, sizeof(name), "vpcmp%s%s%c", eq_wide_tests[1u + extra / 8u], (extra & 4u) != 0u ? "u" : "", "bwdq"[extra & 3u]);
        }
        else if (extra < 48u + 128u)
        {
            snprintf(name, sizeof(name), "vcmp%s%c%c", eq_float_tests[(extra - 48u) / 4u], (extra & 2u) != 0u ? 'p' : 's', (extra & 1u) != 0u ? 'd' : 's');
        }
        else
        {
            snprintf(name, sizeof(name), "%s", eq_wide_names[n].text);
        }
        const bool known = eq_find_wide(name, &w, &test);
        const bool by = w.kind == EQ_V_SHIFT || (w.kind == EQ_V_SHIFT_PAIR && w.from != 0u) || w.kind == EQ_V_SHIFT_BYTES || w.kind == EQ_V_LOGIC3 || w.kind == EQ_V_PART || w.kind == EQ_V_JOIN || w.kind == EQ_V_PICK || w.kind == EQ_V_SHUFFLE_BY || w.kind == EQ_V_ALIGN || w.kind == EQ_V_BLEND_BY || w.kind == EQ_V_LANE_OUT || w.kind == EQ_V_LANE_IN || w.kind == EQ_V_BLOCKS || w.kind == EQ_V_AFFINE;
        const char group = name[0] == 'k' ? 'k' : w.kind == EQ_V_GATHER ? 'g' : by ? 'i' : 'v';
        for (uint32_t shape = 0u; shape < sizeof(eq_wide_shapes) / sizeof(eq_wide_shapes[0]) && known; shape += 1u)
        {
            const char* const text = eq_wide_shapes[shape];
            const uint32_t immediates = strchr(text, '#') != NULL ? (w.kind == EQ_V_LOGIC3 && strncmp(text, "i$#, %@mm2", 10u) == 0 ? 256u : 6u) : 1u;
            const uint32_t lengths = text[0] == 'k' ? 1u : 3u;
            for (uint32_t k = 0u; k < immediates * lengths * 3u && text[0] == group; k += 1u)
            {
                const uint32_t length = k / 3u % lengths;
                const uint32_t number = immediates == 256u ? k / 3u / lengths : numbers[k / 3u / lengths % 6u];
                if (eq_is_wanted_form(bad, line))
                {
                    fprintf(out, "%s ", name);
                    for (const char* c = text + 1; *c != '\0'; c += 1)
                    {
                        if (*c == '@')
                        {
                            fputc("xyz"[length], out);
                        }
                        else if (*c == '#')
                        {
                            fprintf(out, "%u", number);
                        }
                        else if (*c == 'M')
                        {
                            fputs("16(%rax,%rcx,2)", out);
                        }
                        else if (*c == 'N')
                        {
                            fprintf(out, "%u", (128u << length) / (w.lane != 0u ? w.lane : 64u));
                        }
                        else
                        {
                            fputc(*c, out);
                        }
                    }
                    fprintf(out, "%s\n", masks[k % 3u]);
                }
                line += 1u;
            }
        }
    }
    for (uint32_t i = 0u; i < 4u * sizeof(bits) / sizeof(bits[0]) && out != NULL; i += 1u)
    {
        const uint32_t which = i / 4u;
        const bool wide = (i & 1u) != 0u;
        const char* const s = (i & 2u) != 0u ? "16(%rax,%rcx,2)" : wide ? "%rsi" : "%esi";
        const char* const t = wide ? "%rdi" : "%edi";
        const char* const d = wide ? "%rbx" : "%ebx";
        for (uint32_t k = 0u; k < (which == 15u ? 3u : 1u); k += 1u)
        {
            static const char* const numbers[3] = { "$0", "$13", "$97" };
            const char* const first = which < 10u ? s : which == 15u ? numbers[k] : t;
            const char* const second = which < 6u ? "" : which < 10u ? t : s;
            if (eq_is_wanted_form(bad, line))
            {
                fprintf(out, "%s%c %s, %s%s%s\n", bits[which], wide ? 'q' : 'l', first, second, second[0] != '\0' ? ", " : "", d);
            }
            line += 1u;
        }
    }
    static const char* const extra_forms[] = {
        "packuswb %xmm1, %xmm0", "packuswb 16(%rax,%rcx,2), %xmm0",
        "packssdw %xmm1, %xmm0", "packssdw 16(%rax,%rcx,2), %xmm0",
        "packsswb %xmm1, %xmm0", "packsswb 16(%rax,%rcx,2), %xmm0",
        "packusdw %xmm1, %xmm0", "packusdw 16(%rax,%rcx,2), %xmm0",
        "pshufb %xmm1, %xmm0", "pshufb 16(%rax,%rcx,2), %xmm0",
        "pmulhw %xmm1, %xmm0", "pmulhw 16(%rax,%rcx,2), %xmm0",
        "pmulhuw %xmm1, %xmm0", "pmulhuw 16(%rax,%rcx,2), %xmm0",
        "cvttps2dq %xmm1, %xmm0", "cvttps2dq 16(%rax,%rcx,2), %xmm0",
        "vucomiss %xmm1, %xmm0", "vucomiss 16(%rax,%rcx,2), %xmm0",
        "vucomisd %xmm1, %xmm0", "vucomisd 16(%rax,%rcx,2), %xmm0",
        "vcvtsi2ssl %esi, %xmm1, %xmm0", "vcvtsi2ssl 16(%rax,%rcx,2), %xmm1, %xmm0",
        "vcvtsi2sdl %esi, %xmm1, %xmm0", "vcvtsi2sdl 16(%rax,%rcx,2), %xmm1, %xmm0",
        "vcvtsi2ssq %rsi, %xmm1, %xmm0", "vcvtsi2ssq 16(%rax,%rcx,2), %xmm1, %xmm0",
        "vcvtsi2sdq %rsi, %xmm1, %xmm0", "vcvtsi2sdq 16(%rax,%rcx,2), %xmm1, %xmm0",
        "vcvttss2si %xmm1, %ebx", "vcvttss2si %xmm1, %rbx",
        "vcvttsd2si %xmm1, %ebx", "vcvttsd2si %xmm1, %rbx",
        "vcvttss2usi %xmm1, %ebx", "vcvttss2usi %xmm1, %rbx",
        "vcvttsd2usi %xmm1, %ebx", "vcvttsd2usi %xmm1, %rbx",
        "vcvtss2si %xmm1, %ebx", "vcvtss2si %xmm1, %rbx",
        "vcvtsd2si %xmm1, %ebx", "vcvtsd2si %xmm1, %rbx",
        "vcvtss2sd %xmm2, %xmm1, %xmm0", "vcvtsd2ss %xmm2, %xmm1, %xmm0",
        "vsqrtss %xmm2, %xmm1, %xmm0", "vsqrtsd %xmm2, %xmm1, %xmm0",
    };
    for (uint32_t i = 0u; i < sizeof(extra_forms) / sizeof(extra_forms[0]) && out != NULL; i += 1u)
    {
        if (eq_is_wanted_form(bad, line))
        {
            fprintf(out, "%s\n", extra_forms[i]);
        }
        line += 1u;
    }
    if (out != NULL)
    {
        fprintf(out, ".size forms, . - forms\n");
        fclose(out);
    }
    return line;
}

// Tests the forms of vector instructions that the assembler takes, all or one in BUSTER_EQ_FORMS, if the processor has them. Counts those that can't be
// tested, among all. Returns how many were tested.
static uint32_t eq_test_wide_forms(const EqOptions* opt, EqCpuTest* t)
{
    char source[PATH_MAX];
    char object[PATH_MAX];
    char messages[PATH_MAX];
    eq_unit_path(opt, 0u, "wide.s", source);
    eq_unit_path(opt, 0u, "wide.o", object);
    eq_unit_path(opt, 0u, "messages", messages);
    char* argv[] = { (char*)opt->clang, "-march=x86-64-v4", "-mavx512vbmi", "-mavx512vbmi2", "-mavx512vpopcntdq", "-mavx512bitalg", "-mgfni", "-maes", "-mvaes", "-mpclmul", "-mvpclmulqdq", "-ferror-limit=0", "-fno-caret-diagnostics", "-c", source, "-o", object, NULL };
    const uint32_t lines = eq_write_wide_forms(source, NULL); // the messages say which line isn't an instruction
    uint8_t* const bad = (uint8_t*)calloc((size_t)lines / 8u + 1u, 1u);
    (void)eq_run_tool(argv, NULL, messages);
    char* const text = eq_read_text(messages);
    for (const char* at = text; at != NULL && *at != '\0' && bad != NULL;)
    {
        // FILE:LINE:COLUMN: error: ...
        const size_t length = strcspn(at, "\n");
        const char* const error = (const char*)memmem(at, length, ": error: ", 9u);
        const char* colon = error;
        for (uint32_t back = 0u; back < 2u && error != NULL; colon -= 1)
        {
            back += colon != error && *colon == ':' ? 1u : 0u;
        }
        const uint32_t line = error != NULL ? (uint32_t)strtoul(colon + 2, NULL, 10) : 0u;
        if (line > 1u && line - 2u < lines)
        {
            bad[(line - 2u) / 8u] |= (uint8_t)(1u << ((line - 2u) % 8u)); // the first line isn't an instruction
        }
        at += length + (at[length] != '\0' ? 1u : 0u);
    }
    free(text);
    (void)eq_write_wide_forms(source, bad);
    free(bad);
    const uint32_t before = t->tested;
    if (!eq_run_tool(argv, NULL, messages))
    {
        printf("wf_equiv: the forms of vector instructions don't assemble\n");
        t->failed += 1u;
    }
    else
    {
        static char paths[1][PATH_MAX];
        EqObject ob;
        snprintf(paths[0], PATH_MAX, "%s", object);
        eq_list_objects(paths, 1u, opt->objdump);
        eq_open_object(&ob, object);
        if (ob.o.error[0] == '\0')
        {
            t->every = opt->every_form ? 1u : BUSTER_EQ_FORMS;
            eq_cpu_count_gaps(t, &ob);
            eq_cpu_test_object(t, &ob);
            if (t->tested - before <= t->written / t->every / 2u)
            {
                printf("wf_equiv: only %u of %u forms of vector instructions are tested\n", t->tested - before, t->written);
                t->failed += 1u;
            }
            t->every = 0u;
        }
        else
        {
            printf("wf_equiv: %s\n", ob.o.error);
            t->failed += 1u;
        }
        eq_close_object(&ob);
    }
    return t->tested - before;
}

// The instructions of the pairs' two objects, and of those that UNITS give, on this processor.
static bool eq_test_processor(const EqOptions* opt, const EqLoaded* pairs, const EqUnit* units, uint32_t unit_count)
{
    static EqCpuTest t;
    static EqRun run;
    char name[64];
    eq_open_run(&run);
    run.explain = opt->all;
    eq_open_cpu_test(&t, &run, opt->jobs);
    eq_cpu_test_object(&t, &pairs->clang);
    eq_cpu_test_object(&t, &pairs->ours);
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        EqUnitState s = { 0 };
        eq_compile(opt, u + 1u, &units[u], &s);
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
    const bool has = __builtin_cpu_supports("avx512vbmi2") && __builtin_cpu_supports("avx512bitalg") && __builtin_cpu_supports("vaes") && __builtin_cpu_supports("gfni");
    const uint32_t others = t.tested;
    const uint32_t skipped = t.skipped;
    const uint32_t wide = has ? eq_test_wide_forms(opt, &t) : 0u;
    eq_cpu_name(name);
    printf("  processor  %u forms of instructions, %u that aren't tested, on %s\n", others, skipped, name);
    if (has)
    {
        printf("  vectors    %u of %u forms of vector instructions. Never tested are", wide, t.written);
        for (uint32_t i = 0u; i < EQ_GAPS; i += 1u)
        {
            printf("%s %u %s", i == 0u ? "" : i + 1u < EQ_GAPS ? "," : " and", t.gaps[i], eq_wide_gaps[i].what);
        }
        printf("\n");
    }
    else
    {
        printf("  vectors    this processor doesn't have the instructions\n");
    }
    return t.failed == 0u && t.tested > 100u;
}

// ---------------------------------------------------------------------------
// The report and the list of known differences
// ---------------------------------------------------------------------------

static const char eq_report_list[] = "# a comment\n"
                                     "g/u\tcc\ta_*2\tdiffers\ttwo functions\n"
                                     "g/u\tboth\tb\torder\tone\n"
                                     "g\tcc\t-\tat least\t1\n"
                                     "g\tcc\t-\tat least to 3 turns\t2\n";

// Lists with every verdict, and some that lack a function.
#define BUSTER_EQ_PROOF(name) "g/u\tcc\t" name "\tproved\t\n"
#define BUSTER_EQ_PROOF_TURNS(name) "g/u\tcc\t" name "\tproved to 3 turns\t\n"
#define BUSTER_EQ_VERDICTS_OF_FOUR "g/u\tcc\ta_1\tdiffers\tone\n" BUSTER_EQ_PROOF("a_2") BUSTER_EQ_PROOF("c") BUSTER_EQ_PROOF_TURNS("d")
static const char eq_report_every[] = BUSTER_EQ_VERDICTS_OF_FOUR BUSTER_EQ_PROOF("b");
static const char eq_report_four[] = BUSTER_EQ_VERDICTS_OF_FOUR;
static const char eq_report_twice[] = BUSTER_EQ_VERDICTS_OF_FOUR BUSTER_EQ_PROOF("b") BUSTER_EQ_PROOF("b");
static const char eq_report_proofs[] = BUSTER_EQ_PROOF("a_1") BUSTER_EQ_PROOF("a_2") BUSTER_EQ_PROOF("b") BUSTER_EQ_PROOF("c");
static const char eq_report_turns[] = BUSTER_EQ_PROOF_TURNS("a_1") BUSTER_EQ_PROOF_TURNS("a_2") BUSTER_EQ_PROOF_TURNS("b") BUSTER_EQ_PROOF_TURNS("c");

// Results of five functions, EQ_VERDICTS for one that ours leaves out, and whether they are as LIST expects.
typedef struct EqReportCase EqReportCase;
struct EqReportCase
{
    const char* what;
    const char* list;
    uint8_t verdicts[5];
    bool expected;
};

static const EqReportCase eq_report_cases[] = {
    { "just what the list has", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_PROVED_TURNS }, true },
    { "a function that ours leaves out", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_VERDICTS, EQ_PROVED_TURNS }, true },
    { "a function more that differs", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_DIFFERS }, false },
    { "one fewer of a name with *", eq_report_list, { EQ_DIFFERS, EQ_PROVED, EQ_ORDER, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "another class than the line's", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_DIFFERS, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a line that doesn't happen", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a weaker proof", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED_TURNS, EQ_PROVED_TURNS }, false },
    { "a lost proof to 3 turns", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_UNDECIDED }, false },
    { "an input that can't be read", eq_report_list, { EQ_DIFFERS, EQ_DIFFERS, EQ_ORDER, EQ_PROVED, EQ_UNREADABLE }, false },
    { "every verdict as it is listed", eq_report_every, { EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, true },
    { "a weaker proof than its line", eq_report_every, { EQ_DIFFERS, EQ_PROVED, EQ_PROVED_TURNS, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a better proof than its line", eq_report_every, { EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED }, false },
    { "a proof less, and one instead of a difference", eq_report_every, { EQ_PROVED, EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "no verdict where a proof is listed", eq_report_every, { EQ_DIFFERS, EQ_PROVED, EQ_UNDECIDED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a function that isn't listed", eq_report_four, { EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "a function that is listed twice", eq_report_twice, { EQ_DIFFERS, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED_TURNS }, false },
    { "proofs alone, as they are listed", eq_report_proofs, { EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_VERDICTS }, true },
    { "proofs to 3 turns alone, as they are listed", eq_report_turns, { EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_VERDICTS }, true },
    { "an undecided function that isn't listed beside proofs", eq_report_proofs, { EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_PROVED, EQ_UNDECIDED }, false },
    { "one that isn't listed beside proofs to 3 turns", eq_report_turns, { EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_PROVED_TURNS, EQ_UNDECIDED }, false },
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

// Another build's compiler that is a script, behind a line that names clang as $CC, or null for none, and this build's, or null for clang itself. The object
// is the last argument. EXPECTED is whether the run may pass with the list.
typedef struct EqOtherCase EqOtherCase;
struct EqOtherCase
{
    const char* what;
    const char* ours;
    const char* other;
    const char* list;
    bool expected;
};

#define BUSTER_EQ_OTHER_MAKES "\"$CC\" \"$@\" || exit 1\nfor o; do :; done\n"
#define BUSTER_EQ_OTHER_REFUSES "echo 'x.c:1: error: a planted refusal' >&2\nexit 1\n"
#define BUSTER_EQ_OTHER_FAILS "echo 'out of memory' >&2\nexit 1\n" // which is no refusal
#define BUSTER_EQ_OTHER_CRASHES "echo 'x.c:1: error: a planted refusal' >&2\nkill -SEGV $$\n"
#define BUSTER_EQ_OTHER_LISTED "g/u\tcc\t-\trefused\tplanted\n"
static const EqOtherCase eq_other_cases[] = {
    { "with the same object", NULL, BUSTER_EQ_OTHER_MAKES, "# none\n", true },
    { "with a changed byte", NULL, BUSTER_EQ_OTHER_MAKES "printf x | dd of=\"$o\" bs=1 seek=8 conv=notrunc 2>/dev/null\n", "# none\n", false },
    { "with a byte more", NULL, BUSTER_EQ_OTHER_MAKES "printf x >> \"$o\"\n", "# none\n", false },
    { "with a byte less", NULL, BUSTER_EQ_OTHER_MAKES "truncate -s -1 \"$o\"\n", "# none\n", false },
    { "that refuses the unit", NULL, BUSTER_EQ_OTHER_REFUSES, "# none\n", false },
    { "that leaves no object", NULL, "exit 0\n", "# none\n", false },
    { "that crashes", NULL, BUSTER_EQ_OTHER_CRASHES, "# none\n", false },
    { "that takes what this one refuses", BUSTER_EQ_OTHER_REFUSES, BUSTER_EQ_OTHER_MAKES, BUSTER_EQ_OTHER_LISTED, false },
    { "that refuses it, too, as is known", BUSTER_EQ_OTHER_REFUSES, BUSTER_EQ_OTHER_REFUSES, BUSTER_EQ_OTHER_LISTED, true },
    { "that refuses it, too, which isn't known", BUSTER_EQ_OTHER_REFUSES, BUSTER_EQ_OTHER_REFUSES, "# none\n", false },
    { "that refuses it with another message", BUSTER_EQ_OTHER_REFUSES, "echo 'x.c:1: error: another' >&2\nexit 1\n", BUSTER_EQ_OTHER_LISTED, false },
    { "that crashes as this one does", BUSTER_EQ_OTHER_CRASHES, BUSTER_EQ_OTHER_CRASHES, BUSTER_EQ_OTHER_LISTED, false },
    { "that fails without an error", NULL, BUSTER_EQ_OTHER_FAILS, "# none\n", false },
    { "that fails without an error, as this one does", BUSTER_EQ_OTHER_FAILS, BUSTER_EQ_OTHER_FAILS, BUSTER_EQ_OTHER_LISTED, false },
    { "that isn't there, while this one fails without an error", BUSTER_EQ_OTHER_FAILS, NULL, BUSTER_EQ_OTHER_LISTED, false },
    { "that isn't there, while this one crashes", BUSTER_EQ_OTHER_CRASHES, NULL, BUSTER_EQ_OTHER_LISTED, false },
    { "that isn't there, while this one refuses it, as is known", BUSTER_EQ_OTHER_REFUSES, NULL, BUSTER_EQ_OTHER_LISTED, true },
    { "that leaves no object, as this one", "exit 0\n", "exit 0\n", BUSTER_EQ_OTHER_LISTED, false },
};

static bool eq_write_script(const char* path, const char* clang, const char* body)
{
    char text[2048];
    snprintf(text, sizeof(text), "#!/bin/sh\nCC='%s'\n%s", clang, body);
    return eq_write_file(path, text) && chmod(path, 0700) == 0;
}

// Whether a run with another build's compiler passes where it may, and only there. Counts the faults and those that fail the run.
static bool eq_test_others(const EqOptions* opt, const EqUnit* unit, uint32_t* planted, uint32_t* caught)
{
    char list[PATH_MAX];
    char script[2][PATH_MAX];
    bool ok = true;
    snprintf(list, sizeof(list), "%s/known", opt->dir);
    snprintf(script[0], sizeof(script[0]), "%s/ours", opt->dir);
    snprintf(script[1], sizeof(script[1]), "%s/other", opt->dir);
    for (uint32_t i = 0u; i < sizeof(eq_other_cases) / sizeof(eq_other_cases[0]); i += 1u)
    {
        const EqOtherCase* const c = &eq_other_cases[i];
        EqOptions o = { .clang = opt->clang, .ours = { c->ours != NULL ? script[0] : opt->clang, NULL }, .others = { c->other != NULL ? script[1] : NULL, NULL }, .objdump = opt->objdump, .jobs = 1u, .known = list };
        snprintf(o.dir, sizeof(o.dir), "%s", opt->dir);
        const bool written = eq_write_file(list, c->list) && (c->ours == NULL || eq_write_script(script[0], opt->clang, c->ours)) && (c->other == NULL || eq_write_script(script[1], opt->clang, c->other));
        const bool right = written && eq_is_fine(&o, unit, NULL, 0u) == c->expected;
        ok = ok && right;
        *planted += c->expected ? 0u : 1u;
        *caught += right && !c->expected ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: a run %s with another build %s\n", c->expected ? "fails" : "passes", c->what);
        }
    }
    return ok;
}

// Whether only what a process got to the end of counts, of the pairs and of the processor's test. Each case but the first two is a fault.
static bool eq_test_counting(uint32_t* planted, uint32_t* caught)
{
    static const EqPair pair = { .name = "counted" };
    static const EqPairFound pairs[4] = { { .fine = true, .done = true }, { .refused = true, .fine = true, .done = true }, { .fine = true, .refused = true }, { .done = true } };
    static const uint8_t forms[6] = { BUSTER_EQ_CPU_TESTED, BUSTER_EQ_CPU_SKIPPED, 0u, BUSTER_EQ_CPU_WRONG, BUSTER_EQ_CPU_TESTED | BUSTER_EQ_CPU_WRONG, BUSTER_EQ_CPU_SKIPPED | BUSTER_EQ_CPU_UNLISTED };
    bool ok = true;
    for (uint32_t i = 0u; i < 10u; i += 1u)
    {
        const bool fault = i < 4u ? i > 1u : i > 5u;
        EqPairCounts counts = { 0 };
        const bool passes = i < 4u ? eq_count_pairs(&pairs[i], &pair, 1u, &counts, true) == 1u : !eq_cpu_is_wrong(forms[i - 4u]);
        const bool right = passes == !fault && (i != 2u || counts.refused == 0u);
        ok = ok && right;
        *planted += fault ? 1u : 0u;
        *caught += fault && right ? 1u : 0u;
        if (!right)
        {
            printf("wf_equiv: the result %u of a pair or a form is counted wrongly\n", i);
        }
    }
    return ok;
}

// Whether each fault fails the run: one in the results, a file of a unit that can't be read, or another build's compiler that does something else.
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
    bool ok = eq_write_file(unit.source, text);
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
        const bool right = eq_write_file(list, eq_report_cases[i].list) && eq_is_fine(&o, &unit, results, 5u) == eq_report_cases[i].expected;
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
    ok = eq_test_others(opt, &unit, &planted, &caught) && ok;
    ok = eq_test_counting(&planted, &caught) && ok;
    printf("  reports    %u of %u planted faults fail the run\n", caught, planted);
    return ok;
}

// ---------------------------------------------------------------------------
// The vector layer and its list
// ---------------------------------------------------------------------------

// A header with a small layer: two names for one function, an immediate, a result that isn't defined, and the two moves that every function for
// an operation on vectors needs.
#define BUSTER_EQ_LAYER_MACRO "#define BUSTER_HOST_ISA_V3 1\n"
#define BUSTER_EQ_LAYER_AND "BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kand(__mmask16 a, __mmask16 b)\n{\n    return (__mmask16)(a & b);\n}\n"
#define BUSTER_EQ_LAYER_OR "BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kor(__mmask16 a, __mmask16 b)\n{\n    return (__mmask16)(a | b);\n}\n"
#define BUSTER_EQ_LAYER_HALF(which) \
    "BUSTER_ISA_INLINE __m256i buster_isa_mm512_extracti64x4_epi64(__m512i a, int imm)\n{\n    __m256i r;\n    __builtin_memcpy(&r, (const char*)&a + 32 * (" which "), 32);\n    return r;\n}\n"
#define BUSTER_EQ_LAYER_ANY "BUSTER_ISA_INLINE __m512i buster_isa_mm512_undefined_epi32(void)\n{\n    __m512i r;\n    __builtin_memset(&r, 0, 64);\n    return r;\n}\n"
#define BUSTER_EQ_LAYER_MOVES \
    "BUSTER_ISA_INLINE __m512i buster_isa_mm512_loadu_si512(const void* p)\n{\n    __m512i r;\n    __builtin_memcpy(&r, p, 64);\n    return r;\n}\n" \
    "BUSTER_ISA_INLINE void buster_isa_mm512_storeu_si512(void* p, __m512i a)\n{\n    __builtin_memcpy(p, &a, 64);\n}\n"
#define BUSTER_EQ_LAYER_NAME(name, function) "#undef " name "\n#define " name " " function "\n"
#define BUSTER_EQ_LAYER_KAND BUSTER_EQ_LAYER_NAME("_mm512_kand", "buster_isa_mm512_kand")
#define BUSTER_EQ_LAYER_NAMES \
    BUSTER_EQ_LAYER_KAND BUSTER_EQ_LAYER_NAME("_kand_mask16", "buster_isa_mm512_kand") BUSTER_EQ_LAYER_NAME("_mm512_undefined_epi32", "buster_isa_mm512_undefined_epi32") \
    BUSTER_EQ_LAYER_NAME("_mm512_extracti64x4_epi64", "buster_isa_mm512_extracti64x4_epi64") BUSTER_EQ_LAYER_NAME("_mm512_loadu_si512", "buster_isa_mm512_loadu_si512") \
    BUSTER_EQ_LAYER_NAME("_mm512_storeu_si512", "buster_isa_mm512_storeu_si512")
#define BUSTER_EQ_LAYER_REST BUSTER_EQ_LAYER_AND BUSTER_EQ_LAYER_ANY BUSTER_EQ_LAYER_MOVES
#define BUSTER_EQ_LAYER_FUNCTIONS BUSTER_EQ_LAYER_REST BUSTER_EQ_LAYER_HALF("imm & 1")
#define BUSTER_EQ_LAYER_ALL BUSTER_EQ_LAYER_MACRO BUSTER_EQ_LAYER_FUNCTIONS BUSTER_EQ_LAYER_NAMES

// Its list.
#define BUSTER_EQ_LIST_MOVES "_mm512_loadu_si512\tevery input\t-\n_mm512_storeu_si512\tevery input\t-\n"
#define BUSTER_EQ_LIST_KAND "_mm512_kand\tevery input\t-\n"
#define BUSTER_EQ_LIST_MASK "_kand_mask16\tevery input\t-\n"
#define BUSTER_EQ_LIST_OPEN "_mm512_undefined_epi32\tno defined result\t-\n"
#define BUSTER_EQ_LIST_HALF(values) "_mm512_extracti64x4_epi64\tevery input\t" values "\n"
#define BUSTER_EQ_LIST_REST BUSTER_EQ_LIST_MOVES BUSTER_EQ_LIST_KAND BUSTER_EQ_LIST_MASK BUSTER_EQ_LIST_OPEN
#define BUSTER_EQ_LIST_ALL BUSTER_EQ_LIST_REST BUSTER_EQ_LIST_HALF("0-1")

typedef struct EqLayerCase EqLayerCase;
struct EqLayerCase
{
    const char* what;
    const char* header;
    const char* list;
    int result;       // the program's
    const char* says; // a part of its output
};

static const EqLayerCase eq_layer_cases[] = {
    { "no layer, but a complete list", "", BUSTER_EQ_LIST_ALL, 1, "has none, but its operations are in" },
    { "a layer and its list", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_ALL, 0, "6 operations, 5 proved for every input, 0 for chosen masks, 1 without a defined result, as the list has them" },
    { "the macro without operations", BUSTER_EQ_LAYER_MACRO, BUSTER_EQ_LIST_ALL, 2, "none of its operations" },
    { "operations without the macro", BUSTER_EQ_LAYER_FUNCTIONS BUSTER_EQ_LAYER_NAMES, BUSTER_EQ_LIST_ALL, 2, "not its macro" },
    { "a name whose function is missing", BUSTER_EQ_LAYER_ALL BUSTER_EQ_LAYER_NAME("_mm512_kor", "buster_isa_mm512_kor"), BUSTER_EQ_LIST_ALL, 2, "_mm512_kor isn't understood" },
    { "a name for something else", BUSTER_EQ_LAYER_ALL BUSTER_EQ_LAYER_NAME("_mm512_kor", "kor"), BUSTER_EQ_LIST_ALL, 2, "_mm512_kor isn't understood" },
    { "a function that has the name itself",
      BUSTER_EQ_LAYER_ALL "#undef _mm512_kor\nBUSTER_ISA_INLINE __mmask16 _mm512_kor(__mmask16 a, __mmask16 b)\n{\n    return a;\n}\n", BUSTER_EQ_LIST_ALL, 2, "no operation of that name" },
    { "parameters that can't be read",
      BUSTER_EQ_LAYER_ALL "BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kor(int a, long b, int c, long d, int e, long f, int g, long h, int i)\n{\n    return 0;\n}\n" BUSTER_EQ_LAYER_NAME("_mm512_kor", "buster_isa_mm512_kor"),
      BUSTER_EQ_LIST_ALL, 2, "_mm512_kor isn't understood" },
    { "an immediate that the tool doesn't know",
      BUSTER_EQ_LAYER_ALL "BUSTER_ISA_INLINE __m512i buster_isa_mm512_permutex_epi64(__m512i a, int imm)\n{\n    return a;\n}\n" BUSTER_EQ_LAYER_NAME("_mm512_permutex_epi64", "buster_isa_mm512_permutex_epi64"),
      BUSTER_EQ_LIST_ALL, 1, "must be a constant integer" },
    { "a name that the header lacks", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_ALL "_mm512_kor\tevery input\t-\n", 1, "doesn't have it" },
    { "a name that the list lacks", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_MOVES BUSTER_EQ_LIST_KAND BUSTER_EQ_LIST_OPEN BUSTER_EQ_LIST_HALF("0-1"), 1, "needs the line: _kand_mask16\tevery input\t-" },
    { "another name instead of one", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_MOVES BUSTER_EQ_LIST_KAND "_kor_mask16\tevery input\t-\n" BUSTER_EQ_LIST_OPEN BUSTER_EQ_LIST_HALF("0-1"), 1, "_kor_mask16 is in" },
    { "a name twice in the header", BUSTER_EQ_LAYER_ALL BUSTER_EQ_LAYER_KAND, BUSTER_EQ_LIST_ALL, 2, "_mm512_kand twice" },
    { "a name twice in the list", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_ALL BUSTER_EQ_LIST_OPEN, 2, "_mm512_undefined_epi32 twice" },
    { "a weaker class than the list's", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_MOVES BUSTER_EQ_LIST_KAND BUSTER_EQ_LIST_MASK "_mm512_undefined_epi32\tevery input\t-\n" BUSTER_EQ_LIST_HALF("0-1"), 1, "_mm512_undefined_epi32 has `no defined result`" },
    { "a better class than the list's", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_MOVES "_mm512_kand\tchosen masks\t-\n" BUSTER_EQ_LIST_MASK BUSTER_EQ_LIST_OPEN BUSTER_EQ_LIST_HALF("0-1"), 1, "`chosen masks` and -" },
    { "a class that is none", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_ALL "_mm512_kor\tmost inputs\t-\n", 2, "not NAME" },
    { "an immediate more than the list's", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_REST BUSTER_EQ_LIST_HALF("0"), 1, "the immediates 0,1, and" },
    { "an immediate fewer than the list's", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_REST BUSTER_EQ_LIST_HALF("0-2"), 1, "`every input` and 0-2" },
    { "an immediate twice in the list", BUSTER_EQ_LAYER_ALL, BUSTER_EQ_LIST_REST BUSTER_EQ_LIST_HALF("0,1,1"), 2, "each once" },
    { "a wrong function", BUSTER_EQ_LAYER_MACRO BUSTER_EQ_LAYER_REST BUSTER_EQ_LAYER_HALF("~imm & 1") BUSTER_EQ_LAYER_NAMES, BUSTER_EQ_LIST_ALL, 1, "not all of it is proved" },
    { "a second name for a wrong function", BUSTER_EQ_LAYER_ALL BUSTER_EQ_LAYER_OR BUSTER_EQ_LAYER_NAME("_kor_mask16", "buster_isa_mm512_kand"), BUSTER_EQ_LIST_ALL "_kor_mask16\tevery input\t-\n", 1, "_kor_mask16: not all of it is proved" },
};

// Runs a case in a process of its own, whose files and output are in DIR.
static pid_t eq_start_layer(const EqOptions* opt, const EqLayerCase* c, const char* dir)
{
    (void)fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0)
    {
        char list[PATH_MAX];
        char out[PATH_MAX];
        EqUnit u = { .name = "layer" };
        EqOptions o = { .clang = opt->clang, .ours = { opt->clang, NULL }, .objdump = opt->objdump, .second = u.source, .known = list, .jobs = 1u, .prove = true, .turns = BUSTER_EQ_LAYER_TURNS };
        snprintf(list, sizeof(list), "%s/list", dir);
        snprintf(out, sizeof(out), "%s/out", dir);
        snprintf(o.dir, sizeof(o.dir), "%s", dir);
        snprintf(u.source, sizeof(u.source), "%s/host_isa.h", dir);
        eq_compilers[0] = "second";
        bool ok = mkdir(dir, 0700) == 0 && eq_write_file(list, c->list) && freopen(out, "w", stdout) != NULL && dup2(STDOUT_FILENO, STDERR_FILENO) >= 0;
        FILE* const header = ok ? fopen(u.source, "w") : NULL;
        ok = header != NULL && fprintf(header, "#pragma once\n#include <immintrin.h>\n#ifndef __AVX512BW__\n#define BUSTER_ISA_INLINE static inline __attribute__((always_inline))\n%s#endif\n", c->header) > 0;
        ok = header != NULL && fclose(header) == 0 && ok;
        const int result = ok ? eq_run_layer(&o, &u) : 9;
        (void)fflush(stdout);
        _exit(result);
    }
    return pid;
}

// What the program says of small layers and lists.
static bool eq_test_layers(const EqOptions* opt)
{
    const uint32_t count = sizeof(eq_layer_cases) / sizeof(eq_layer_cases[0]);
    pid_t pids[sizeof(eq_layer_cases) / sizeof(eq_layer_cases[0])];
    uint32_t right = 0u;
    for (uint32_t i = 0u; i < count + opt->jobs; i += 1u)
    {
        char dir[64];
        const uint32_t done = i - opt->jobs; // so many run at once
        if (i >= opt->jobs && done < count)
        {
            const EqLayerCase* const c = &eq_layer_cases[done];
            int status = 0;
            char path[PATH_MAX];
            snprintf(dir, sizeof(dir), "%.40s/layer%u", opt->dir, done);
            snprintf(path, sizeof(path), "%s/out", dir);
            const bool ended = pids[done] > 0 && waitpid(pids[done], &status, 0) == pids[done] && WIFEXITED(status);
            char* const out = eq_read_text(path);
            const bool fine = ended && WEXITSTATUS(status) == c->result && out != NULL && strstr(out, c->says) != NULL;
            right += fine ? 1u : 0u;
            if (!fine)
            {
                printf("wf_equiv: the layer with %s ends with %d and not %d and \"%s\": %.600s\n", c->what, WIFEXITED(status) ? WEXITSTATUS(status) : -1, c->result, c->says, out != NULL ? out : "");
            }
            free(out);
            eq_remove_directory(dir);
        }
        if (i < count)
        {
            snprintf(dir, sizeof(dir), "%.40s/layer%u", opt->dir, i);
            pids[i] = eq_start_layer(opt, &eq_layer_cases[i], dir);
        }
    }
    printf("  layer      %u of %u small vector layers and lists are judged as they should be\n", right, count);
    return right == count;
}

// How many operations of LAYER eq_check_layer calls wrong. It runs in a process of its own, without its output.
static uint32_t eq_count_wrong(const EqLayer* layer)
{
    int status = 0;
    (void)fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0)
    {
        const bool quiet = freopen("/dev/null", "w", stdout) != NULL;
        _exit(quiet ? (int)eq_check_layer(layer, NULL) : 9);
    }
    return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? (uint32_t)WEXITSTATUS(status) : 9u;
}

// Whether each immediate and each kind of masks has to have a proof of its own.
static bool eq_test_proofs(void)
{
    static const char half[] = "_mm512_extracti64x4_epi64";
    static const char masked[] = "_mm512_mask_storeu_epi16";
    static const struct
    {
        const char* what;
        const char* operation;
        const char* proved[6]; // what is behind the operation's name in those of the proved functions
        uint32_t refused;      // how many of them say nothing new
        bool covered;
    } cases[] = {
        { "both immediates", half, { "_0", "_1" }, 0u, true },
        { "one immediate twice", half, { "_1", "_1" }, 1u, false },
        { "one immediate", half, { "_1" }, 0u, false },
        { "an immediate that there isn't", half, { "_0", "_2" }, 0u, false },
        { "an immediate of 256", half, { "_0", "_1", "_256" }, 1u, true },
        { "something behind an immediate", half, { "_0", "_1_low" }, 1u, false },
        { "no immediate", half, { "_0", "" }, 1u, false },
        { "all kinds of masks", masked, { "_low", "_low_and_all", "_high", "_high_and_all", "_repeated" }, 0u, true },
        { "one kind of masks twice", masked, { "_low", "_low", "_high", "_high_and_all", "_repeated" }, 1u, false },
        { "all kinds of masks but one, whose name starts another", masked, { "_low_and_all", "_high", "_high_and_all", "_repeated" }, 0u, false },
        { "a function for all masks, which isn't written", masked, { "" }, 1u, false },
        { "every input", "_mm512_kand", { "" }, 0u, true },
        { "every input twice", "_mm512_kand", { "", "" }, 1u, true },
        { "another operation, whose name starts with this one's", "_mm512_kand", { "n" }, 1u, false },
        { "no proof", "_mm512_kand", { NULL }, 0u, false },
    };
    const uint32_t count = sizeof(cases) / sizeof(cases[0]);
    uint32_t covered = 0u;
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        EqLayerLine line = { .class = cases[i].operation == masked ? EQ_LAYER_MASKS : EQ_LAYER_EVERY, .takes = cases[i].operation == half };
        EqLayer layer = { .lines = &line, .count = 1u };
        uint32_t refused = 0u;
        snprintf(line.name, sizeof(line.name), "%s", cases[i].operation);
        for (uint32_t k = 0u; k < 6u && cases[i].proved[k] != NULL; k += 1u)
        {
            char name[128];
            snprintf(name, sizeof(name), "layer%s%s", cases[i].operation, cases[i].proved[k]);
            refused += eq_note_proof(&layer, name) ? 0u : 1u;
        }
        const uint32_t wrong = eq_count_wrong(&layer);
        covered += wrong == 0u ? 1u : 0u;
        if (refused != cases[i].refused || wrong != (cases[i].covered ? 0u : 1u))
        {
            printf("wf_equiv: with proofs for %s, %u are refused, and %u operations are wrong\n", cases[i].what, refused, wrong);
            ok = false;
        }
    }
    printf("  proofs     %u sets of proofs of an operation, %u of which cover it\n", count, covered);
    return ok;
}

// The functions that are written for a layer, to the letter: with each immediate where it belongs, a cast's defined part, and the kinds of masks.
static bool eq_test_written_layer(const EqOptions* opt)
{
    static const char header[] = "\n"
                                 "#define BUSTER_HOST_ISA_V3 1\n"
                                 "BUSTER_ISA_INLINE __mmask16 buster_isa_mm512_kand(__mmask16 a, __mmask16 b)\n"
                                 "BUSTER_ISA_INLINE __m512i buster_isa_mm512_undefined_epi32(void)\n"
                                 "BUSTER_ISA_INLINE __m256i buster_isa_mm512_extracti64x4_epi64(__m512i a, int imm)\n"
                                 "BUSTER_ISA_INLINE __m512i buster_isa_mm512_castsi128_si512(__m128i a)\n"
                                 "BUSTER_ISA_INLINE void buster_isa_mm512_mask_storeu_epi16(void* p, __mmask32 k, __m512i a)\n"
                                 "#define _mm512_kand buster_isa_mm512_kand\n"
                                 "#define _kand_mask16 buster_isa_mm512_kand\n"
                                 "#define _mm512_undefined_epi32 buster_isa_mm512_undefined_epi32\n"
                                 "#define _mm512_extracti64x4_epi64 buster_isa_mm512_extracti64x4_epi64\n"
                                 "#define _mm512_i32gather_epi32(index, base, scale) x\n"
                                 "#define _mm512_castsi128_si512 buster_isa_mm512_castsi128_si512\n"
                                 "#define _mm512_mask_storeu_epi16 buster_isa_mm512_mask_storeu_epi16\n";
    static const char* const wanted[] = {
        "uint64_t layer_mm512_kand(__mmask16 a, __mmask16 b) { return (uint64_t)_mm512_kand(a, b); }\n",
        "uint64_t layer_kand_mask16(__mmask16 a, __mmask16 b) { return (uint64_t)_kand_mask16(a, b); }\n",
        "void layer_mm512_extracti64x4_epi64_0(unsigned char* o, const unsigned char* a) { _mm256_storeu_si256((__m256i*)o, _mm512_extracti64x4_epi64(_mm512_loadu_si512(a), 0)); }\n",
        "void layer_mm512_extracti64x4_epi64_1(unsigned char* o, const unsigned char* a) { _mm256_storeu_si256((__m256i*)o, _mm512_extracti64x4_epi64(_mm512_loadu_si512(a), 1)); }\n",
        "void layer_mm512_i32gather_epi32_1(unsigned char* o, const unsigned char* a, const void* b) { _mm512_storeu_si512(o, _mm512_i32gather_epi32(_mm512_loadu_si512(a), b, 1)); }\n",
        "void layer_mm512_i32gather_epi32_2(unsigned char* o, const unsigned char* a, const void* b) { _mm512_storeu_si512(o, _mm512_i32gather_epi32(_mm512_loadu_si512(a), b, 2)); }\n",
        "void layer_mm512_i32gather_epi32_4(unsigned char* o, const unsigned char* a, const void* b) { _mm512_storeu_si512(o, _mm512_i32gather_epi32(_mm512_loadu_si512(a), b, 4)); }\n",
        "void layer_mm512_i32gather_epi32_8(unsigned char* o, const unsigned char* a, const void* b) { _mm512_storeu_si512(o, _mm512_i32gather_epi32(_mm512_loadu_si512(a), b, 8)); }\n",
        "void layer_mm512_castsi128_si512(unsigned char* o, const unsigned char* a) { _mm_storeu_si128((__m128i*)o, _mm512_castsi512_si128(_mm512_castsi128_si512(_mm_loadu_si128((const __m128i*)a)))); }\n",
        "void layer_mm512_mask_storeu_epi16_low(void* a, __mmask16 b, const unsigned char* c) { _mm512_mask_storeu_epi16(a, (__mmask32)((__mmask32)b << 0 | (__mmask32)0 >> 16), _mm512_loadu_si512(c)); }\n",
        "void layer_mm512_mask_storeu_epi16_low_and_all(void* a, __mmask16 b, const unsigned char* c) { _mm512_mask_storeu_epi16(a, (__mmask32)((__mmask32)b << 0 | ~(__mmask32)0 << 16), _mm512_loadu_si512(c)); }\n",
        "void layer_mm512_mask_storeu_epi16_high(void* a, __mmask16 b, const unsigned char* c) { _mm512_mask_storeu_epi16(a, (__mmask32)((__mmask32)b << 16 | (__mmask32)0 >> 16), _mm512_loadu_si512(c)); }\n",
        "void layer_mm512_mask_storeu_epi16_high_and_all(void* a, __mmask16 b, const unsigned char* c) { _mm512_mask_storeu_epi16(a, (__mmask32)((__mmask32)b << 16 | ~(__mmask32)0 >> 16), _mm512_loadu_si512(c)); }\n",
        "void layer_mm512_mask_storeu_epi16_repeated(void* a, __mmask16 b, const unsigned char* c) { _mm512_mask_storeu_epi16(a, (__mmask32)(b * 0x00010001u), _mm512_loadu_si512(c)); }\n",
    };
    char path[PATH_MAX];
    char* text = NULL;
    size_t length = 0u;
    EqLayer layer;
    FILE* const out = open_memstream(&text, &length);
    snprintf(path, sizeof(path), "%s/small.h", opt->dir);
    bool ok = out != NULL && eq_write_file(path, header) && eq_write_layer(out, path, &layer) == EQ_LAYER_THERE;
    ok = out != NULL && fclose(out) == 0 && ok;
    const char* at = ok ? strstr(text, "\nuint64_t ") : NULL;
    at = at != NULL ? at + 1 : "";
    for (uint32_t i = 0u; i < sizeof(wanted) / sizeof(wanted[0]) && ok; i += 1u)
    {
        ok = strncmp(at, wanted[i], strlen(wanted[i])) == 0;
        if (!ok)
        {
            printf("wf_equiv: the layer's function is %.*s\nand not %s", (int)strcspn(at, "\n"), at, wanted[i]);
        }
        at += ok ? strlen(wanted[i]) : 0u;
    }
    ok = ok && *at == '\0';
    printf(ok ? "  written    the functions for 7 operations of a layer are as they should be\n" : "wf_equiv: the functions for a layer aren't as they should be\n");
    free(text);
    free(ok ? layer.lines : NULL);
    return ok;
}

// Whether eq_immediates has just the immediates that clang accepts: the last one of each operation and none after it. Of the gathers' it takes 1, 2, 4
// and 8 alone. The immediate of a ternary operation and of an affine one is cut to 8 bits in clang's header, so there 256 is 0 again.
static bool eq_test_immediates(const EqOptions* opt)
{
    static const char* const arguments[] = { "a, a, a", "a, a, a", "a, a", "a, a", "a, a", "a", "a", "a, b", "a", "a", "a", "a, p", "a, 1, a, p", "a, 1, b, p", "b, p", "c, c", "d, d" };
    const uint32_t count = sizeof(eq_immediates) / sizeof(eq_immediates[0]);
    char calls[4u * sizeof(eq_immediates) / sizeof(eq_immediates[0])][96];
    bool refused[4u * sizeof(eq_immediates) / sizeof(eq_immediates[0])];
    uint32_t call_count = 0u;
    uint32_t right = 0u;
    char source[PATH_MAX];
    char messages[PATH_MAX];
    char mark[PATH_MAX + 32];
    snprintf(source, sizeof(source), "%s/immediates.c", opt->dir);
    snprintf(messages, sizeof(messages), "%s/immediates.txt", opt->dir);
    FILE* const out = fopen(source, "w");
    bool ok = out != NULL && sizeof(arguments) / sizeof(arguments[0]) == count && fprintf(out, "#include <immintrin.h>\n") > 0;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        const EqImmediate* const of = &eq_immediates[i];
        const uint32_t values[4] = { of->powers ? 1u << (of->count - 1u) : of->count - 1u, of->powers ? 1u << of->count : of->count, 0u, 3u };
        const bool cut = (strstr(of->name, "_ternarylogic_") != NULL || strstr(of->name, "_gf2p8affine_") != NULL) && of->count == 256u;
        for (uint32_t v = 0u; v < (of->powers ? 4u : 2u) && ok; v += 1u)
        {
            snprintf(calls[call_count], sizeof(calls[0]), "%s(%s, %u)", of->name, arguments[i], values[v]);
            refused[call_count] = v != 0u && !cut;
            ok = fprintf(out, "void f%u(__m512i a, __m256i b, __m128i c, __m128d d, const void* p) { (void)%s; }\n", call_count, calls[call_count]) > 0;
            call_count += 1u;
        }
    }
    ok = out != NULL && fclose(out) == 0 && ok;
    char* argv[] = { (char*)opt->clang, "-std=c17", "-march=x86-64-v4", "-fsyntax-only", "-ferror-limit=0", source, NULL };
    ok = ok && !eq_run_tool(argv, NULL, messages);
    char* const text = ok ? eq_read_text(messages) : NULL;
    for (uint32_t i = 0u; i < call_count && text != NULL; i += 1u)
    {
        snprintf(mark, sizeof(mark), "%s:%u:", source, i + 2u);
        const char* const here = strstr(text, mark);
        const bool error = here != NULL && memmem(here, strcspn(here, "\n"), " error: ", 8u) != NULL;
        right += error == refused[i] ? 1u : 0u;
        if (error != refused[i])
        {
            printf("wf_equiv: clang %s %s, and eq_immediates says otherwise\n", error ? "refuses" : "accepts", calls[i]);
        }
    }
    printf("  immediates %u of %u that %u operations take or don't take are as clang has them\n", right, call_count, count);
    free(text);
    return ok && text != NULL && right == call_count;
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
    ok = eq_test_versions(opt) && ok;
    ok = eq_test_signals() && ok;
    ok = eq_test_order() && ok;
    ok = eq_test_reports(opt) && ok;
    ok = eq_test_proofs() && ok;
    ok = eq_test_written_layer(opt) && ok;
    ok = eq_test_immediates(opt) && ok;
    ok = eq_test_layers(opt) && ok;
    ok = eq_test_symbols(opt) && ok;
    ok = eq_test_processor(opt, &l, units, unit_count) && ok;
    printf("[SELF-TEST wf_equiv] %s\n", ok ? "PASS" : "FAIL");
    return ok;
}
