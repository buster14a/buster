// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values for wf_equiv (#6249), which includes this file: terms, and the bits of terms as decision diagrams.
//
// A term is a value of 1 to 64 bits. Equal terms have one number (eq_term), so most values of the two compilers' codes are
// found equal by comparing numbers. eq_lin keeps sums in one form, which makes the distance of two addresses a constant
// wherever it is one.
//
// A bit is a function of variables, as a reduced ordered decision diagram with negated edges (eq_apply). Two bits are the same
// function exactly if they have the same number. Conditions are always bits; a term gets its bits when something asks (eq_bits).
//
// What makes diagrams large gets variables of its own, by the term (eq_is_cut): a sum of several values, a shift by an unknown
// count, and a load after stores. So does the answer to a question, which is what a comparison of two unknown values says, or
// whether two addresses are the same (eq_ask). Two values that are equal so are equal, but not the reverse. eq_can_hold then
// finds out whether a difference can be: it takes one case after another, with an answer to each question that comes up, and
// works out everything exactly in it.
//
// The variables are in the order of the questions first, and then of the bits, from the highest one of all values down.
//
// When a function runs out of nodes or steps, STOP says so and every result after that means nothing.
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t EqBit;  // twice a node's number, and 1 more if it is negated
typedef uint32_t EqTerm; // 0 is none

#define BUSTER_EQ_FALSE 0u
#define BUSTER_EQ_TRUE 1u
#define BUSTER_EQ_NODES (UINT32_C(1) << 23)
#define BUSTER_EQ_WORD_BITS 20u // of a level
#define BUSTER_EQ_TERMS (UINT32_C(1) << 20)
#define BUSTER_EQ_BIT_SLOTS (UINT32_C(1) << 24)
#define BUSTER_EQ_CACHE (UINT32_C(1) << 17)
#define BUSTER_EQ_FIRST_TABLE (UINT32_C(1) << 12)
#define BUSTER_EQ_ATOMS 256u // what a sum of so many parts has in one term
#define BUSTER_EQ_DEPTH 8192u
#define BUSTER_EQ_WORDS (UINT32_C(1) << BUSTER_EQ_WORD_BITS)

// What a term's value may depend on.
#define BUSTER_EQ_CLANG_GARBAGE 1u // uninitialized memory or a leftover register of clang's code
#define BUSTER_EQ_OUR_GARBAGE 2u

enum EqStop
{
    EQ_GO_ON,
    EQ_STOP_NODES,
    EQ_STOP_STEPS,
    EQ_STOP_TERMS,
};

enum EqOp
{
    EQ_NONE,
    EQ_CONST, // imm
    EQ_WORD,  // variables; a is the kind, b and c which one
    EQ_LIN,   // imm * a + b, where b is another EQ_LIN of a higher atom, or an EQ_CONST
    EQ_AND,
    EQ_OR,
    EQ_XOR,
    EQ_EXT,  // the bits of a from imm on
    EQ_ZEXT,
    EQ_SEXT,
    EQ_CAT,  // a above b
    EQ_ITE,  // a if the bit c holds, else b
    EQ_SHL,  // a by b, which is below the width
    EQ_SHR,
    EQ_SAR,
    EQ_FUNC, // a function of a, b and c that only its name imm tells apart
    EQ_LOAD, // the bytes at a, after the stores b
    EQ_MEM,  // all memory after the call imm; not a value
    EQ_STORE, // the memory c with a's bytes replaced by the value b; not a value
    EQ_LOW,  // of a product: the bits that the bits below imm of a and b decide
    EQ_TEST, // not a value: remembers a bit, which is what the comparison imm says of a and b
    EQ_TOUCH, // not a value: imm bytes at a were read, or written with 256 more, and before them what b says
};

// The kinds of EQ_WORD. The rest of a kind's name is in b and c.
enum EqWordKind
{
    EQ_W_REG,       // a register at entry
    EQ_W_VREG,      // half of a vector register at entry
    EQ_W_IN,        // an argument in memory
    EQ_W_RETURN,    // the return address
    EQ_W_RESULT,    // a register after a call that returns something in it
    EQ_W_VRESULT,   // the same for a vector register
    EQ_W_CLOBBER,   // any other register after a call
    EQ_W_UNINIT,    // memory of the function's own that nothing was stored in
    EQ_W_CUT,       // stands for a term
    EQ_W_FUNC,      // the result of an EQ_FUNC or EQ_LOW
    EQ_W_BYTE,      // a byte of memory
    EQ_W_READ,      // what a read of clang's found that C lets come at several times (eq_take_read)
    EQ_W_TEST,      // any value, for the CPU test
    EQ_W_FENV,      // MXCSR / FP invalid-operation status at entry or after a call (#6796)
};

typedef struct EqNode EqNode;
struct EqNode
{
    uint32_t level;
    EqBit lo; // never negated
    EqBit hi;
};

typedef struct EqMemo EqMemo;
struct EqMemo
{
    EqBit f;
    EqBit g;
    EqBit h;
    EqBit result;
    uint32_t op; // and which run it is from
};

typedef struct EqFrame EqFrame;
struct EqFrame
{
    EqBit f;
    EqBit g;
    EqBit h;
    EqBit lo;
    uint32_t level;
    uint32_t memo;
    uint8_t op;
    uint8_t negate;
    bool has_lo;
};

typedef struct EqTermNode EqTermNode;
struct EqTermNode
{
    uint64_t imm;
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t bits;  // where its bits are, or 0
    uint32_t exact; // where they are worked out exactly, or 0. Only if it isn't OPEN. Of a question: 2 more than what yes means
    uint8_t op;
    uint8_t width;
    uint8_t flags;
    uint8_t born; // the number of the last call that it may come from
    uint8_t sides; // of a store: 1 if clang's code made it, 2 if ours did
    bool open;     // it has a load after stores or a question in it, so what it is depends on the case
};

#define BUSTER_EQ_ELSEWHERE 4096u // a power of two

// That clang's path uses BYTES bytes at ADDR when the locals OVER, a bit for each, are gone.
typedef struct EqElsewhere EqElsewhere;
struct EqElsewhere
{
    uint64_t over;
    EqTerm addr;
    uint32_t bytes;
};

typedef struct Eq Eq;
struct Eq
{
    EqNode* nodes;
    uint32_t* node_table;
    EqMemo* memos;
    EqFrame* frames;
    EqTermNode* terms;
    uint32_t* term_table;
    EqBit* bits;
    uint8_t* word_flags; // of the variables' words, by their numbers
    EqTerm* word_terms;  // and which terms they are
    uint16_t* word_places; // and where each one's first bit is in the order
    uint8_t* word_chooses; // with MARKS: that a word says which of several values something is, as an index does
    EqTerm* chooses;       // the words that did in the run before: these come before the others
    uint32_t choose_count;
    bool marks;
    bool lanes; // the bytes of vectors come one after another in the order
    // What terms and words are in the case with the number CASE_NUMBER.
    EqTerm* resolved;
    uint32_t* resolved_in;
    uint16_t* resolved_why;
    uint32_t* word_bits;
    uint32_t* word_in;
    uint16_t* word_why;
    EqElsewhere* elsewhere; // a table (eq_note_elsewhere), for our path
    uint32_t elsewhere_count;
    uint64_t over; // the locals that are gone now, for clang's
    uint32_t case_number;
    uint32_t node_count;
    uint32_t node_mask;
    uint32_t term_count;
    uint32_t term_mask;
    uint32_t bit_count;
    uint32_t word_count;
    uint32_t run;
    uint64_t steps;
    uint64_t step_limit;
    uint32_t node_limit;
    enum EqStop stop;
    uint8_t side; // of the code that runs, as in EqTermNode, or 0
    bool gave_up; // some eq_meet took too many steps, so what it said may be too much
    bool unshown; // eq_can_hold found a case, but no example of it
    bool loose; // loads don't see stores that may be at another address (eq_load)
};

// ---------------------------------------------------------------------------
// Decision diagrams
// ---------------------------------------------------------------------------

static uint64_t eq_mix(uint64_t a, uint64_t b)
{
    const uint64_t x = (a ^ (b * UINT64_C(0x9E3779B97F4A7C15))) * UINT64_C(0xD6E8FEB86659FD93);
    return x ^ (x >> 32);
}

// Doubles a table of numbers. It is empty afterwards.
static uint32_t* eq_table_grow(uint32_t* table, uint32_t* mask, uint32_t times)
{
    const size_t slots = ((size_t)*mask + 1u) * times;
    free(table);
    uint32_t* const grown = (uint32_t*)calloc(slots, sizeof(uint32_t));
    if (grown == NULL)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
    *mask = (uint32_t)slots - 1u;
    return grown;
}

static uint32_t eq_node_slot(const Eq* q, uint32_t level, EqBit lo, EqBit hi)
{
    uint32_t at = (uint32_t)eq_mix(((uint64_t)lo << 32) | hi, level) & q->node_mask;
    bool found = false;
    while (q->node_table[at] != 0u && !found)
    {
        const EqNode* const n = &q->nodes[q->node_table[at]];
        found = n->level == level && n->lo == lo && n->hi == hi;
        at = found ? at : (at + 1u) & q->node_mask;
    }
    return at;
}

static EqBit eq_node(Eq* q, uint32_t level, EqBit lo, EqBit hi)
{
    EqBit result = lo;
    if (lo != hi)
    {
        const EqBit negate = lo & 1u;
        lo ^= negate;
        hi ^= negate;
        uint32_t at = eq_node_slot(q, level, lo, hi);
        if (q->node_table[at] == 0u)
        {
            if (q->node_count >= q->node_limit)
            {
                q->stop = q->stop == EQ_GO_ON ? EQ_STOP_NODES : q->stop;
            }
            else
            {
                q->nodes[q->node_count] = (EqNode){ .level = level, .lo = lo, .hi = hi };
                q->node_table[at] = q->node_count;
                q->node_count += 1u;
                if (q->node_count * 2u > q->node_mask)
                {
                    q->node_table = eq_table_grow(q->node_table, &q->node_mask, 4u);
                    for (uint32_t i = 1u; i < q->node_count; i += 1u)
                    {
                        q->node_table[eq_node_slot(q, q->nodes[i].level, q->nodes[i].lo, q->nodes[i].hi)] = i;
                    }
                    at = eq_node_slot(q, level, lo, hi);
                }
            }
        }
        result = q->node_table[at] * 2u + negate;
    }
    return result;
}

enum
{
    EQ_APPLY_AND,
    EQ_APPLY_XOR,
    EQ_APPLY_ITE,
};

// Brings a problem into its one form, or solves it. Returns whether RESULT has the answer, but for NEGATE.
static bool eq_simplify(EqFrame* p, EqBit* result)
{
    bool done = true;
    if (p->op == EQ_APPLY_ITE)
    {
        if ((p->f & 1u) != 0u)
        {
            const EqBit g = p->g;
            p->f ^= 1u;
            p->g = p->h;
            p->h = g;
        }
        p->g = p->g == p->f ? BUSTER_EQ_TRUE : p->g == (p->f ^ 1u) ? BUSTER_EQ_FALSE : p->g;
        p->h = p->h == p->f ? BUSTER_EQ_FALSE : p->h == (p->f ^ 1u) ? BUSTER_EQ_TRUE : p->h;
        if (p->f == BUSTER_EQ_FALSE || p->g == p->h)
        {
            *result = p->h;
        }
        else if (p->g == BUSTER_EQ_FALSE || p->g == BUSTER_EQ_TRUE)
        {
            // f and 0 or not f and h; f or h
            p->negate ^= p->g;
            p->op = EQ_APPLY_AND;
            p->f ^= 1u;
            p->g = p->h ^ p->g;
            done = false;
        }
        else if (p->h == BUSTER_EQ_FALSE || p->h == BUSTER_EQ_TRUE)
        {
            p->negate ^= p->h;
            p->op = EQ_APPLY_AND;
            p->g ^= p->h;
            done = false;
        }
        else if (p->g == (p->h ^ 1u))
        {
            p->op = EQ_APPLY_XOR;
            p->g = p->h;
            done = false;
        }
        else
        {
            p->negate ^= p->g & 1u;
            p->h ^= p->g & 1u;
            p->g ^= p->g & 1u;
            done = false;
        }
        p->h = p->op == EQ_APPLY_ITE ? p->h : 0u;
    }
    if (p->op == EQ_APPLY_AND)
    {
        const bool swap = p->f > p->g;
        const EqBit low = swap ? p->g : p->f;
        p->g = swap ? p->f : p->g;
        p->f = low;
        done = low <= 1u || low == p->g || low == (p->g ^ 1u);
        *result = low == BUSTER_EQ_TRUE || low == p->g ? p->g : BUSTER_EQ_FALSE;
    }
    else if (p->op == EQ_APPLY_XOR)
    {
        p->negate ^= (p->f ^ p->g) & 1u;
        p->f &= ~1u;
        p->g &= ~1u;
        const bool swap = p->f > p->g;
        const EqBit low = swap ? p->g : p->f;
        p->g = swap ? p->f : p->g;
        p->f = low;
        done = low == 0u || low == p->g;
        *result = low == p->g ? BUSTER_EQ_FALSE : p->g;
    }
    return done;
}

static EqBit eq_half(const Eq* q, EqBit f, uint32_t level, bool high)
{
    const EqNode* const n = &q->nodes[f >> 1];
    return n->level != level ? f : (high ? n->hi : n->lo) ^ (f & 1u);
}

// F and G, F or else G but not both, or G if F and else H. Goes down the diagrams with a stack of its own.
static EqBit eq_apply(Eq* q, uint8_t op, EqBit f, EqBit g, EqBit h)
{
    EqBit result = 0u;
    uint32_t depth = 0u;
    q->frames[0] = (EqFrame){ .f = f, .g = g, .h = h, .op = op };
    bool solve = true; // whether the top frame is a new problem, or RESULT the answer to the one above it
    bool more = true;
    while (more)
    {
        EqFrame* const p = &q->frames[depth];
        bool answered = false;
        if (solve)
        {
            answered = eq_simplify(p, &result);
            if (!answered)
            {
                p->memo = (uint32_t)eq_mix(((uint64_t)p->f << 32) | p->g, ((uint64_t)p->h << 2) | p->op) & (BUSTER_EQ_CACHE - 1u);
                const EqMemo* const m = &q->memos[p->memo];
                answered = m->f == p->f && m->g == p->g && m->h == p->h && m->op == q->run * 4u + p->op;
                result = m->result;
                q->steps += 1u;
                if (q->steps > q->step_limit || depth + 1u >= BUSTER_EQ_DEPTH)
                {
                    q->stop = q->stop == EQ_GO_ON ? EQ_STOP_STEPS : q->stop;
                }
                if (q->stop != EQ_GO_ON)
                {
                    answered = true;
                    result = 0u;
                }
            }
        }
        else if (p->has_lo)
        {
            result = eq_node(q, p->level, p->lo, result);
            q->memos[p->memo] = (EqMemo){ .f = p->f, .g = p->g, .h = p->h, .result = result, .op = q->run * 4u + p->op };
            answered = true;
        }
        if (answered)
        {
            result ^= p->negate;
            solve = false;
            more = depth != 0u;
            depth -= more ? 1u : 0u;
        }
        else
        {
            const bool high = !solve;
            if (high)
            {
                p->lo = result;
                p->has_lo = true;
            }
            else
            {
                const uint32_t lf = q->nodes[p->f >> 1].level;
                const uint32_t lg = q->nodes[p->g >> 1].level;
                const uint32_t lh = p->op == EQ_APPLY_ITE ? q->nodes[p->h >> 1].level : UINT32_MAX;
                const uint32_t low = lf < lg ? lf : lg;
                p->level = low < lh ? low : lh;
                p->has_lo = false;
            }
            q->frames[depth + 1u] = (EqFrame){
                .f = eq_half(q, p->f, p->level, high),
                .g = eq_half(q, p->g, p->level, high),
                .h = p->op == EQ_APPLY_ITE ? eq_half(q, p->h, p->level, high) : 0u,
                .op = p->op,
            };
            depth += 1u;
            solve = true;
        }
    }
    return result;
}

static EqBit eq_not(EqBit f)
{
    return f ^ 1u;
}

static EqBit eq_and(Eq* q, EqBit f, EqBit g)
{
    return eq_apply(q, EQ_APPLY_AND, f, g, 0u);
}

static EqBit eq_or(Eq* q, EqBit f, EqBit g)
{
    return eq_not(eq_apply(q, EQ_APPLY_AND, eq_not(f), eq_not(g), 0u));
}

static EqBit eq_xor(Eq* q, EqBit f, EqBit g)
{
    return eq_apply(q, EQ_APPLY_XOR, f, g, 0u);
}

static EqBit eq_ite(Eq* q, EqBit f, EqBit g, EqBit h)
{
    return eq_apply(q, EQ_APPLY_ITE, f, g, h);
}

// ---------------------------------------------------------------------------
// Terms
// ---------------------------------------------------------------------------

static uint64_t eq_mask(uint32_t width)
{
    return width >= 64u ? UINT64_MAX : (UINT64_C(1) << width) - 1u;
}

static int64_t eq_signed(uint64_t v, uint32_t width)
{
    return width >= 64u ? (int64_t)v : (int64_t)(v << (64u - width)) >> (64u - width);
}

static const EqTermNode* eq_at(const Eq* q, EqTerm t)
{
    return &q->terms[t];
}

static uint32_t eq_term_slot(const Eq* q, const EqTermNode* t)
{
    const uint64_t h = eq_mix(eq_mix(t->imm, ((uint64_t)t->a << 32) | t->b), ((uint64_t)t->c << 16) | ((uint32_t)t->op << 8) | t->width);
    uint32_t at = (uint32_t)h & q->term_mask;
    bool found = false;
    while (q->term_table[at] != 0u && !found)
    {
        const EqTermNode* const o = eq_at(q, q->term_table[at]);
        found = o->imm == t->imm && o->a == t->a && o->b == t->b && o->c == t->c && o->op == t->op && o->width == t->width;
        at = found ? at : (at + 1u) & q->term_mask;
    }
    return at;
}

// Addresses of the function's locals that it gave away start here; both compilers' codes share them. From bit 24 on is which
// local it is, and from bit 32 on how many calls came before that.
#define BUSTER_EQ_LOCALS UINT64_C(0x5B0000000000) // a multiple of the whole range's size
#define BUSTER_EQ_LOCALS_END UINT64_C(0x5C0000000000)

static uint32_t eq_local_age(uint64_t addr)
{
    return (uint32_t)(addr >> 32) & 255u;
}

// The number of the last call that a new term may come from. It can be the address only of a local that the function gave away
// before that call.
static uint8_t eq_birth(const Eq* q, const EqTermNode* t)
{
    const uint8_t a = t->op == EQ_CONST || t->op == EQ_WORD || t->op == EQ_MEM ? 0u : eq_at(q, t->a)->born;
    const uint8_t b = t->op == EQ_CONST || t->op == EQ_WORD || t->op == EQ_MEM ? 0u : eq_at(q, t->b)->born;
    const uint8_t c = t->op == EQ_CONST || t->op == EQ_WORD || t->op == EQ_MEM || t->op == EQ_ITE || t->op == EQ_TEST || t->op == EQ_TOUCH ? 0u : eq_at(q, t->c)->born; // some have a bit there
    uint32_t born = a > b ? a : b;
    born = born > c ? born : c;
    if (t->op == EQ_MEM)
    {
        born = t->imm == UINT32_MAX ? 0u : (uint32_t)t->imm;
    }
    else if (t->op == EQ_CONST)
    {
        born = t->imm - BUSTER_EQ_LOCALS < BUSTER_EQ_LOCALS_END - BUSTER_EQ_LOCALS ? eq_local_age(t->imm) + 1u : 0u;
    }
    else if (t->op == EQ_WORD)
    {
        born = t->a == EQ_W_RESULT || t->a == EQ_W_VRESULT ? t->b : t->a == EQ_W_CLOBBER ? t->b / 64u : t->a == EQ_W_READ ? 255u : 0u;
    }
    return (uint8_t)(born < 255u ? born : 255u);
}

static bool eq_is_open_bit(Eq* q, EqBit f);

// Whether what T is depends on the case.
static bool eq_is_open(Eq* q, const EqTermNode* t)
{
    const bool leaf = t->op == EQ_CONST || t->op == EQ_MEM || t->op == EQ_WORD || t->op == EQ_TOUCH;
    bool open = !leaf && (eq_at(q, t->a)->open || eq_at(q, t->b)->open);
    open = open || (!leaf && t->op != EQ_ITE && t->op != EQ_TOUCH && eq_at(q, t->c)->open);
    return open || t->op == EQ_STORE || (t->op == EQ_ITE && eq_is_open_bit(q, t->c));
}

// The number of a term, which is new or was there. FLAGS are what it depends on besides its operands.
static EqTerm eq_term(Eq* q, uint8_t op, uint32_t width, uint32_t a, uint32_t b, uint32_t c, uint64_t imm, uint8_t flags)
{
    const EqTermNode wanted = { .imm = imm, .a = a, .b = b, .c = c, .op = op, .width = (uint8_t)width, .flags = flags };
    uint32_t at = eq_term_slot(q, &wanted);
    if (q->term_table[at] == 0u)
    {
        const bool open = eq_is_open(q, &wanted);
        if (q->term_count >= BUSTER_EQ_TERMS)
        {
            q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
        }
        else
        {
            q->terms[q->term_count] = wanted;
            q->terms[q->term_count].born = eq_birth(q, &wanted);
            q->terms[q->term_count].open = open;
            q->term_table[at] = q->term_count;
            q->term_count += 1u;
            if (q->term_count * 2u > q->term_mask)
            {
                q->term_table = eq_table_grow(q->term_table, &q->term_mask, 4u);
                for (uint32_t i = 1u; i < q->term_count; i += 1u)
                {
                    q->term_table[eq_term_slot(q, &q->terms[i])] = i;
                }
                at = eq_term_slot(q, &wanted);
            }
        }
    }
    const EqTerm result = q->term_table[at] != 0u ? q->term_table[at] : 1u;
    q->terms[result].sides |= op == EQ_STORE ? q->side : 0u;
    return result;
}

static EqTerm eq_const(Eq* q, uint64_t v, uint32_t width)
{
    return eq_term(q, EQ_CONST, width, 0u, 0u, 0u, v & eq_mask(width), 0u);
}

static bool eq_is_const(const Eq* q, EqTerm t)
{
    return eq_at(q, t)->op == EQ_CONST;
}

static bool eq_is_value(const Eq* q, EqTerm t, uint64_t v)
{
    return eq_is_const(q, t) && eq_at(q, t)->imm == v;
}

static EqTerm eq_word(Eq* q, uint32_t width, enum EqWordKind kind, uint32_t b, uint32_t c, uint8_t flags)
{
    return eq_term(q, EQ_WORD, width, (uint32_t)kind, b, c, 0u, flags);
}

static uint8_t eq_flags(const Eq* q, EqTerm a, EqTerm b)
{
    return eq_at(q, a)->flags | eq_at(q, b)->flags;
}

// A sum being made: imm[i] * atom[i], the atoms in order, and a constant.
typedef struct EqSum EqSum;
struct EqSum
{
    EqTerm atom[BUSTER_EQ_ATOMS];
    uint64_t times[BUSTER_EQ_ATOMS];
    uint64_t constant;
    uint32_t count;
    bool full;
};

// An empty sum. The atoms after the last one have no value.
static void eq_sum_start(EqSum* s, uint64_t constant)
{
    s->constant = constant;
    s->count = 0u;
    s->full = false;
}

static void eq_sum_atom(EqSum* s, EqTerm atom, uint64_t times)
{
    uint32_t i = 0u;
    while (i < s->count && s->atom[i] < atom)
    {
        i += 1u;
    }
    if (i < s->count && s->atom[i] == atom)
    {
        s->times[i] += times;
    }
    else if (s->count == BUSTER_EQ_ATOMS)
    {
        s->full = true;
    }
    else
    {
        memmove(&s->atom[i + 1u], &s->atom[i], (s->count - i) * sizeof(s->atom[0]));
        memmove(&s->times[i + 1u], &s->times[i], (s->count - i) * sizeof(s->times[0]));
        s->atom[i] = atom;
        s->times[i] = times;
        s->count += 1u;
    }
}

// Adds TIMES * T.
static void eq_sum_add(const Eq* q, EqSum* s, EqTerm t, uint64_t times)
{
    while (eq_at(q, t)->op == EQ_LIN)
    {
        eq_sum_atom(s, eq_at(q, t)->a, eq_at(q, t)->imm * times);
        t = eq_at(q, t)->b;
    }
    if (eq_is_const(q, t))
    {
        s->constant += eq_at(q, t)->imm * times;
    }
    else
    {
        eq_sum_atom(s, t, times);
    }
}

static EqTerm eq_sum_term(Eq* q, const EqSum* s, uint32_t width)
{
    const uint64_t mask = eq_mask(width);
    EqTerm t = eq_const(q, s->constant, width);
    if (s->full)
    {
        q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
    }
    for (uint32_t i = s->count; i-- != 0u;)
    {
        const uint64_t times = s->times[i] & mask;
        const bool alone = times == 1u && eq_is_value(q, t, 0u);
        t = times == 0u ? t : alone ? s->atom[i] : eq_term(q, EQ_LIN, width, s->atom[i], t, 0u, times, eq_flags(q, s->atom[i], t));
    }
    return t;
}

// How many parts the sum T has.
static uint32_t eq_parts(const Eq* q, EqTerm t)
{
    uint32_t count = 1u;
    while (eq_at(q, t)->op == EQ_LIN)
    {
        count += 1u;
        t = eq_at(q, t)->b;
    }
    return count;
}

static bool eq_const_arms(const Eq* q, EqTerm t)
{
    return eq_at(q, t)->op == EQ_ITE && eq_is_const(q, eq_at(q, t)->a) && eq_is_const(q, eq_at(q, t)->b);
}

static EqTerm eq_choose(Eq* q, EqBit c, EqTerm a, EqTerm b)
{
    const bool swap = (c & 1u) != 0u && c != BUSTER_EQ_TRUE;
    const EqTerm yes = swap ? b : a;
    const EqTerm no = swap ? a : b;
    return c == BUSTER_EQ_TRUE || a == b ? a : c == BUSTER_EQ_FALSE ? b : eq_term(q, EQ_ITE, eq_at(q, a)->width, yes, no, swap ? c ^ 1u : c, 0u, eq_flags(q, a, b));
}

static const EqBit* eq_bits(Eq* q, EqTerm t);
static uint32_t eq_word_of(const Eq* q, EqBit f);
static EqTerm eq_from_bits(Eq* q, const EqBit* bits, uint32_t width); // in tests/compiler/equiv_vector.c

// T in the form that its bits give it, if it is a part of a sum in a kernel. A mask is put together in many ways there, and only parts of
// one form add up or cancel.
static EqTerm eq_in_one_form(Eq* q, EqTerm t)
{
    const uint8_t op = eq_at(q, t)->op;
    EqTerm result = t;
    if (q->lanes && (op == EQ_AND || op == EQ_OR || op == EQ_XOR || op == EQ_EXT || op == EQ_ZEXT || op == EQ_SEXT || op == EQ_CAT || op == EQ_ITE))
    {
        const uint32_t width = eq_at(q, t)->width;
        EqBit bits[64];
        memcpy(bits, eq_bits(q, t), width * sizeof(EqBit));
        const EqTerm word = bits[0] > BUSTER_EQ_TRUE ? q->word_terms[eq_word_of(q, bits[0])] : 0u;
        const bool whole = word != 0u && eq_at(q, word)->width == width && memcmp(bits, eq_bits(q, word), width * sizeof(EqBit)) == 0;
        result = whole ? word : eq_from_bits(q, bits, width);
    }
    return result;
}

// X * TIMES_X + Y * TIMES_Y + CONSTANT, where X and Y are in one form.
static EqTerm eq_lin_of(Eq* q, EqTerm x, uint64_t times_x, EqTerm y, uint64_t times_y, uint64_t constant)
{
    const uint32_t width = eq_at(q, x)->width;
    const bool arms_x = eq_const_arms(q, x) && eq_is_const(q, y);
    const EqTermNode ite = *eq_at(q, x);
    EqTerm result;
    if (arms_x)
    {
        const uint64_t rest = eq_at(q, y)->imm * times_y + constant;
        const EqTerm a = eq_const(q, eq_at(q, ite.a)->imm * times_x + rest, width);
        const EqTerm b = eq_const(q, eq_at(q, ite.b)->imm * times_x + rest, width);
        result = eq_choose(q, ite.c, a, b);
    }
    else
    {
        EqSum s;
        eq_sum_start(&s, constant);
        eq_sum_add(q, &s, x, times_x);
        eq_sum_add(q, &s, y, times_y);
        result = eq_sum_term(q, &s, width);
    }
    return result;
}

// The same for any X and Y.
static EqTerm eq_lin(Eq* q, EqTerm x, uint64_t times_x, EqTerm y, uint64_t times_y, uint64_t constant)
{
    return eq_lin_of(q, eq_in_one_form(q, x), times_x, eq_in_one_form(q, y), times_y, constant);
}

static EqTerm eq_add(Eq* q, EqTerm x, EqTerm y)
{
    return eq_const_arms(q, y) && eq_is_const(q, x) ? eq_lin(q, y, 1u, x, 1u, 0u) : eq_lin(q, x, 1u, y, 1u, 0u);
}

static EqTerm eq_sub(Eq* q, EqTerm x, EqTerm y)
{
    return eq_const_arms(q, y) && eq_is_const(q, x) ? eq_lin(q, y, UINT64_MAX, x, 1u, 0u) : eq_lin(q, x, 1u, y, UINT64_MAX, 0u);
}

static EqTerm eq_offset(Eq* q, EqTerm x, uint64_t constant)
{
    return constant == 0u ? x : eq_lin(q, x, 1u, eq_const(q, 0u, eq_at(q, x)->width), 0u, constant);
}

static EqTerm eq_invert(Eq* q, EqTerm x)
{
    return eq_lin(q, x, UINT64_MAX, eq_const(q, 0u, eq_at(q, x)->width), 0u, UINT64_MAX);
}

// T with zeros above it. A sum stays one of its own width: whether something in it overflows takes its bits to say (eq_zext), and this is for
// where bits are worked out or put together.
static EqTerm eq_zext_part(Eq* q, EqTerm t, uint32_t width)
{
    const EqTermNode n = *eq_at(q, t);
    EqTerm result = t;
    if (n.width != width)
    {
        if (n.op == EQ_CONST)
        {
            result = eq_const(q, n.imm, width);
        }
        else if (n.op == EQ_ZEXT)
        {
            result = eq_term(q, EQ_ZEXT, width, n.a, 0u, 0u, 0u, n.flags);
        }
        else if (eq_const_arms(q, t))
        {
            const EqTerm a = eq_const(q, eq_at(q, n.a)->imm, width);
            result = eq_choose(q, n.c, a, eq_const(q, eq_at(q, n.b)->imm, width));
        }
        else
        {
            result = eq_term(q, EQ_ZEXT, width, t, 0u, 0u, 0u, n.flags);
        }
    }
    return result;
}

#define BUSTER_EQ_NESTED 256u

// What eq_ext makes of a part that it works out first.
typedef struct EqPart EqPart;
struct EqPart
{
    EqTerm rest;    // of EQ_CAT, the term below; of EQ_LIN, what is left of the sum
    EqTerm above;   // of EQ_CAT, the bits of the term above, once they are there
    uint64_t times; // of EQ_LIN, what the part is multiplied by
    uint32_t lo;    // of EQ_CAT, where the bits of the term below start
    uint8_t op;     // EQ_CAT, EQ_ZEXT, EQ_SEXT or EQ_LIN
    uint8_t width;
};

// Whether constants decide all WIDTH bits of T from LO on, as they do the low byte of `(x << 8 | 1) ^ 1`. VALUE has them then.
static bool eq_known_part(const Eq* q, EqTerm t, uint32_t lo, uint32_t width, uint64_t* value)
{
    uint64_t open = eq_mask(width); // the bits asked for are those of T here, else 0, and then those in FLIP inverted
    uint64_t flip = 0u;
    bool more = true;
    while (more && open != 0u)
    {
        const EqTermNode* const n = eq_at(q, t);
        const bool logic = n->op == EQ_AND || n->op == EQ_OR || n->op == EQ_XOR;
        const uint32_t below = n->op == EQ_CAT ? eq_at(q, n->b)->width : n->op == EQ_ZEXT || n->op == EQ_SEXT ? eq_at(q, n->a)->width : 0u;
        if (n->op == EQ_CONST)
        {
            flip ^= n->imm >> lo & open;
            open = 0u;
        }
        else if (logic && (eq_is_const(q, n->a) || eq_is_const(q, n->b)))
        {
            const bool first = eq_is_const(q, n->a);
            const uint64_t v = eq_at(q, first ? n->a : n->b)->imm >> lo;
            flip ^= n->op == EQ_AND ? 0u : v & open;
            open &= n->op == EQ_AND ? v : n->op == EQ_OR ? ~v : UINT64_MAX;
            t = first ? n->b : n->a;
        }
        else if (n->op == EQ_EXT)
        {
            lo += (uint32_t)n->imm;
            t = n->a;
        }
        else if (n->op == EQ_CAT && (lo >= below || lo + width <= below))
        {
            t = lo >= below ? n->a : n->b;
            lo -= lo >= below ? below : 0u;
        }
        else if ((n->op == EQ_ZEXT || n->op == EQ_SEXT) && lo + width <= below)
        {
            t = n->a;
        }
        else
        {
            open = n->op == EQ_ZEXT && lo >= below ? 0u : open;
            more = false;
        }
    }
    *value = flip;
    return open == 0u;
}

// The bits of T from LO on. A term that is made of others needs bits of those first, which wait in PARTS, the sums in SUMS.
static EqTerm eq_ext(Eq* q, EqTerm t, uint32_t lo, uint32_t width)
{
    static EqPart parts[BUSTER_EQ_NESTED];
    static EqSum sums[BUSTER_EQ_NESTED];
    uint32_t count = 0u;
    uint32_t sum_count = 0u;
    EqTerm result = 0u;
    while (result == 0u)
    {
        const EqTermNode n = *eq_at(q, t);
        const uint32_t inner = n.op == EQ_ZEXT || n.op == EQ_SEXT ? eq_at(q, n.a)->width : n.op == EQ_CAT ? eq_at(q, n.b)->width : 0u;
        if (lo == 0u && width == n.width)
        {
            result = t;
        }
        else if (n.op == EQ_CONST)
        {
            result = eq_const(q, n.imm >> lo, width);
        }
        else if (n.op == EQ_EXT)
        {
            t = n.a;
            lo += (uint32_t)n.imm;
        }
        else if (n.op == EQ_CAT && (lo >= inner || lo + width <= inner))
        {
            t = lo >= inner ? n.a : n.b;
            lo -= lo >= inner ? inner : 0u;
        }
        else if ((n.op == EQ_ZEXT || n.op == EQ_SEXT) && lo + width <= inner)
        {
            t = n.a;
        }
        else if (n.op == EQ_ZEXT && lo >= inner)
        {
            result = eq_const(q, 0u, width);
        }
        else if (eq_const_arms(q, t))
        {
            const EqTerm a = eq_const(q, eq_at(q, n.a)->imm >> lo, width);
            result = eq_choose(q, n.c, a, eq_const(q, eq_at(q, n.b)->imm >> lo, width));
        }
        else if (n.op != EQ_CAT && n.op != EQ_ZEXT && n.op != EQ_SEXT && (n.op != EQ_LIN || lo != 0u))
        {
            uint64_t v = 0u;
            const bool known = eq_known_part(q, t, lo, width, &v);
            result = known ? eq_const(q, v, width) : eq_term(q, EQ_EXT, width, t, 0u, 0u, lo, n.flags);
        }
        else if (count == BUSTER_EQ_NESTED)
        {
            q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
            result = eq_const(q, 0u, width);
        }
        else
        {
            parts[count] = (EqPart){ .rest = n.b, .times = n.imm, .lo = lo, .op = n.op, .width = (uint8_t)width };
            count += 1u;
            if (n.op == EQ_LIN)
            {
                eq_sum_start(&sums[sum_count], 0u);
                sum_count += 1u;
            }
            t = n.a;
            width = n.op == EQ_CAT ? lo + width - inner : n.op == EQ_ZEXT ? inner - lo : n.op == EQ_SEXT ? inner - (lo >= inner ? inner - 1u : lo) : width;
            lo = n.op == EQ_CAT || n.op == EQ_LIN ? 0u : n.op == EQ_SEXT && lo >= inner ? inner - 1u : lo;
        }
        while (result != 0u && count != 0u)
        {
            EqPart* const p = &parts[count - 1u];
            if (p->op == EQ_CAT && p->above == 0u)
            {
                p->above = result;
                t = p->rest;
                lo = p->lo;
                width = eq_at(q, t)->width - lo;
                result = 0u;
            }
            else if (p->op == EQ_LIN)
            {
                eq_sum_add(q, &sums[sum_count - 1u], result, p->times);
                const EqTermNode rest = p->rest != 0u ? *eq_at(q, p->rest) : (EqTermNode){ 0 };
                result = p->rest != 0u ? 0u : eq_sum_term(q, &sums[sum_count - 1u], p->width);
                t = rest.op == EQ_LIN ? rest.a : p->rest;
                p->times = rest.op == EQ_LIN ? rest.imm : 1u;
                p->rest = rest.op == EQ_LIN ? rest.b : 0u;
                lo = 0u;
                width = p->width;
                sum_count -= result != 0u ? 1u : 0u;
                count -= result != 0u ? 1u : 0u;
            }
            else
            {
                result = p->op == EQ_CAT    ? eq_term(q, EQ_CAT, p->width, p->above, result, 0u, 0u, eq_flags(q, p->above, result))
                         : p->op == EQ_ZEXT ? eq_zext_part(q, result, p->width)
                                            : eq_term(q, EQ_SEXT, p->width, result, 0u, 0u, 0u, eq_at(q, result)->flags);
                count -= 1u;
            }
        }
    }
    return result;
}

// The greatest value that T can have as far as its form says, or in a kernel its bits.
static uint64_t eq_most(Eq* q, EqTerm t)
{
    const EqTermNode n = *eq_at(q, t);
    uint64_t most = n.op == EQ_CONST ? n.imm : eq_mask(n.op == EQ_ZEXT ? eq_at(q, n.a)->width : n.width);
    if (q->lanes && n.op != EQ_CONST && n.op != EQ_WORD && n.op != EQ_LOAD)
    {
        const EqBit* const bits = eq_bits(q, t);
        uint32_t width = n.width;
        while (width != 0u && bits[width - 1u] == BUSTER_EQ_FALSE)
        {
            width -= 1u;
        }
        most = eq_mask(width) < most ? eq_mask(width) : most;
    }
    return most;
}

// Whether the sum T is below LIMIT by what its parts can be, so that nothing in it overflows.
static bool eq_is_small_sum(Eq* q, EqTerm t, uint64_t limit)
{
    unsigned __int128 most = 0u;
    bool more = true;
    for (; more && most < limit; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        more = n.op == EQ_LIN; // the last one is a constant or a part itself
        most += (unsigned __int128)(more ? n.imm : 1u) * eq_most(q, more ? n.a : t);
    }
    return most < limit;
}

// Such a sum with more bits. Only for kernels: in other code it would hide what an extended number is, which a division needs.
static EqTerm eq_widen_sum(Eq* q, EqTerm t, uint32_t width)
{
    EqTerm result = eq_const(q, 0u, width);
    for (; eq_at(q, t)->op == EQ_LIN; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        result = eq_lin(q, eq_zext_part(q, n.a, width), n.imm, result, 1u, 0u);
    }
    return eq_add(q, result, eq_zext_part(q, t, width));
}

// T with zeros above it.
static EqTerm eq_zext(Eq* q, EqTerm t, uint32_t width)
{
    const EqTermNode n = *eq_at(q, t);
    const bool sum = q->lanes && n.op == EQ_LIN && n.width != width && eq_is_small_sum(q, t, UINT64_C(1) << n.width);
    return sum ? eq_widen_sum(q, t, width) : eq_zext_part(q, t, width);
}

static EqTerm eq_sext(Eq* q, EqTerm t, uint32_t width)
{
    const EqTermNode n = *eq_at(q, t);
    EqTerm result = t;
    if (n.width != width)
    {
        if (n.op == EQ_CONST)
        {
            result = eq_const(q, (uint64_t)eq_signed(n.imm, n.width), width);
        }
        else if (n.op == EQ_SEXT || n.op == EQ_ZEXT)
        {
            result = eq_term(q, n.op, width, n.a, 0u, 0u, 0u, n.flags);
        }
        else if (eq_const_arms(q, t))
        {
            const EqTerm a = eq_const(q, (uint64_t)eq_signed(eq_at(q, n.a)->imm, n.width), width);
            result = eq_choose(q, n.c, a, eq_const(q, (uint64_t)eq_signed(eq_at(q, n.b)->imm, n.width), width));
        }
        else if (q->lanes && n.op == EQ_LIN && eq_is_small_sum(q, t, UINT64_C(1) << (n.width - 1u)))
        {
            result = eq_widen_sum(q, t, width);
        }
        else
        {
            result = eq_term(q, EQ_SEXT, width, t, 0u, 0u, 0u, n.flags);
        }
    }
    return result;
}

// ABOVE's bits above BELOW's.
static EqTerm eq_cat(Eq* q, EqTerm above, EqTerm below)
{
    const EqTermNode a = *eq_at(q, above);
    const EqTermNode b = *eq_at(q, below);
    const uint32_t width = (uint32_t)a.width + b.width;
    EqTerm result;
    if (a.op == EQ_CONST && b.op == EQ_CONST)
    {
        result = eq_const(q, (a.imm << b.width) | b.imm, width);
    }
    else if (eq_is_value(q, above, 0u))
    {
        result = eq_zext(q, below, width);
    }
    else if (a.op == EQ_EXT && b.op == EQ_EXT && a.a == b.a && a.imm == b.imm + b.width)
    {
        result = eq_ext(q, a.a, (uint32_t)b.imm, width);
    }
    else if (a.op == EQ_SEXT && eq_at(q, a.a)->width == 1u && eq_ext(q, below, b.width - 1u, 1u) == a.a)
    {
        result = eq_sext(q, below, width); // a sign above the number that it is of
    }
    else if (a.op == EQ_EXT && a.imm == b.width && eq_at(q, a.a)->width >= width && eq_ext(q, a.a, 0u, b.width) == below)
    {
        result = eq_ext(q, a.a, 0u, width); // a sum's low part is a sum of its own
    }
    else
    {
        result = eq_term(q, EQ_CAT, width, above, below, 0u, 0u, a.flags | b.flags);
    }
    return result;
}

// The PER values at V, the first one lowest, as one. Halves are joined first, so that the parts of a number that was taken apart find each
// other.
static EqTerm eq_join_parts(Eq* q, EqTerm* v, uint32_t per)
{
    for (; per > 1u; per /= 2u)
    {
        for (uint32_t k = 0u; k < per / 2u; k += 1u)
        {
            v[k] = eq_cat(q, v[2u * k + 1u], v[2u * k]);
        }
    }
    return v[0];
}

// X and, or, or else not both, Y. eq_logic_of has a case before these.
static EqTerm eq_logic_plain(Eq* q, uint8_t op, EqTerm x, EqTerm y)
{
    const EqTerm a = eq_is_const(q, x) ? y : x; // a constant, if there is one, is y
    const EqTerm b = eq_is_const(q, x) ? x : y;
    const EqTermNode na = *eq_at(q, a);
    const EqTermNode nb = *eq_at(q, b);
    const uint32_t width = na.width;
    const uint64_t mask = eq_mask(width);
    const uint64_t v = nb.imm;
    EqTerm result = 0u;
    if (nb.op == EQ_CONST && na.op == EQ_CONST)
    {
        result = eq_const(q, op == EQ_AND ? na.imm & v : op == EQ_OR ? na.imm | v : na.imm ^ v, width);
    }
    else if (a == b)
    {
        result = op == EQ_XOR ? eq_const(q, 0u, width) : a;
    }
    else if (nb.op == EQ_CONST && eq_const_arms(q, a))
    {
        const uint64_t va = eq_at(q, na.a)->imm;
        const uint64_t vb = eq_at(q, na.b)->imm;
        const EqTerm ka = eq_const(q, op == EQ_AND ? va & v : op == EQ_OR ? va | v : va ^ v, width);
        result = eq_choose(q, na.c, ka, eq_const(q, op == EQ_AND ? vb & v : op == EQ_OR ? vb | v : vb ^ v, width));
    }
    else if (nb.op == EQ_CONST && (v == 0u || v == mask))
    {
        const bool constant = op == EQ_AND ? v == 0u : op == EQ_OR && v == mask;
        result = constant ? b : op == EQ_XOR && v == mask ? eq_invert(q, a) : a;
    }
    else if (nb.op == EQ_CONST && op == EQ_AND && (v & (v + 1u)) == 0u)
    {
        const uint32_t low = (uint32_t)__builtin_popcountll(v);
        result = eq_zext(q, eq_ext(q, a, 0u, low), width);
    }
    else
    {
        const bool a_shl = op == EQ_OR && na.op == EQ_LIN && eq_is_const(q, na.b) && eq_at(q, na.b)->imm == 0u && na.imm > 1u && (na.imm & (na.imm - 1u)) == 0u && nb.op == EQ_ZEXT;
        const bool b_shl = op == EQ_OR && nb.op == EQ_LIN && eq_is_const(q, nb.b) && eq_at(q, nb.b)->imm == 0u && nb.imm > 1u && (nb.imm & (nb.imm - 1u)) == 0u && na.op == EQ_ZEXT;
        const EqTermNode* const hi = a_shl ? &na : b_shl ? &nb : NULL;
        const EqTermNode* const lo = a_shl ? &nb : b_shl ? &na : NULL;
        const uint32_t shift = hi != NULL ? (uint32_t)__builtin_ctzll(hi->imm) : 0u;
        if (hi != NULL && shift < width && eq_at(q, lo->a)->width <= shift)
        {
            result = eq_cat(q, eq_ext(q, hi->a, 0u, width - shift), eq_zext(q, lo->a, shift));
        }
        else
        {
            result = eq_term(q, op, width, a < b ? a : b, a < b ? b : a, 0u, 0u, na.flags | nb.flags);
        }
    }
    return result;
}

// The same. Two numbers with zeros above the same width take it there, and have the zeros behind it. What is in them has
// no such zeros again, since eq_zext joins two extensions.
static EqTerm eq_logic_of(Eq* q, uint8_t op, EqTerm x, EqTerm y)
{
    const EqTermNode nx = *eq_at(q, x);
    const EqTermNode ny = *eq_at(q, y);
    const bool both = nx.op == EQ_ZEXT && ny.op == EQ_ZEXT && eq_at(q, nx.a)->width == eq_at(q, ny.a)->width;
    return both ? eq_zext(q, eq_logic_plain(q, op, nx.a, ny.a), nx.width) : eq_logic_plain(q, op, x, y);
}

// The same, with one form for a small constant's low bits of X whatever the width of the instruction is.
static EqTerm eq_logic(Eq* q, uint8_t op, EqTerm x, EqTerm y)
{
    const EqTerm a = eq_is_const(q, x) ? y : x;
    const EqTerm b = eq_is_const(q, x) ? x : y;
    const uint32_t width = eq_at(q, a)->width;
    const uint64_t v = eq_at(q, b)->imm;
    const bool small = op == EQ_AND && eq_is_const(q, b) && !eq_is_const(q, a) && !eq_const_arms(q, a) && width > 8u && v >> (width / 2u) == 0u && (v & (v + 1u)) != 0u;
    const uint32_t low = v <= 0xFFu ? 8u : v <= 0xFFFFu ? 16u : 32u;
    return small ? eq_zext(q, eq_logic_of(q, EQ_AND, eq_ext(q, a, 0u, low), eq_const(q, v, low)), width) : eq_logic_of(q, op, x, y);
}

// Shifts by a count that is already reduced to the width of the instruction, and may be as large as the value is wide.
static EqTerm eq_shift(Eq* q, uint8_t op, EqTerm x, EqTerm count)
{
    const EqTermNode n = *eq_at(q, x);
    const uint32_t width = n.width;
    EqTerm result;
    if (eq_is_const(q, count))
    {
        const uint64_t by = eq_at(q, count)->imm;
        const EqTerm zero = eq_const(q, 0u, width);
        if (by == 0u)
        {
            result = x;
        }
        else if (op == EQ_SHL)
        {
            result = by >= width ? zero : eq_lin(q, x, UINT64_C(1) << by, zero, 0u, 0u);
        }
        else if (op == EQ_SHR)
        {
            result = by >= width ? zero : eq_zext(q, eq_ext(q, x, (uint32_t)by, width - (uint32_t)by), width);
        }
        else
        {
            const uint32_t from = by >= width ? width - 1u : (uint32_t)by;
            result = eq_sext(q, eq_ext(q, x, from, width - from), width);
        }
    }
    else
    {
        result = eq_term(q, op, width, x, count, 0u, 0u, eq_flags(q, x, count));
    }
    return result;
}

// A function that nothing is known about but that it is one: equal operands give equal results.
static EqTerm eq_func(Eq* q, uint32_t width, uint64_t name, EqTerm a, EqTerm b, EqTerm c)
{
    return eq_term(q, EQ_FUNC, width, a, b, c, name, eq_flags(q, a, b) | eq_at(q, c)->flags);
}

static EqTerm eq_mul(Eq* q, EqTerm x, EqTerm y)
{
    const uint32_t width = eq_at(q, x)->width;
    const EqTerm a = eq_is_const(q, x) || (eq_const_arms(q, x) && !eq_is_const(q, y)) ? y : x;
    const EqTerm b = a == x ? y : x;
    const EqTermNode nb = *eq_at(q, b);
    const EqTerm zero = eq_const(q, 0u, width);
    EqTerm result;
    if (nb.op == EQ_CONST)
    {
        result = eq_lin(q, a, nb.imm, zero, 0u, 0u);
    }
    else if (eq_const_arms(q, b))
    {
        const EqTerm yes = eq_lin(q, a, eq_at(q, nb.a)->imm, zero, 0u, 0u);
        result = eq_choose(q, nb.c, yes, eq_lin(q, a, eq_at(q, nb.b)->imm, zero, 0u, 0u));
    }
    else
    {
        result = eq_term(q, EQ_LOW, width, a < b ? a : b, a < b ? b : a, 0u, width, eq_flags(q, a, b));
    }
    return result;
}

// ---------------------------------------------------------------------------
// The bits of terms
// ---------------------------------------------------------------------------

// Keeps WIDTH bits. Returns where they are.
static uint32_t eq_keep_bits(Eq* q, const EqBit* bits, uint32_t width)
{
    if (q->bit_count + width > BUSTER_EQ_BIT_SLOTS)
    {
        q->stop = q->stop == EQ_GO_ON ? EQ_STOP_NODES : q->stop;
        q->bit_count = 1u;
    }
    const uint32_t at = q->bit_count;
    memcpy(&q->bits[at], bits, width * sizeof(EqBit));
    q->bit_count += width;
    return at;
}

// A level of the order is a place and the number of a word. The same bits of all values are beside each other, from the highest ones
// on, which keeps sums small. In a kernel (LANES) the lowest ones come first, since which lane is the third one that a mask chooses can
// be counted from there. First come the words that choose something.
#define BUSTER_EQ_CHOOSER_PLACES 2u // to 65
#define BUSTER_EQ_OTHER_PLACES 578u // to 641
// Between the lanes of a vector nothing carries, but a count goes through all of them. So each byte of memory there has the 8 places of
// its lane among 64, after these.
#define BUSTER_EQ_CHOOSER_LANES 66u
#define BUSTER_EQ_OTHER_LANES 642u

static uint64_t eq_constant_part(const Eq* q, EqTerm addr);

// The place of the first bit of the new word T, which is bit AT of a value.
static uint32_t eq_first_place(const Eq* q, EqTerm t, uint32_t at, bool chooses)
{
    const EqTermNode n = q->terms[t];
    const bool lane = q->lanes && n.op == EQ_WORD && n.a == EQ_W_BYTE;
    const uint32_t plain = (chooses ? BUSTER_EQ_CHOOSER_PLACES : BUSTER_EQ_OTHER_PLACES) + (q->lanes ? at : 63u - at);
    return n.width == 1u ? 1u : lane ? (chooses ? BUSTER_EQ_CHOOSER_LANES : BUSTER_EQ_OTHER_LANES) + 8u * ((uint32_t)eq_constant_part(q, n.c) & 63u) : plain;
}

// The place of bit I of a word whose first bit has the place FIRST, and the other way round.
static uint32_t eq_place_of_bit(const Eq* q, uint32_t first, uint32_t i)
{
    return q->lanes ? first + i : first - i;
}

static uint32_t eq_bit_of_level(const Eq* q, uint32_t level)
{
    const uint32_t first = q->word_places[level & (BUSTER_EQ_WORDS - 1u)];
    const uint32_t place = level >> BUSTER_EQ_WORD_BITS;
    return q->lanes ? place - first : first - place;
}

// The place in a value that the first bit of a word had when it was new. For a byte of a lane any will do.
static uint32_t eq_place_of_word(const Eq* q, uint32_t word)
{
    const uint32_t first = q->word_places[word];
    const uint32_t from = first >= BUSTER_EQ_OTHER_PLACES ? BUSTER_EQ_OTHER_PLACES : BUSTER_EQ_CHOOSER_PLACES;
    const uint32_t at = first - from;
    return first < from || at > 63u ? 0u : q->lanes ? at : 63u - at;
}

static bool eq_is_chooser(const Eq* q, EqTerm t)
{
    bool found = false;
    for (uint32_t i = 0u; i < q->choose_count && !found; i += 1u)
    {
        found = q->chooses[i] == t;
    }
    return found;
}

// The bits of the word T, which are variables. In the order they have the place of bits from AT on, if they are new. A single
// bit comes before all others: it is an answer.
static const EqBit* eq_word_bits(Eq* q, EqTerm t, uint32_t at)
{
    if (q->terms[t].bits == 0u)
    {
        const uint32_t width = q->terms[t].width;
        const uint32_t word = q->word_count;
        const uint32_t first = eq_first_place(q, t, at, eq_is_chooser(q, t));
        EqBit out[64];
        q->word_flags[word] = q->terms[t].flags;
        q->word_terms[word] = t;
        q->word_places[word] = (uint16_t)first;
        q->word_chooses[word] = 0u;
        if (word + 1u == BUSTER_EQ_WORDS)
        {
            q->stop = q->stop == EQ_GO_ON ? EQ_STOP_NODES : q->stop;
        }
        else
        {
            q->word_count += 1u;
        }
        for (uint32_t i = 0u; i < width; i += 1u)
        {
            out[i] = eq_node(q, (eq_place_of_bit(q, first, i) << BUSTER_EQ_WORD_BITS) + word, BUSTER_EQ_FALSE, BUSTER_EQ_TRUE);
        }
        q->terms[t].bits = eq_keep_bits(q, out, width);
        q->terms[t].exact = q->terms[t].bits;
    }
    return &q->bits[q->terms[t].bits];
}

static EqBit eq_bits_add(Eq* q, uint32_t width, const EqBit* a, const EqBit* b, EqBit carry, EqBit* out)
{
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        const EqBit x = a[i];
        const EqBit y = b[i];
        const EqBit differ = eq_xor(q, x, y);
        out[i] = eq_xor(q, differ, carry);
        carry = eq_ite(q, differ, carry, x);
    }
    return carry;
}

// Adds TIMES * A to OUT, in as few additions and subtractions of A, shifted, as there can be.
static void eq_bits_add_times(Eq* q, uint32_t width, EqBit* out, const EqBit* a, uint64_t times)
{
    EqBit part[64];
    for (uint32_t i = 0u; i < width && times != 0u; i += 1u)
    {
        const uint64_t digit = times & 1u;
        const bool minus = digit != 0u && (times & 2u) != 0u && i + 1u < width;
        if (digit != 0u)
        {
            for (uint32_t k = 0u; k < width; k += 1u)
            {
                part[k] = (k < i ? BUSTER_EQ_FALSE : a[k - i]) ^ (minus ? 1u : 0u);
            }
            (void)eq_bits_add(q, width, out, part, minus ? BUSTER_EQ_TRUE : BUSTER_EQ_FALSE, out);
        }
        times = (times >> 1) + (minus ? 1u : 0u);
    }
}

// Shifts OUT by the number with the DIGITS bits BY.
static void eq_bits_shift(Eq* q, uint8_t op, uint32_t width, EqBit* out, const EqBit* by, uint32_t digits)
{
    EqBit part[64];
    for (uint32_t s = 0u; s < digits && s < 6u; s += 1u)
    {
        const uint32_t step = 1u << s;
        const EqBit fill = op == EQ_SAR ? out[width - 1u] : BUSTER_EQ_FALSE;
        for (uint32_t k = 0u; k < width; k += 1u)
        {
            const bool inside = op == EQ_SHL ? k >= step : k + step < width;
            part[k] = inside ? out[op == EQ_SHL ? k - step : k + step] : fill;
        }
        for (uint32_t k = 0u; k < width; k += 1u)
        {
            out[k] = eq_ite(q, by[s], part[k], out[k]);
        }
    }
}

// Whether A is below B.
static EqBit eq_bits_below(Eq* q, uint32_t width, const EqBit* a, const EqBit* b, bool is_signed)
{
    EqBit below = BUSTER_EQ_FALSE;
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        const bool sign = is_signed && i + 1u == width;
        below = eq_ite(q, eq_xor(q, a[i], b[i]), sign ? a[i] : b[i], below);
    }
    return below;
}

static EqBit eq_bits_equal(Eq* q, uint32_t width, const EqBit* a, const EqBit* b)
{
    EqBit same = BUSTER_EQ_TRUE;
    for (uint32_t i = 0u; i < width && same != BUSTER_EQ_FALSE; i += 1u)
    {
        same = eq_and(q, same, eq_not(eq_xor(q, a[i], b[i])));
    }
    return same;
}

// Whether T, a term with these fields, gets variables of its own where its bits are not wanted exactly. In a kernel all are: a sum or
// a shift may be the mask that chooses lanes.
static bool eq_is_cut(const Eq* q, const EqTermNode* t)
{
    const bool one = t->op == EQ_LIN && eq_is_const(q, t->b) && ((t->imm & (t->imm - 1u)) == 0u || t->imm == eq_mask(t->width));
    return !q->lanes && ((t->op == EQ_LIN && !one) || t->op == EQ_SHL || t->op == EQ_SHR || t->op == EQ_SAR);
}

// The word for the byte at ADDR of the memory MEM.
static EqTerm eq_byte_word(Eq* q, EqTerm mem, EqTerm addr)
{
    return eq_word(q, 8u, EQ_W_BYTE, mem, addr, eq_flags(q, addr, mem));
}

static EqBit eq_expand_static(Eq* q, EqBit f);
static uint32_t eq_add_needed(Eq* q, EqBit f, EqTerm* todo, uint8_t* places, uint32_t count);

// T's bits from those of its operands A and B. With EXACT, what is cut elsewhere is worked out as well. T's lowest bit is bit
// PLACE of the value that it is used in, which says where new variables go.
static void eq_bits_fill(Eq* q, EqTerm t, bool exact, uint32_t place)
{
    const EqTermNode n = *eq_at(q, t);
    const uint32_t width = n.width;
    EqBit out[64];
    const bool two = n.op != EQ_CONST && n.op != EQ_LOAD && n.op != EQ_FUNC && n.op != EQ_LOW;
    const EqBit* const a = two ? &q->bits[exact ? eq_at(q, n.a)->exact : eq_at(q, n.a)->bits] : NULL;
    const EqBit* const b = two && n.b != 0u ? &q->bits[exact ? eq_at(q, n.b)->exact : eq_at(q, n.b)->bits] : NULL;
    const uint32_t low = n.op == EQ_ZEXT || n.op == EQ_SEXT ? eq_at(q, n.a)->width : n.op == EQ_CAT ? eq_at(q, n.b)->width : 0u;
    if (!exact && eq_is_cut(q, &n))
    {
        memcpy(out, eq_word_bits(q, eq_word(q, width, EQ_W_CUT, t, 0u, n.flags), place), width * sizeof(EqBit));
    }
    else if (n.op == EQ_LIN)
    {
        memcpy(out, b, width * sizeof(EqBit));
        eq_bits_add_times(q, width, out, a, n.imm);
    }
    else if (n.op == EQ_SHL || n.op == EQ_SHR || n.op == EQ_SAR)
    {
        memcpy(out, a, width * sizeof(EqBit));
        eq_bits_shift(q, n.op, width, out, b, eq_at(q, n.b)->width);
    }
    else if (n.op == EQ_LOAD)
    {
        // Byte by byte, so that a wider load and two narrower ones share them. Putting the address in one form would take its bits.
        const EqTerm zero = eq_const(q, 0u, 64u);
        for (uint32_t i = 0u; i < width / 8u; i += 1u)
        {
            const EqTerm at = i == 0u ? n.a : eq_lin_of(q, n.a, 1u, zero, 0u, i);
            memcpy(out + 8u * i, eq_word_bits(q, eq_byte_word(q, n.b, at), place + 8u * i), 8u * sizeof(EqBit));
        }
    }
    else if (n.op == EQ_FUNC)
    {
        memcpy(out, eq_word_bits(q, eq_word(q, width, EQ_W_FUNC, t, 0u, n.flags), place), width * sizeof(EqBit));
    }
    else if (n.op == EQ_LOW)
    {
        // The bits below 8 depend on the operands' bits below 8 alone, those below 16 on theirs, and so on.
        uint32_t from = 0u;
        for (uint32_t to = 8u; from < width; to *= 2u)
        {
            const uint32_t end = to < width ? to : width;
            const EqTerm x = eq_ext(q, n.a, 0u, end);
            const EqTerm y = eq_ext(q, n.b, 0u, end);
            const EqBit* const v = eq_word_bits(q, eq_word(q, end, EQ_W_FUNC, x < y ? x : y, x < y ? y : x, n.flags), 0u);
            memcpy(out + from, v + from, (end - from) * sizeof(EqBit));
            from = end;
        }
    }
    else
    {
        const EqBit c = n.op == EQ_ITE ? (exact ? eq_expand_static(q, n.c) : n.c) : 0u;
        for (uint32_t i = 0u; i < width; i += 1u)
        {
            switch (n.op)
            {
                case EQ_CONST: out[i] = (EqBit)((n.imm >> i) & 1u); break;
                case EQ_AND: out[i] = eq_and(q, a[i], b[i]); break;
                case EQ_OR: out[i] = eq_or(q, a[i], b[i]); break;
                case EQ_XOR: out[i] = eq_xor(q, a[i], b[i]); break;
                case EQ_EXT: out[i] = a[n.imm + i]; break;
                case EQ_ZEXT: out[i] = i < low ? a[i] : BUSTER_EQ_FALSE; break;
                case EQ_SEXT: out[i] = a[i < low ? i : low - 1u]; break;
                case EQ_CAT: out[i] = i < low ? b[i] : a[i - low]; break;
                case EQ_ITE: out[i] = eq_ite(q, c, a[i], b[i]); break;
                default: out[i] = BUSTER_EQ_FALSE; break;
            }
        }
    }
    const uint32_t at = eq_keep_bits(q, out, width);
    q->terms[t].bits = exact ? q->terms[t].bits : at;
    q->terms[t].exact = exact ? at : q->terms[t].exact;
}

#define BUSTER_EQ_TODO (UINT32_C(1) << 16)

// T's bits, or with EXACT those that nothing is cut in, which only a term has that isn't open. T's lowest bit is bit PLACE of
// the value that it is used in. Walks the terms below it with a list of its own.
static const EqBit* eq_bits_at(Eq* q, EqTerm t, bool exact, uint32_t from)
{
    static EqTerm todo[BUSTER_EQ_TODO];
    static uint8_t places[BUSTER_EQ_TODO];
    uint32_t count = 1u;
    todo[0] = t;
    places[0] = (uint8_t)from;
    while (count != 0u)
    {
        const EqTerm at = todo[count - 1u];
        const EqTermNode n = *eq_at(q, at);
        const uint32_t place = (uint32_t)places[count - 1u] + n.width <= 64u ? places[count - 1u] : 64u - n.width;
        if ((exact ? n.exact : n.bits) != 0u)
        {
            count -= 1u;
        }
        else if (n.op == EQ_WORD)
        {
            (void)eq_word_bits(q, at, place);
        }
        else
        {
            const bool leaf = n.op == EQ_CONST || n.op == EQ_LOAD || n.op == EQ_FUNC || n.op == EQ_LOW || (!exact && eq_is_cut(q, &n));
            const EqTerm needs[2] = { leaf ? 0u : n.a, leaf ? 0u : n.b };
            uint32_t missing = 0u;
            for (uint32_t i = 0u; i < 2u; i += 1u)
            {
                const bool there = needs[i] == 0u || (exact ? eq_at(q, needs[i])->exact : eq_at(q, needs[i])->bits) != 0u;
                q->stop = !there && count == BUSTER_EQ_TODO && q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
                if (!there && count < BUSTER_EQ_TODO)
                {
                    const uint32_t above = n.op == EQ_CAT && i == 0u ? eq_at(q, n.b)->width : 0u;
                    todo[count] = needs[i];
                    places[count] = (uint8_t)(n.op == EQ_EXT ? (place > n.imm ? place - n.imm : 0u) : place + above);
                    count += 1u;
                    missing += 1u;
                }
            }
            if (missing == 0u && exact && n.op == EQ_ITE)
            {
                const uint32_t before = count;
                count = eq_add_needed(q, n.c, todo, places, count);
                missing = count - before;
            }
            if (missing == 0u)
            {
                eq_bits_fill(q, at, exact, place);
                count -= 1u;
            }
        }
    }
    // Without them, nothing may be said of the term.
    const uint32_t at = exact ? eq_at(q, t)->exact : eq_at(q, t)->bits;
    q->stop = at == 0u && q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
    return &q->bits[at];
}

static const EqBit* eq_bits(Eq* q, EqTerm t)
{
    return eq_bits_at(q, t, false, 0u);
}

static const EqBit* eq_exact_bits(Eq* q, EqTerm t)
{
    return eq_bits_at(q, t, true, 0u);
}

// ---------------------------------------------------------------------------
// Comparisons
// ---------------------------------------------------------------------------

enum
{
    EQ_IS_EQUAL,
    EQ_IS_BELOW,       // as unsigned numbers
    EQ_IS_LESS,        // as signed ones
    EQ_ADD_OVERFLOWS,  // as signed ones
    EQ_SUB_OVERFLOWS,
    EQ_ADD_CARRIES,
};

#define BUSTER_EQ_NARROW 8u // numbers of so many bits are compared bit by bit at once

// Takes away from the sums A and B what both have, which leaves whether they are equal as it is.
static void eq_cancel(Eq* q, EqTerm* a, EqTerm* b)
{
    if ((eq_at(q, *a)->op == EQ_LIN || eq_at(q, *b)->op == EQ_LIN) && eq_parts(q, *a) + eq_parts(q, *b) <= BUSTER_EQ_ATOMS)
    {
        const uint32_t width = eq_at(q, *a)->width;
        EqSum left;
        EqSum right;
        eq_sum_start(&left, 0u);
        eq_sum_start(&right, 0u);
        EqTerm at = eq_sub(q, *a, *b);
        for (; eq_at(q, at)->op == EQ_LIN; at = eq_at(q, at)->b)
        {
            const int64_t times = eq_signed(eq_at(q, at)->imm, width);
            eq_sum_atom(times > 0 ? &left : &right, eq_at(q, at)->a, times > 0 ? (uint64_t)times : 0u - (uint64_t)times);
        }
        if (eq_is_const(q, at))
        {
            const int64_t constant = eq_signed(eq_at(q, at)->imm, width);
            left.constant = constant > 0 ? (uint64_t)constant : 0u;
            right.constant = constant > 0 ? 0u : 0u - (uint64_t)constant;
        }
        else
        {
            eq_sum_atom(&left, at, 1u);
        }
        *a = eq_sum_term(q, &left, width);
        *b = eq_sum_term(q, &right, width);
    }
}

// What WHAT says of the numbers with the bits X and Y.
static EqBit eq_compare_bits(Eq* q, uint32_t what, uint32_t width, const EqBit* x, const EqBit* y)
{
    EqBit result;
    if (what == EQ_IS_EQUAL)
    {
        result = eq_bits_equal(q, width, x, y);
    }
    else if (what == EQ_IS_BELOW || what == EQ_IS_LESS)
    {
        result = eq_bits_below(q, width, x, y, what == EQ_IS_LESS);
    }
    else
    {
        // The signs of the operands and the result decide it.
        EqBit sum[64];
        EqBit other[64];
        const bool minus = what == EQ_SUB_OVERFLOWS;
        for (uint32_t i = 0u; i < width; i += 1u)
        {
            other[i] = y[i] ^ (minus ? 1u : 0u);
        }
        const EqBit carry = eq_bits_add(q, width, x, other, minus ? BUSTER_EQ_TRUE : BUSTER_EQ_FALSE, sum);
        const uint32_t top = width - 1u;
        result = what == EQ_ADD_CARRIES ? carry : eq_and(q, eq_not(eq_xor(q, x[top], other[top])), eq_xor(q, x[top], sum[top]));
    }
    return result;
}

// What WHAT says of A and B, which have one width. Of two unknown numbers that is a question, and with ASK also of one and a
// constant.
static EqBit eq_test_as_is(Eq* q, uint32_t what, EqTerm a, EqTerm b, bool ask)
{
    if (what == EQ_IS_EQUAL)
    {
        eq_cancel(q, &a, &b);
        // A constant is B, if there is one, and otherwise the later term.
        const bool swap = eq_is_const(q, a) || (!eq_is_const(q, b) && b < a);
        const EqTerm first = swap ? b : a;
        b = swap ? a : b;
        a = first;
        const EqTermNode n = *eq_at(q, a);
        const uint32_t inner = n.op == EQ_ZEXT ? eq_at(q, n.a)->width : 0u;
        if (inner != 0u && eq_is_const(q, b) && eq_at(q, b)->imm <= eq_mask(inner))
        {
            a = n.a;
            b = eq_const(q, eq_at(q, b)->imm, inner);
        }
    }
    else if ((what == EQ_ADD_OVERFLOWS || what == EQ_ADD_CARRIES) && a > b)
    {
        const EqTerm first = b;
        b = a;
        a = first;
    }
    const uint32_t width = eq_at(q, a)->width;
    const bool unknown = !eq_is_const(q, a) && !eq_is_const(q, b);
    const bool sum = what == EQ_ADD_OVERFLOWS || what == EQ_ADD_CARRIES;
    EqBit result;
    if (a == b && !sum)
    {
        result = what == EQ_IS_EQUAL ? BUSTER_EQ_TRUE : BUSTER_EQ_FALSE;
    }
    else
    {
        const EqTerm test = eq_term(q, EQ_TEST, 1u, a, b, 0u, what, eq_flags(q, a, b));
        const bool known = eq_is_const(q, a) && eq_is_const(q, b);
        if (!known && (ask || (unknown && width > BUSTER_EQ_NARROW)))
        {
            result = eq_word_bits(q, eq_word(q, 1u, EQ_W_CUT, test, 0u, eq_at(q, test)->flags), 0u)[0];
        }
        else
        {
            if (q->terms[test].bits == 0u)
            {
                (void)eq_bits(q, a);
                (void)eq_bits(q, b);
                q->terms[test].bits = eq_compare_bits(q, what, width, &q->bits[eq_at(q, a)->bits], &q->bits[eq_at(q, b)->bits]) + 2u;
            }
            result = q->terms[test].bits - 2u;
        }
    }
    return result;
}

// The same. Which of two unknown numbers is below the other is asked about in one order only.
static EqBit eq_test_or_ask(Eq* q, uint32_t what, EqTerm a, EqTerm b, bool ask)
{
    const bool order = what == EQ_IS_BELOW || what == EQ_IS_LESS;
    const bool turn = order && b < a && !eq_is_const(q, a) && !eq_is_const(q, b) && eq_at(q, a)->width > BUSTER_EQ_NARROW;
    // Whether a choice is one of the two: the lesser of a and b is a, if a isn't above b.
    const EqTermNode na = *eq_at(q, a);
    const EqTermNode nb = *eq_at(q, b);
    const bool in_a = what == EQ_IS_EQUAL && !ask && na.op == EQ_ITE && (na.a == b || na.b == b);
    const bool in_b = what == EQ_IS_EQUAL && !ask && nb.op == EQ_ITE && (nb.a == a || nb.b == a);
    EqBit result;
    if (in_a || in_b)
    {
        const EqTermNode ite = in_a ? na : nb;
        const EqTerm one = in_a ? b : a;
        result = eq_or(q, ite.a == one ? ite.c : eq_not(ite.c), eq_test_as_is(q, EQ_IS_EQUAL, ite.a == one ? ite.b : ite.a, one, false));
    }
    else if (turn)
    {
        result = eq_not(eq_or(q, eq_test_as_is(q, what, b, a, false), eq_test_as_is(q, EQ_IS_EQUAL, a, b, false)));
    }
    else
    {
        result = eq_test_as_is(q, what, a, b, ask);
    }
    return result;
}

static EqBit eq_test(Eq* q, uint32_t what, EqTerm a, EqTerm b)
{
    return eq_test_or_ask(q, what, a, b, false);
}

// The same as a question, even if one of them is a constant.
static EqBit eq_ask(Eq* q, uint32_t what, EqTerm a, EqTerm b)
{
    return eq_test_or_ask(q, what, a, b, true);
}

// The question that WORD, a word's term, is the answer to, or 0.
static EqTerm eq_question(const Eq* q, EqTerm word)
{
    const EqTermNode* const n = eq_at(q, word);
    return n->a == EQ_W_CUT && eq_at(q, n->b)->op == EQ_TEST ? n->b : 0u;
}

static EqBit eq_is_zero(Eq* q, EqTerm t)
{
    return eq_test(q, EQ_IS_EQUAL, t, eq_const(q, 0u, eq_at(q, t)->width));
}

static EqBit eq_top_bit(Eq* q, EqTerm t)
{
    const uint32_t width = eq_at(q, t)->width;
    return eq_bits(q, eq_ext(q, t, width - 1u, 1u))[0];
}

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------

// The distance from B to A, if it is a constant.
static bool eq_distance(Eq* q, EqTerm a, EqTerm b, int64_t* out)
{
    const EqTerm d = eq_sub(q, a, b);
    *out = (int64_t)eq_at(q, d)->imm;
    return eq_is_const(q, d);
}

static bool eq_is_local(const Eq* q, EqTerm addr)
{
    return eq_is_const(q, addr) && eq_at(q, addr)->imm >= BUSTER_EQ_LOCALS && eq_at(q, addr)->imm < BUSTER_EQ_LOCALS_END;
}

static bool eq_is_older(const Eq* q, EqTerm t, EqTerm local)
{
    return eq_is_local(q, local) && eq_at(q, t)->born <= eq_local_age(eq_at(q, local)->imm);
}

static void eq_forget_elsewhere(Eq* q)
{
    if (q->elsewhere_count != 0u)
    {
        memset(q->elsewhere, 0, BUSTER_EQ_ELSEWHERE * sizeof(EqElsewhere));
        q->elsewhere_count = 0u;
    }
}

// Which local the address ADDR in one is of.
static uint32_t eq_local_number(uint64_t addr)
{
    return (uint32_t)(addr >> 24) & 255u;
}

// Notes that clang's path uses the BYTES bytes at ADDR when the locals OVER are gone.
static void eq_note_elsewhere(Eq* q, EqTerm addr, uint32_t bytes, uint64_t over)
{
    const uint32_t mask = BUSTER_EQ_ELSEWHERE - 1u;
    uint32_t i = (addr * UINT32_C(0x9E3779B1)) >> 16 & mask;
    while (q->elsewhere[i].addr != 0u && !(q->elsewhere[i].addr == addr && q->elsewhere[i].bytes == bytes))
    {
        i = (i + 1u) & mask;
    }
    // What doesn't fit isn't known.
    if (q->elsewhere[i].addr != 0u || q->elsewhere_count < BUSTER_EQ_ELSEWHERE / 2u)
    {
        q->elsewhere_count += q->elsewhere[i].addr == 0u ? 1u : 0u;
        q->elsewhere[i].addr = addr;
        q->elsewhere[i].bytes = bytes;
        q->elsewhere[i].over |= over;
    }
}

// Whether the BYTES bytes at ADDR can't be in LOCAL, because clang's path uses them when that is gone.
static bool eq_is_elsewhere(Eq* q, EqTerm addr, uint32_t bytes, EqTerm local)
{
    const uint32_t mask = BUSTER_EQ_ELSEWHERE - 1u;
    const uint32_t number = eq_is_local(q, local) ? eq_local_number(eq_at(q, local)->imm) : 64u;
    bool result = number < 64u && ((q->over >> number) & 1u) != 0u;
    uint32_t known = 0u;
    bool more = !result && number < 64u && q->elsewhere_count != 0u;
    while (more)
    {
        const EqTerm at = eq_offset(q, addr, known);
        uint32_t i = (at * UINT32_C(0x9E3779B1)) >> 16 & mask;
        uint32_t found = 0u;
        while (q->elsewhere[i].addr != 0u)
        {
            const bool here = q->elsewhere[i].addr == at && ((q->elsewhere[i].over >> number) & 1u) != 0u;
            found = here && q->elsewhere[i].bytes > found ? q->elsewhere[i].bytes : found;
            i = (i + 1u) & mask;
        }
        known += found;
        result = known >= bytes;
        more = found != 0u && !result;
    }
    return result;
}

// Whether ABYTES bytes at A and BBYTES at B, whose distance is not a constant, can't be the same object: nothing from before a
// local was given away is its address, nor is what clang's path uses when it is gone.
static bool eq_apart(Eq* q, EqTerm a, uint32_t abytes, EqTerm b, uint32_t bbytes)
{
    return eq_is_older(q, a, b) || eq_is_older(q, b, a) || eq_is_elsewhere(q, a, abytes, b) || eq_is_elsewhere(q, b, bbytes, a);
}

static EqTerm eq_memory(Eq* q, uint32_t version)
{
    return eq_term(q, EQ_MEM, 1u, 0u, 0u, 0u, version, 0u);
}

static EqTerm eq_store_term(Eq* q, EqTerm mem, EqTerm addr, EqTerm value)
{
    return eq_term(q, EQ_STORE, 1u, addr, value, mem, 0u, eq_flags(q, addr, value) | eq_at(q, mem)->flags);
}

#define BUSTER_EQ_STORES 256u

// The constant part of an address.
static uint64_t eq_constant_part(const Eq* q, EqTerm addr)
{
    while (eq_at(q, addr)->op == EQ_LIN)
    {
        addr = eq_at(q, addr)->b;
    }
    return eq_is_const(q, addr) ? eq_at(q, addr)->imm : 0u;
}

// MEM with VALUE, of 1, 2, 4 or 8 bytes, at ADDR. There is one form for most orders and sizes in which code can make the same
// stores: a store that this one covers goes away, one that covers it gets its bytes, two that make 8 aligned bytes are one,
// and those that don't touch each other are in the order of their addresses' numbers.
static EqTerm eq_store_all(Eq* q, EqTerm mem, EqTerm addr, EqTerm value)
{
    EqTerm above[BUSTER_EQ_STORES];
    int64_t bytes = eq_at(q, value)->width / 8u;
    uint32_t count = 0u;
    bool done = false;
    // The other 4 of 8 aligned bytes, and whether nothing yet has touched them.
    const int64_t other = bytes != 4 ? 0 : (eq_constant_part(q, addr) & 7u) == 0u ? 4 : (eq_constant_part(q, addr) & 7u) == 4u ? -4 : 0;
    bool free = other != 0;
    while (!done && eq_at(q, mem)->op == EQ_STORE && count < BUSTER_EQ_STORES)
    {
        const EqTermNode st = *eq_at(q, mem);
        const int64_t size = eq_at(q, st.b)->width / 8u;
        int64_t away = 0;
        const bool known = eq_distance(q, st.a, addr, &away);
        const bool covered = known && away >= 0 && away + size <= bytes;
        const bool covers = known && !covered && away <= 0 && away + size >= bytes;
        const bool partner = known && free && size == 4 && away == other;
        const bool apart = known ? away >= bytes || away + size <= 0 : eq_apart(q, st.a, (uint32_t)size, addr, (uint32_t)bytes);
        if (covers)
        {
            // Its bytes above and below stay.
            const uint32_t low = 8u * (uint32_t)-away;
            const uint32_t high = low + 8u * (uint32_t)bytes;
            const uint32_t width = 8u * (uint32_t)size;
            value = low != 0u ? eq_cat(q, value, eq_ext(q, st.b, 0u, low)) : value;
            value = high != width ? eq_cat(q, eq_ext(q, st.b, high, width - high), value) : value;
            addr = st.a;
            bytes = size;
            done = true;
            mem = st.c;
        }
        else if (partner)
        {
            value = other > 0 ? eq_cat(q, st.b, value) : eq_cat(q, value, st.b);
            addr = other > 0 ? addr : st.a;
            bytes = 8;
            free = false;
            mem = st.c;
        }
        else
        {
            done = !covered && !(apart && (st.a > addr || free));
            free = free && (known ? covered || away >= (other > 0 ? 8 : 4) || away + size <= (other > 0 ? 0 : -4) : apart);
            if (!done && !covered)
            {
                above[count] = mem;
                count += 1u;
            }
            mem = done ? mem : st.c;
        }
    }
    if (count == BUSTER_EQ_STORES)
    {
        q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
    }
    // The walk may have gone below the place that ADDR's number gives it.
    bool placed = false;
    while (count != 0u || !placed)
    {
        const EqTermNode st = count != 0u ? *eq_at(q, above[count - 1u]) : (EqTermNode){ 0 };
        int64_t away = 0;
        const bool known = count != 0u && !placed && eq_distance(q, st.a, addr, &away);
        const uint32_t size = eq_at(q, st.b)->width / 8u;
        const bool apart = known ? away >= bytes || away + (int64_t)size <= 0 : count != 0u && !placed && eq_apart(q, st.a, size, addr, (uint32_t)bytes);
        if (!placed && !(apart && st.a < addr))
        {
            mem = eq_store_term(q, mem, addr, value);
            placed = true;
        }
        else
        {
            mem = eq_store_term(q, mem, st.a, st.b);
            count -= 1u;
        }
    }
    return mem;
}

// Bytes that a store covers in part, so that they are loaded in two parts.
typedef struct EqSplit EqSplit;
struct EqSplit
{
    EqTerm memory; // without the later stores that don't matter
    EqTerm addr;
    EqTerm above; // the upper part, once it is there
    uint32_t low; // how many bytes the lower one has
};

// The BYTES bytes at ADDR. Leaves out the stores that can't matter, and with LOOSE also those that may not. If a store covers
// them in part, the result is 0 and OUT says how to go on.
static EqTerm eq_load_whole(Eq* q, EqTerm mem, EqTerm addr, uint32_t bytes, EqSplit* out)
{
    EqTerm kept[BUSTER_EQ_STORES];
    uint32_t count = 0u;
    uint32_t split = 0u;
    EqTerm result = 0u;
    bool covered = false;
    while (eq_at(q, mem)->op == EQ_STORE && !covered && split == 0u && count < BUSTER_EQ_STORES)
    {
        const EqTermNode st = *eq_at(q, mem);
        const int64_t size = eq_at(q, st.b)->width / 8u;
        int64_t away = 0;
        const bool known = eq_distance(q, addr, st.a, &away);
        const bool apart = known ? away >= size || away + (int64_t)bytes <= 0 : q->loose || eq_apart(q, addr, bytes, st.a, (uint32_t)size);
        covered = known && away >= 0 && away + (int64_t)bytes <= size;
        if (known && !apart && !covered)
        {
            split = away < 0 ? (uint32_t)-away : (uint32_t)(size - away);
        }
        else if (covered && count == 0u)
        {
            result = eq_ext(q, st.b, 8u * (uint32_t)away, 8u * bytes);
        }
        else if (!apart)
        {
            kept[count] = mem;
            count += 1u;
        }
        mem = covered || split != 0u ? mem : st.c;
    }
    *out = (EqSplit){ .memory = count != 0u ? kept[0] : mem, .addr = addr, .low = split };
    if (split == 0u && result == 0u)
    {
        EqTerm chain = covered ? eq_memory(q, UINT32_MAX) : mem; // under a store of all the bytes, what was there before is gone
        if (count == BUSTER_EQ_STORES)
        {
            q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
        }
        for (uint32_t i = count; i-- != 0u;)
        {
            const EqTermNode st = *eq_at(q, kept[i]);
            chain = eq_store_term(q, chain, st.a, st.b);
        }
        result = eq_term(q, EQ_LOAD, 8u * bytes, addr, chain, 0u, 0u, eq_flags(q, addr, chain));
    }
    return result;
}

// The BYTES bytes at ADDR, at most 8.
static EqTerm eq_load(Eq* q, EqTerm mem, EqTerm addr, uint32_t bytes)
{
    EqSplit splits[8]; // each part has fewer bytes than what it is a part of
    uint32_t count = 0u;
    EqTerm result = 0u;
    while (result == 0u)
    {
        result = eq_load_whole(q, mem, addr, bytes, &splits[count]);
        if (result == 0u)
        {
            mem = splits[count].memory;
            addr = eq_offset(q, addr, splits[count].low);
            bytes -= splits[count].low;
            count += 1u;
        }
        bool next = result == 0u; // whether there is another part to load
        while (!next && count != 0u)
        {
            EqSplit* const s = &splits[count - 1u];
            next = s->above == 0u;
            if (next)
            {
                s->above = result;
                mem = s->memory;
                addr = s->addr;
                bytes = s->low;
            }
            else
            {
                result = eq_cat(q, s->above, result);
                count -= 1u;
            }
        }
        result = next ? 0u : result;
    }
    return result;
}

// MEM with VALUE at ADDR, but without the first and the last bytes that are there already. Code for a bit-field writes back more or
// less of what is around it, and then reads through other pointers. If all other bits of a part are constant, it has one form, too.
static EqTerm eq_store(Eq* q, EqTerm mem, EqTerm addr, EqTerm value)
{
    const uint8_t op = eq_at(q, value)->op;
    const uint32_t bytes = eq_at(q, value)->width / 8u;
    const bool some = op == EQ_AND || op == EQ_OR || op == EQ_XOR || op == EQ_LOAD;
    uint64_t kept = 0u; // the bits that are there already
    uint64_t ones = 0u;
    uint64_t zeros = 0u;
    if (some)
    {
        EqBit is[64];
        memcpy(is, eq_bits(q, eq_load(q, mem, addr, bytes)), 8u * bytes * sizeof(EqBit));
        const EqBit* const will = eq_bits(q, value);
        for (uint32_t i = 0u; i < 8u * bytes; i += 1u)
        {
            kept |= (uint64_t)(will[i] == is[i]) << i;
            ones |= (uint64_t)(will[i] == BUSTER_EQ_TRUE) << i;
            zeros |= (uint64_t)(will[i] == BUSTER_EQ_FALSE) << i;
        }
    }
    uint32_t from = 0u;
    uint32_t end = bytes;
    while (from < end && ((kept >> (8u * from)) & 0xFFu) == 0xFFu)
    {
        from += 1u;
    }
    while (from < end && ((kept >> (8u * end - 8u)) & 0xFFu) == 0xFFu)
    {
        end -= 1u;
    }
    const EqTerm before = mem;
    while (from < end)
    {
        const uint32_t left = end - from;
        const uint32_t size = left >= 8u ? 8u : left >= 4u ? 4u : left >= 2u ? 2u : 1u;
        const uint64_t all = eq_mask(8u * size);
        const EqTerm at = eq_offset(q, addr, from);
        EqTerm part = size == bytes ? value : eq_ext(q, value, 8u * from, 8u * size);
        if (some && (((kept | ones | zeros) >> (8u * from)) & all) == all)
        {
            const EqTerm rest = eq_logic(q, EQ_AND, eq_load(q, before, at, size), eq_const(q, kept >> (8u * from), 8u * size));
            part = eq_logic(q, EQ_OR, rest, eq_const(q, (ones & ~kept) >> (8u * from), 8u * size));
        }
        mem = eq_store_all(q, mem, at, part);
        from += size;
    }
    return mem;
}

// ---------------------------------------------------------------------------
// What a path knows
// ---------------------------------------------------------------------------

#define BUSTER_EQ_FACTS 512u

typedef struct EqFact EqFact;
struct EqFact
{
    uint64_t about[4]; // a bit for each word that it mentions, by the word's number
    EqBit bit;
    uint32_t size;
    uint8_t flags; // of those words
    EqBit exact;   // 2 more than what it is worked out exactly, if that doesn't depend on the case, or 0
    bool asks;     // some words are answers to questions
    bool tells;    // and some are not
    bool plain;    // no word stands for anything else
    bool open;     // what some word stands for depends on the case
};

#define BUSTER_EQ_FIXED 24u

// A term that is one number on a path that was taken for just that number.
typedef struct EqFixed EqFixed;
struct EqFixed
{
    EqTerm term;
    EqTerm value;
};

typedef struct EqPath EqPath;
struct EqPath
{
    uint32_t count;
    uint32_t fixed_count;
    EqFixed fixed[BUSTER_EQ_FIXED];
    EqFact facts[BUSTER_EQ_FACTS];
};

static uint32_t eq_word_of(const Eq* q, EqBit f)
{
    return q->nodes[f >> 1].level & (BUSTER_EQ_WORDS - 1u);
}

// The term that WORD, a word's term, stands for: a sum or a shift, or a byte of memory, a function or a part of a product, if
// that depends on the case. Or 0.
static EqTerm eq_word_stands_for(Eq* q, EqTerm word)
{
    const EqTermNode n = *eq_at(q, word);
    EqTerm result = n.a == EQ_W_CUT ? n.b : 0u;
    if (n.a == EQ_W_BYTE && (eq_at(q, n.b)->open || eq_at(q, n.c)->open))
    {
        result = eq_term(q, EQ_LOAD, 8u, n.c, n.b, 0u, 0u, n.flags);
    }
    else if (n.a == EQ_W_FUNC && n.c == 0u && eq_at(q, n.b)->open)
    {
        result = n.b;
    }
    else if (n.a == EQ_W_FUNC && n.c != 0u && (eq_at(q, n.b)->open || eq_at(q, n.c)->open))
    {
        result = eq_term(q, EQ_LOW, n.width, n.b, n.c, 0u, n.width, n.flags);
    }
    return result;
}

#define BUSTER_EQ_REMADE 8192u // a power of two

// The nodes of a diagram that depend on one variable, for eq_restrict.
typedef struct EqRemade EqRemade;
struct EqRemade
{
    uint32_t list[BUSTER_EQ_REMADE / 2u];
    EqBit made[BUSTER_EQ_REMADE / 2u];
    uint32_t slots[BUSTER_EQ_REMADE]; // 1 more than a place in LIST
    uint32_t count;
};

// The slot of NODE, which has 0 if NODE isn't there.
static uint32_t eq_remade_slot(const EqRemade* r, uint32_t node)
{
    uint32_t at = (node * 2654435761u) >> 19;
    while (r->slots[at] != 0u && r->list[r->slots[at] - 1u] != node)
    {
        at = (at + 1u) & (BUSTER_EQ_REMADE - 1u);
    }
    return at;
}

static int eq_by_node(const void* a, const void* b)
{
    const uint32_t x = *(const uint32_t*)a;
    const uint32_t y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}

// What F is where the variable of LEVEL is VALUE. The nodes down to it are made again, each after those below it, which have
// lower numbers.
static EqBit eq_restrict(Eq* q, EqBit f, uint32_t level, bool value)
{
    static EqRemade r;
    memset(r.slots, 0, sizeof(r.slots));
    r.count = 0u;
    if (q->nodes[f >> 1].level <= level)
    {
        r.list[0] = f >> 1;
        r.slots[eq_remade_slot(&r, f >> 1)] = 1u;
        r.count = 1u;
    }
    for (uint32_t i = 0u; i < r.count && r.count + 2u < BUSTER_EQ_REMADE / 2u; i += 1u)
    {
        const EqNode n = q->nodes[r.list[i]];
        const EqBit below[2] = { n.lo, n.hi };
        for (uint32_t k = 0u; k < 2u && n.level < level; k += 1u)
        {
            const uint32_t slot = eq_remade_slot(&r, below[k] >> 1);
            if (q->nodes[below[k] >> 1].level <= level && r.slots[slot] == 0u)
            {
                r.list[r.count] = below[k] >> 1;
                r.count += 1u;
                r.slots[slot] = r.count;
            }
        }
    }
    q->stop = r.count + 2u >= BUSTER_EQ_REMADE / 2u && q->stop == EQ_GO_ON ? EQ_STOP_NODES : q->stop;
    qsort(r.list, r.count, sizeof(uint32_t), eq_by_node);
    memset(r.slots, 0, sizeof(r.slots));
    for (uint32_t i = 0u; i < r.count && q->stop == EQ_GO_ON; i += 1u)
    {
        const EqNode n = q->nodes[r.list[i]];
        const EqBit below[2] = { n.lo, n.hi };
        EqBit part[2] = { n.lo, n.hi };
        for (uint32_t k = 0u; k < 2u && n.level < level; k += 1u)
        {
            const uint32_t at = r.slots[eq_remade_slot(&r, below[k] >> 1)];
            part[k] = at != 0u ? r.made[at - 1u] ^ (below[k] & 1u) : below[k];
        }
        r.made[i] = n.level == level ? part[value ? 1 : 0] : eq_node(q, n.level, part[0], part[1]);
        r.slots[eq_remade_slot(&r, r.list[i])] = i + 1u;
        q->steps += 1u;
    }
    const uint32_t at = q->stop == EQ_GO_ON ? r.slots[eq_remade_slot(&r, f >> 1)] : 0u;
    return at != 0u ? r.made[at - 1u] ^ (f & 1u) : f;
}

// The level of a variable of F that clang's code left undefined, or 0.
static uint32_t eq_undefined_level(const Eq* q, EqBit f)
{
    static EqBit todo[8192];
    static uint64_t seen[8192];
    static uint64_t stamp;
    uint32_t count = 1u;
    uint32_t found = 0u;
    stamp += UINT64_C(1) << 32;
    todo[0] = f >> 1;
    while (count != 0u && found == 0u)
    {
        count -= 1u;
        const uint32_t node = todo[count];
        const uint32_t slot = (node * 2654435761u) >> 19;
        if (node != 0u && seen[slot] != (stamp | node))
        {
            seen[slot] = stamp | node;
            const EqNode* const n = &q->nodes[node];
            found = (q->word_flags[n->level & (BUSTER_EQ_WORDS - 1u)] & BUSTER_EQ_CLANG_GARBAGE) != 0u ? n->level : 0u;
            todo[count] = n->lo >> 1;
            todo[count + 1u] = n->hi >> 1;
            count += count + 4u < 8192u ? 2u : 0u;
        }
    }
    return found;
}

// Where APART, which says that a bit of clang's and ours differ, holds whatever clang's code left undefined is. Elsewhere ours
// is what clang's may be, too.
static EqBit eq_surely(Eq* q, EqBit apart)
{
    for (uint32_t level = eq_undefined_level(q, apart); level != 0u && q->stop == EQ_GO_ON; level = eq_undefined_level(q, apart))
    {
        const EqBit no = eq_restrict(q, apart, level, false);
        apart = eq_and(q, no, eq_restrict(q, apart, level, true));
    }
    return apart;
}

// Which words the bit F mentions, their flags, and how large its diagram is, counted up to 4096 nodes.
static EqFact eq_fact(Eq* q, EqBit f)
{
    static EqBit todo[8192];
    static uint64_t seen[8192];
    static uint64_t stamp;
    EqFact fact = { .bit = f, .plain = true };
    uint32_t count = 0u;
    stamp += UINT64_C(1) << 32;
    todo[count++] = f >> 1;
    while (count != 0u)
    {
        const uint32_t node = todo[--count];
        const uint32_t slot = (node * 2654435761u) >> 19;
        if (node != 0u && seen[slot] != (stamp | node))
        {
            seen[slot] = stamp | node;
            const EqNode* const n = &q->nodes[node];
            const uint32_t word = eq_word_of(q, node << 1);
            fact.about[(word >> 6) & 3u] |= UINT64_C(1) << (word & 63u);
            fact.flags |= q->word_flags[word];
            const bool asks = eq_question(q, q->word_terms[word]) != 0u;
            fact.asks = fact.asks || asks;
            fact.tells = fact.tells || !asks;
            const EqTermNode n_word = *eq_at(q, q->word_terms[word]);
            const bool byte_or_function = n_word.a == EQ_W_BYTE || n_word.a == EQ_W_FUNC;
            const bool open = (byte_or_function && (eq_at(q, n_word.b)->open || eq_at(q, n_word.c)->open)) || (n_word.a == EQ_W_CUT && !asks && eq_at(q, n_word.b)->open);
            fact.open = fact.open || open;
            fact.plain = fact.plain && !asks && !open && n_word.a != EQ_W_CUT;
            fact.size += 1u;
            if (count + 2u <= sizeof(todo) / sizeof(todo[0]) && fact.size < 4096u)
            {
                todo[count++] = n->lo >> 1;
                todo[count++] = n->hi >> 1;
            }
            else
            {
                memset(fact.about, 0xFF, sizeof(fact.about));
            }
        }
    }
    return fact;
}

// Whether what F is depends on the case.
static bool eq_is_open_bit(Eq* q, EqBit f)
{
    const EqFact fact = eq_fact(q, f);
    return fact.asks || fact.open;
}

static bool eq_shares(const uint64_t* a, const uint64_t* b)
{
    return ((a[0] & b[0]) | (a[1] & b[1]) | (a[2] & b[2]) | (a[3] & b[3])) != 0u;
}

#define BUSTER_EQ_MEET_STEPS UINT64_C(100000)

// C and the path's facts about the same words. 0 if they can't all hold; where that takes more than MOST steps, not 0, and
// GAVE_UP says so. USED, if it isn't NULL, gets which facts these are.
static EqBit eq_meet(Eq* q, const EqPath* path, EqBit c, uint64_t most, bool* used)
{
    static bool own[BUSTER_EQ_FACTS];
    EqFact all = eq_fact(q, c);
    EqBit r = c;
    const uint64_t limit = q->step_limit;
    const uint64_t mine = q->steps + most;
    bool more = r != BUSTER_EQ_FALSE;
    used = used != NULL ? used : own;
    memset(used, 0, path->count * sizeof(bool));
    q->step_limit = mine < limit ? mine : limit;
    while (more && q->stop == EQ_GO_ON)
    {
        uint32_t best = path->count;
        for (uint32_t i = 0u; i < path->count; i += 1u)
        {
            const bool fits = !used[i] && eq_shares(path->facts[i].about, all.about);
            best = fits && (best == path->count || path->facts[i].size < path->facts[best].size) ? i : best;
        }
        more = best != path->count;
        if (more)
        {
            used[best] = true;
            const EqBit next = eq_and(q, r, path->facts[best].bit);
            r = q->stop == EQ_GO_ON ? next : r;
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                all.about[k] |= path->facts[best].about[k];
            }
            more = r != BUSTER_EQ_FALSE;
        }
    }
    q->step_limit = limit;
    // Only the meeting ran out.
    const bool ran_out = q->stop == EQ_STOP_STEPS && q->steps <= limit;
    q->gave_up = q->gave_up || ran_out;
    q->stop = ran_out ? EQ_GO_ON : q->stop;
    return r;
}

// Whether the path says that C holds (1), that it doesn't (0), or neither (2), from its facts alone.
static uint32_t eq_known(const EqPath* path, EqBit c)
{
    uint32_t result = c == BUSTER_EQ_TRUE ? 1u : c == BUSTER_EQ_FALSE ? 0u : 2u;
    for (uint32_t i = 0u; i < path->count && result == 2u; i += 1u)
    {
        result = path->facts[i].bit == c ? 1u : path->facts[i].bit == (c ^ 1u) ? 0u : 2u;
    }
    return result;
}

static void eq_learn(Eq* q, EqPath* path, EqBit c)
{
    if (eq_known(path, c) == 2u)
    {
        if (path->count == BUSTER_EQ_FACTS)
        {
            q->stop = q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
        }
        else
        {
            path->facts[path->count] = eq_fact(q, c);
            path->count += 1u;
        }
    }
}

// ---------------------------------------------------------------------------
// Cases
// ---------------------------------------------------------------------------

#define BUSTER_EQ_MENTIONED 1024u

// Words that conditions mention.
typedef struct EqWords EqWords;
struct EqWords
{
    uint32_t count;
    uint32_t list[BUSTER_EQ_MENTIONED];
};

#define BUSTER_EQ_VISITED 16384u // a power of two

// A set of nodes, and a value for each. Clearing it is a new stamp.
typedef struct EqVisited EqVisited;
struct EqVisited
{
    uint64_t keys[BUSTER_EQ_VISITED];
    EqBit values[BUSTER_EQ_VISITED];
    uint64_t stamp;
    uint32_t count;
};

static void eq_visit_none(EqVisited* v)
{
    v->stamp += UINT64_C(1) << 32;
    v->count = 0u;
}

// Where NODE is in V, or would be. With too many nodes everything ends.
static uint32_t eq_visited_slot(Eq* q, const EqVisited* v, uint32_t node)
{
    uint32_t at = (node * 2654435761u) >> 18;
    while ((v->keys[at] & ~(uint64_t)UINT32_MAX) == v->stamp && v->keys[at] != (v->stamp | node))
    {
        at = (at + 1u) & (BUSTER_EQ_VISITED - 1u);
    }
    if (v->count > BUSTER_EQ_VISITED / 2u)
    {
        q->stop = q->stop == EQ_GO_ON ? EQ_STOP_NODES : q->stop;
    }
    return at;
}

static bool eq_visit(Eq* q, EqVisited* v, uint32_t node, EqBit value)
{
    const uint32_t at = eq_visited_slot(q, v, node);
    const bool fresh = v->keys[at] != (v->stamp | node);
    v->keys[at] = v->stamp | node;
    v->values[at] = value;
    v->count += fresh ? 1u : 0u;
    return fresh;
}

// Adds the words that F mentions to W.
static void eq_add_words(Eq* q, EqBit f, EqWords* w)
{
    static uint32_t todo[2u * BUSTER_EQ_VISITED];
    static EqVisited seen;
    uint32_t count = 0u;
    eq_visit_none(&seen);
    todo[count++] = f >> 1;
    while (count != 0u && q->stop == EQ_GO_ON)
    {
        const uint32_t node = todo[--count];
        if (node != 0u && eq_visit(q, &seen, node, 0u))
        {
            const uint32_t word = eq_word_of(q, node << 1);
            uint32_t i = 0u;
            while (i < w->count && w->list[i] != word)
            {
                i += 1u;
            }
            if (i == BUSTER_EQ_MENTIONED)
            {
                q->stop = EQ_STOP_NODES;
            }
            else if (i == w->count)
            {
                w->list[i] = word;
                w->count += 1u;
            }
            todo[count++] = q->nodes[node].lo >> 1;
            todo[count++] = q->nodes[node].hi >> 1;
        }
    }
}

// F with other functions for its variables: of a word for which the case has bits, these, and with FIXED those that are exact
// in every case.
static EqBit eq_compose(Eq* q, EqBit f, bool fixed)
{
    static uint32_t todo[2u * BUSTER_EQ_VISITED];
    static EqVisited done;
    uint32_t count = 0u;
    eq_visit_none(&done);
    (void)eq_visit(q, &done, 0u, BUSTER_EQ_FALSE);
    todo[count++] = f >> 1;
    while (count != 0u && q->stop == EQ_GO_ON)
    {
        const uint32_t node = todo[count - 1u];
        const EqNode n = q->nodes[node];
        const bool known = done.keys[eq_visited_slot(q, &done, node)] == (done.stamp | node);
        const uint32_t lo = eq_visited_slot(q, &done, n.lo >> 1);
        const uint32_t hi = eq_visited_slot(q, &done, n.hi >> 1);
        const bool has_lo = known || done.keys[lo] == (done.stamp | n.lo >> 1);
        const bool has_hi = known || done.keys[hi] == (done.stamp | n.hi >> 1);
        if (known || count + 2u > sizeof(todo) / sizeof(todo[0]))
        {
            count -= 1u;
        }
        else if (!has_lo || !has_hi)
        {
            todo[count] = has_lo ? n.hi >> 1 : n.lo >> 1;
            count += 1u;
        }
        else
        {
            const uint32_t word = n.level & (BUSTER_EQ_WORDS - 1u);
            const EqTerm stands = fixed ? eq_word_stands_for(q, q->word_terms[word]) : 0u;
            const uint32_t bits = fixed ? eq_at(q, stands)->exact : q->word_in[word] == q->case_number ? q->word_bits[word] : 0u;
            const EqBit v = bits != 0u ? q->bits[bits + eq_bit_of_level(q, n.level)] : eq_node(q, n.level, BUSTER_EQ_FALSE, BUSTER_EQ_TRUE);
            (void)eq_visit(q, &done, node, eq_ite(q, v, done.values[hi] ^ (n.hi & 1u), done.values[lo] ^ (n.lo & 1u)));
            count -= 1u;
        }
    }
    return done.values[eq_visited_slot(q, &done, f >> 1)] ^ (f & 1u);
}

static EqBit eq_expand_static(Eq* q, EqBit f)
{
    return eq_compose(q, f, true);
}

// Puts the terms at the end of TODO that the words of F stand for and whose exact bits aren't there yet, with their PLACES.
// Returns its length.
static uint32_t eq_add_needed(Eq* q, EqBit f, EqTerm* todo, uint8_t* places, uint32_t count)
{
    static EqWords words;
    words.count = 0u;
    eq_add_words(q, f, &words);
    for (uint32_t i = 0u; i < words.count; i += 1u)
    {
        const EqTerm stands = eq_word_stands_for(q, q->word_terms[words.list[i]]);
        const bool missing = stands != 0u && eq_at(q, stands)->exact == 0u;
        q->stop = missing && count == BUSTER_EQ_TODO && q->stop == EQ_GO_ON ? EQ_STOP_TERMS : q->stop;
        if (missing && count < BUSTER_EQ_TODO)
        {
            todo[count] = stands;
            places[count] = (uint8_t)eq_place_of_word(q, words.list[i]);
            count += 1u;
        }
    }
    return count;
}

#define BUSTER_EQ_ANSWERS 1024u
#define BUSTER_EQ_REASONS 8192u

// Some of a case's answers, by their numbers, and whether also what is left of its condition.
typedef struct EqReason EqReason;
struct EqReason
{
    uint64_t of[BUSTER_EQ_ANSWERS / 64u];
    bool rest;
};

// How closely a case is looked at. A difference that is still there is looked at more closely.
enum EqLevel
{
    EQ_OWN_STORES, // loads find what only one side stored, and what both had stored before that is some memory
    EQ_ALL_STORES,
    EQ_ALL_PLACES, // also where a load and a store overlap in an odd way
    EQ_LEVELS,
};

// One case of a condition: an answer to each question that comes up, and what these mean for the values.
typedef struct EqCase EqCase;
struct EqCase
{
    EqPath exact;                      // what the values satisfy then, worked out exactly
    uint32_t why[BUSTER_EQ_FACTS];     // what each of these comes from
    EqFact denied[BUSTER_EQ_FACTS];    // what must not always be so
    uint32_t denied_why[BUSTER_EQ_FACTS];
    uint32_t words[BUSTER_EQ_ANSWERS]; // the answers' words
    bool yes[BUSTER_EQ_ANSWERS];
    EqReason reasons[BUSTER_EQ_REASONS]; // the first one is none
    EqFact groups[BUSTER_EQ_FACTS];      // the facts about the same values together
    uint32_t groups_why[BUSTER_EQ_FACTS];
    uint32_t group_count;
    EqWords words_of; // what the facts and the operands of functions mention
    EqBit rest; // of the condition, with these answers
    uint32_t denied_count;
    uint32_t answer_count;
    uint32_t reason_count;
    enum EqLevel level;
    bool coarse; // something was not worked out because of LEVEL
    bool equal;  // the case can be, but the values don't differ in it
    bool full;   // some table is, so nothing can be said
};

// The reason that both A and B are.
static uint32_t eq_join(EqCase* c, uint32_t a, uint32_t b)
{
    uint32_t result = a == 0u ? b : a;
    if (a != b && a != 0u && b != 0u)
    {
        EqReason* const r = &c->reasons[c->reason_count < BUSTER_EQ_REASONS ? c->reason_count : 0u];
        const EqReason* const x = &c->reasons[a];
        const EqReason* const y = &c->reasons[b];
        bool as_a = true;
        for (uint32_t i = 0u; i < BUSTER_EQ_ANSWERS / 64u; i += 1u)
        {
            r->of[i] = x->of[i] | y->of[i];
            as_a = as_a && r->of[i] == x->of[i];
        }
        r->rest = x->rest || y->rest;
        as_a = as_a && r->rest == x->rest;
        c->full = c->full || c->reason_count == BUSTER_EQ_REASONS;
        result = as_a ? a : c->reason_count;
        c->reason_count += as_a || c->full ? 0u : 1u;
    }
    return result;
}

static uint32_t eq_because(EqCase* c, uint32_t answer)
{
    const uint32_t i = c->reason_count;
    c->full = c->full || i == BUSTER_EQ_REASONS;
    if (!c->full)
    {
        memset(&c->reasons[i], 0, sizeof(EqReason));
        c->reasons[i].of[answer / 64u] = UINT64_C(1) << (answer % 64u);
        c->reason_count += 1u;
    }
    return c->full ? 0u : i;
}

// What F, a condition of questions, is in the case. If there is no answer yet, it is OTHERWISE, where it can be.
static bool eq_decide(const Eq* q, EqCase* c, EqBit f, bool otherwise, uint32_t* why)
{
    while (f > 1u)
    {
        const uint32_t word = eq_word_of(q, f);
        const EqBit lo = q->nodes[f >> 1].lo ^ (f & 1u);
        const EqBit hi = q->nodes[f >> 1].hi ^ (f & 1u);
        uint32_t i = 0u;
        while (i < c->answer_count && c->words[i] != word)
        {
            i += 1u;
        }
        if (i == c->answer_count)
        {
            c->full = c->full || i == BUSTER_EQ_ANSWERS;
            i = c->full ? 0u : i;
            c->words[i] = word;
            c->yes[i] = lo == (otherwise ? BUSTER_EQ_FALSE : BUSTER_EQ_TRUE);
            c->answer_count += c->full ? 0u : 1u;
        }
        *why = eq_join(c, *why, eq_because(c, i));
        f = c->yes[i] ? hi : lo;
    }
    return f == BUSTER_EQ_TRUE;
}

static bool eq_is_resolved(const Eq* q, EqTerm t)
{
    return !eq_at(q, t)->open || q->resolved_in[t] == q->case_number;
}

// T in the case. One that isn't resolved is only asked for once STOP is set, when that no longer matters.
static EqTerm eq_in_case(const Eq* q, EqTerm t)
{
    return eq_at(q, t)->open && q->resolved_in[t] == q->case_number ? q->resolved[t] : t;
}

static uint32_t eq_why_in_case(const Eq* q, EqTerm t)
{
    return eq_at(q, t)->open && q->resolved_in[t] == q->case_number ? q->resolved_why[t] : 0u;
}

// Whether the case has bits for each word of F that stands for something. If not, NEED gets a term to resolve first.
static bool eq_has_words(Eq* q, EqCase* c, EqBit f, uint32_t* why, EqTerm* need)
{
    static EqWords words;
    words.count = 0u;
    eq_add_words(q, f, &words);
    for (uint32_t i = 0u; i < words.count && *need == 0u && q->stop == EQ_GO_ON; i += 1u)
    {
        const uint32_t word = words.list[i];
        const EqTerm term = q->word_terms[word];
        const EqTerm question = eq_question(q, term);
        const EqTerm stands = question != 0u ? 0u : eq_word_stands_for(q, term);
        if (q->word_in[word] != q->case_number && (question != 0u || stands != 0u))
        {
            uint32_t because = 0u;
            if (question != 0u)
            {
                const bool yes = eq_decide(q, c, q->bits[eq_at(q, term)->bits], false, &because);
                q->word_bits[word] = yes ? 2u : 1u;
            }
            else if (!eq_is_resolved(q, stands))
            {
                *need = stands;
            }
            else
            {
                because = eq_why_in_case(q, stands);
                (void)eq_bits_at(q, eq_in_case(q, stands), true, eq_place_of_word(q, word));
                q->word_bits[word] = eq_at(q, eq_in_case(q, stands))->exact;
            }
            q->word_in[word] = *need == 0u ? q->case_number : q->word_in[word];
            q->word_why[word] = (uint16_t)because;
        }
        *why = q->word_in[word] == q->case_number ? eq_join(c, *why, q->word_why[word]) : *why;
    }
    return *need == 0u;
}

#define BUSTER_EQ_ODD 64 // no place
#define BUSTER_EQ_OVERLAP UINT64_C(0xF00000000) // and the store's size: the name of what a load finds there

// The place where a load of BYTES bytes finds a store of SIZE bytes in the case, from -BYTES + 1 to SIZE - 1. It is AWAY, which
// isn't a constant. The places where a whole one is in the other come first. After these it is ODD, or on the last level asks on.
static int64_t eq_find_place(Eq* q, EqCase* c, EqTerm away, int64_t bytes, int64_t size, uint32_t* why)
{
    const int64_t step = bytes < size ? bytes : size;
    const int64_t most = bytes > size ? bytes : size;
    int64_t place = BUSTER_EQ_ODD;
    uint32_t left = (uint32_t)(bytes + size - 1);
    for (int64_t k = 0; k < most && place == BUSTER_EQ_ODD; k += step)
    {
        const int64_t at = bytes <= size ? k : -k;
        left -= 1u;
        place = eq_decide(q, c, eq_ask(q, EQ_IS_EQUAL, away, eq_const(q, (uint64_t)at, 64u)), true, why) ? at : place;
    }
    for (int64_t at = 1 - bytes; at < size && place == BUSTER_EQ_ODD && c->level == EQ_ALL_PLACES; at += 1)
    {
        if ((bytes <= size ? at : -at) < 0 || at % step != 0)
        {
            left -= 1u;
            place = left == 0u || eq_decide(q, c, eq_ask(q, EQ_IS_EQUAL, away, eq_const(q, (uint64_t)at, 64u)), true, why) ? at : place;
        }
    }
    return place;
}

// Has T stand for itself in the case, though it is open.
static EqTerm eq_as_it_is(Eq* q, EqCase* c, EqTerm t)
{
    q->resolved[t] = t;
    q->resolved_in[t] = q->case_number;
    q->resolved_why[t] = 0u;
    c->coarse = true;
    return t;
}

// What the load N finds in the case. NEED gets a term that must be resolved before that, or it is a load after fewer stores.
static EqTerm eq_resolve_load(Eq* q, EqCase* c, const EqTermNode* n, uint32_t* why, EqTerm* need)
{
    const EqTerm addr = eq_in_case(q, n->a);
    const int64_t bytes = n->width / 8;
    EqTerm mem = n->b;
    EqTerm result = 0u;
    *why = eq_join(c, *why, eq_why_in_case(q, n->a));
    while (result == 0u && *need == 0u && eq_at(q, mem)->op == EQ_STORE && q->stop == EQ_GO_ON)
    {
        const EqTermNode st = *eq_at(q, mem);
        const int64_t size = eq_at(q, st.b)->width / 8;
        const bool shared = c->level == EQ_OWN_STORES && st.sides == 3u;
        *need = shared || eq_is_resolved(q, st.a) ? 0u : st.a;
        if (shared)
        {
            result = eq_as_it_is(q, c, eq_term(q, EQ_LOAD, n->width, addr, mem, 0u, 0u, eq_flags(q, addr, mem)));
        }
        else if (*need == 0u)
        {
            const EqTerm away = eq_sub(q, addr, eq_in_case(q, st.a));
            int64_t place = (int64_t)eq_at(q, away)->imm;
            bool apart = false;
            *why = eq_join(c, *why, eq_why_in_case(q, st.a));
            if (eq_is_const(q, away))
            {
                apart = place >= size || place + bytes <= 0;
            }
            else if (q->loose || eq_apart(q, addr, (uint32_t)bytes, eq_in_case(q, st.a), (uint32_t)size))
            {
                apart = true;
            }
            else
            {
                const EqTerm end = eq_offset(q, away, (uint64_t)bytes - 1u);
                apart = !eq_decide(q, c, eq_ask(q, EQ_IS_BELOW, end, eq_const(q, (uint64_t)(size + bytes - 1), 64u)), false, why);
                place = apart ? 0 : eq_find_place(q, c, away, bytes, size, why);
            }
            if (!apart && place == BUSTER_EQ_ODD)
            {
                // Some function of how far away it is, of the bytes stored and of those before that.
                const EqTerm before = eq_load(q, st.c, addr, (uint32_t)bytes);
                result = eq_as_it_is(q, c, eq_func(q, n->width, BUSTER_EQ_OVERLAP + (uint64_t)size, away, st.b, before));
            }
            else if (!apart && place >= 0 && place + bytes <= size)
            {
                result = eq_ext(q, st.b, 8u * (uint32_t)place, n->width);
            }
            else if (!apart)
            {
                // Piece by piece, each a power of two long: from the store what it has, and from before it the rest.
                for (int64_t i = 0; i < bytes;)
                {
                    const bool inside = place + i >= 0 && place + i < size;
                    const int64_t until = place + i < 0 && -place < bytes ? -place : inside && size - place < bytes ? size - place : bytes;
                    int64_t length = 8;
                    while (length > until - i || i % length != 0)
                    {
                        length /= 2;
                    }
                    const EqTerm piece = inside ? eq_ext(q, st.b, 8u * (uint32_t)(place + i), 8u * (uint32_t)length) : eq_load(q, st.c, eq_offset(q, addr, (uint64_t)i), (uint32_t)length);
                    result = result == 0u ? piece : eq_cat(q, piece, result);
                    i += length;
                }
            }
            mem = st.c;
        }
    }
    if (result == 0u && *need == 0u)
    {
        result = eq_load(q, mem, addr, (uint32_t)bytes);
    }
    else if (*need == 0u && !eq_is_resolved(q, result))
    {
        *need = result;
    }
    return result;
}

// T, which is open, made of what its operands are in the case. NEED gets one that must be resolved before that.
static EqTerm eq_resolve_step(Eq* q, EqCase* c, EqTerm t, uint32_t* why, EqTerm* need)
{
    const EqTermNode n = *eq_at(q, t);
    const EqTerm parts[3] = { n.a, n.op == EQ_LOAD ? 0u : n.b, n.op == EQ_FUNC ? n.c : 0u };
    EqTerm result = 0u;
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        *need = *need == 0u && !eq_is_resolved(q, parts[i]) ? parts[i] : *need;
    }
    if (*need == 0u && n.op == EQ_ITE)
    {
        (void)eq_has_words(q, c, n.c, why, need);
    }
    if (*need == 0u && n.op == EQ_LOAD)
    {
        result = eq_resolve_load(q, c, &n, why, need);
        if (*need == 0u)
        {
            *why = eq_join(c, *why, eq_why_in_case(q, result));
            result = eq_in_case(q, result);
        }
    }
    else if (*need == 0u)
    {
        const EqTerm a = eq_in_case(q, n.a);
        const EqTerm b = eq_in_case(q, n.b);
        *why = eq_join(c, *why, eq_join(c, eq_why_in_case(q, n.a), eq_join(c, eq_why_in_case(q, n.b), eq_why_in_case(q, parts[2]))));
        switch (n.op)
        {
            case EQ_LIN: result = eq_lin(q, a, n.imm, b, 1u, 0u); break;
            case EQ_AND:
            case EQ_OR:
            case EQ_XOR: result = eq_logic(q, n.op, a, b); break;
            case EQ_EXT: result = eq_ext(q, a, (uint32_t)n.imm, n.width); break;
            case EQ_ZEXT: result = eq_zext(q, a, n.width); break;
            case EQ_SEXT: result = eq_sext(q, a, n.width); break;
            case EQ_CAT: result = eq_cat(q, a, b); break;
            case EQ_ITE: result = eq_choose(q, eq_compose(q, n.c, false), a, b); break;
            case EQ_FUNC: result = eq_func(q, n.width, n.imm, a, b, eq_in_case(q, n.c)); break;
            case EQ_LOW: result = eq_mul(q, a, b); break;
            default: result = eq_shift(q, n.op, a, b); break;
        }
    }
    return result;
}

// T in the case, with no load after stores and no question in it.
static EqTerm eq_resolve(Eq* q, EqCase* c, EqTerm t)
{
    static EqTerm todo[BUSTER_EQ_TODO];
    uint32_t count = 1u;
    todo[0] = t;
    while (count != 0u && q->stop == EQ_GO_ON && !c->full)
    {
        const EqTerm at = todo[count - 1u];
        if (eq_is_resolved(q, at))
        {
            count -= 1u;
        }
        else
        {
            EqTerm need = 0u;
            uint32_t why = 0u;
            const EqTerm result = eq_resolve_step(q, c, at, &why, &need);
            if (need == 0u)
            {
                if (eq_at(q, result)->open && result != at)
                {
                    (void)eq_as_it_is(q, c, result);
                }
                q->resolved[at] = result;
                q->resolved_in[at] = q->case_number;
                q->resolved_why[at] = (uint16_t)why;
                count -= 1u;
            }
            else
            {
                q->stop = count == BUSTER_EQ_TODO ? EQ_STOP_TERMS : q->stop;
                todo[count < BUSTER_EQ_TODO ? count : 0u] = need;
                count += 1u;
            }
        }
    }
    // Where something is full, the term is not used.
    return eq_is_resolved(q, t) ? eq_in_case(q, t) : eq_const(q, 0u, eq_at(q, t)->width);
}

// F in the case, worked out exactly.
static EqBit eq_expand(Eq* q, EqCase* c, EqBit f, uint32_t* why)
{
    EqTerm need = 0u;
    bool ready = false;
    while (!ready && q->stop == EQ_GO_ON && !c->full)
    {
        need = 0u;
        ready = eq_has_words(q, c, f, why, &need);
        if (!ready)
        {
            (void)eq_resolve(q, c, need);
        }
    }
    return ready ? eq_compose(q, f, false) : BUSTER_EQ_TRUE;
}

// What WHAT says of A and B in the case.
static EqBit eq_meaning(Eq* q, EqCase* c, uint32_t what, EqTerm a, EqTerm b, uint32_t* why)
{
    EqTerm x = eq_resolve(q, c, a);
    *why = eq_join(c, *why, eq_why_in_case(q, a));
    EqTerm y = eq_resolve(q, c, b);
    *why = eq_join(c, *why, eq_why_in_case(q, b));
    if (what == EQ_IS_EQUAL)
    {
        eq_cancel(q, &x, &y);
    }
    (void)eq_exact_bits(q, x);
    (void)eq_exact_bits(q, y);
    return eq_compare_bits(q, what, eq_at(q, x)->width, &q->bits[eq_at(q, x)->exact], &q->bits[eq_at(q, y)->exact]);
}

// Adds FACT to what holds in the case. Returns whether it can.
static bool eq_add_to_case(Eq* q, EqCase* c, EqBit fact, uint32_t why)
{
    const uint32_t i = c->exact.count;
    c->full = c->full || i == BUSTER_EQ_FACTS;
    if (fact != BUSTER_EQ_TRUE && !c->full)
    {
        c->exact.facts[i] = eq_fact(q, fact);
        c->why[i] = why;
        c->exact.count += 1u;
    }
    return fact != BUSTER_EQ_FALSE;
}

enum EqAnswer
{
    EQ_CAN,
    EQ_CAN_NOT,
    EQ_MAY, // it took too long to find out
};

// Whether the sum T can have any value whatever the facts of the case are: a part of it, taken once, has only words that no
// fact mentions.
static bool eq_is_free(Eq* q, const EqCase* c, EqTerm t)
{
    bool is_free = false;
    for (EqTerm at = t; at != 0u && !is_free;)
    {
        const EqTermNode n = *eq_at(q, at);
        const EqTerm part = n.op == EQ_LIN ? n.a : at;
        const EqTermNode p = *eq_at(q, part);
        const bool once = n.op != EQ_LIN || (n.imm & 1u) != 0u;
        if (once && (p.op == EQ_WORD || p.op == EQ_LOAD) && p.width == n.width)
        {
            uint64_t about[4] = { 0u, 0u, 0u, 0u };
            const EqBit* const bits = eq_exact_bits(q, part);
            for (uint32_t i = 0u; i < n.width; i += 8u)
            {
                const uint32_t word = eq_word_of(q, bits[i]);
                about[(word >> 6) & 3u] |= UINT64_C(1) << (word & 63u);
            }
            is_free = true;
            for (uint32_t i = 0u; i < c->exact.count && is_free; i += 1u)
            {
                is_free = !eq_shares(about, c->exact.facts[i].about);
            }
        }
        at = n.op == EQ_LIN ? n.b : 0u;
    }
    return is_free;
}

// Works out what the answers from DONE on mean, and those that come up by that. WHY gets the reason if they can't be. What must
// not be so waits for the LAST time, when all facts are there.
static bool eq_add_answers(Eq* q, EqCase* c, uint32_t* done, bool last, uint32_t* why)
{
    bool can = true;
    for (; *done < c->answer_count && can && q->stop == EQ_GO_ON && !c->full; *done += 1u)
    {
        const EqTerm question = eq_question(q, q->word_terms[c->words[*done]]);
        const EqTermNode n = *eq_at(q, question);
        const bool fixed = !eq_at(q, n.a)->open && !eq_at(q, n.b)->open;
        const bool yes = c->yes[*done];
        uint32_t because = eq_because(c, *done);
        // That two unknown things are not equal, or not close, says little. It is enough if they can be so.
        const bool weak = !yes && (n.imm == EQ_IS_EQUAL || (n.imm == EQ_IS_BELOW && eq_is_const(q, n.b)));
        const bool idle = weak && last && eq_is_free(q, c, eq_sub(q, eq_resolve(q, c, n.a), eq_resolve(q, c, n.b)));
        const bool wait = weak && !last;
        const EqBit meaning = idle || wait ? BUSTER_EQ_FALSE : fixed && n.exact != 0u ? n.exact - 2u : eq_meaning(q, c, (uint32_t)n.imm, n.a, n.b, &because);
        q->terms[question].exact = fixed && !idle && !wait ? meaning + 2u : q->terms[question].exact;
        if (!weak && !last)
        {
            can = eq_add_to_case(q, c, meaning ^ (yes ? 0u : 1u), because);
        }
        else if (weak && meaning != BUSTER_EQ_FALSE)
        {
            const uint32_t i = c->denied_count;
            c->full = c->full || i == BUSTER_EQ_FACTS;
            c->denied[c->full ? 0u : i] = eq_fact(q, meaning);
            c->denied_why[c->full ? 0u : i] = because;
            c->denied_count += c->full ? 0u : 1u;
            can = meaning != BUSTER_EQ_TRUE;
        }
        *why = can ? *why : because;
    }
    return can;
}

#define BUSTER_EQ_CASE_STEPS UINT64_C(50000)

static uint32_t eq_join_used(EqCase* c, const bool* used, uint32_t why)
{
    for (uint32_t i = 0u; i < c->exact.count; i += 1u)
    {
        why = used[i] ? eq_join(c, why, c->why[i]) : why;
    }
    return why;
}

// Whether the facts of the case can hold together, those about the same values at a time.
static bool eq_facts_agree(Eq* q, EqCase* c, uint32_t* why)
{
    static bool used[BUSTER_EQ_FACTS];
    static bool done[BUSTER_EQ_FACTS];
    bool agree = true;
    c->group_count = 0u;
    memset(done, 0, sizeof(done));
    for (uint32_t i = 0u; i < c->exact.count && agree && q->stop == EQ_GO_ON; i += 1u)
    {
        if (!done[i])
        {
            const EqBit all = eq_meet(q, &c->exact, c->exact.facts[i].bit, BUSTER_EQ_CASE_STEPS, used);
            used[i] = true;
            agree = all != BUSTER_EQ_FALSE;
            c->groups[c->group_count] = eq_fact(q, all);
            c->groups_why[c->group_count] = eq_join_used(c, used, 0u);
            *why = agree ? *why : c->groups_why[c->group_count];
            c->group_count += 1u;
            for (uint32_t k = 0u; k < c->exact.count; k += 1u)
            {
                done[k] = done[k] || used[k];
            }
        }
    }
    return agree;
}

// Whether F can hold with the facts of the case about the same values. WHY gets what these come from.
static bool eq_agrees(Eq* q, EqCase* c, EqBit f, uint64_t most, uint32_t* why)
{
    const EqFact fact = eq_fact(q, f);
    const uint64_t limit = q->step_limit;
    const uint64_t mine = q->steps + most;
    EqBit r = f;
    q->step_limit = mine < limit ? mine : limit;
    for (uint32_t i = 0u; i < c->group_count && r != BUSTER_EQ_FALSE && q->stop == EQ_GO_ON; i += 1u)
    {
        if (eq_shares(fact.about, c->groups[i].about))
        {
            const EqBit next = eq_and(q, r, c->groups[i].bit);
            r = q->stop == EQ_GO_ON ? next : r;
            *why = eq_join(c, *why, c->groups_why[i]);
        }
    }
    const bool ran_out = q->stop == EQ_STOP_STEPS && q->steps <= limit;
    q->step_limit = limit;
    q->gave_up = q->gave_up || ran_out;
    q->stop = ran_out ? EQ_GO_ON : q->stop;
    return r != BUSTER_EQ_FALSE;
}

// Whether the values can be such that nothing of what is denied is so, one thing at a time.
static bool eq_denials_agree(Eq* q, EqCase* c, uint32_t* why)
{
    bool agree = true;
    for (uint32_t i = 0u; i < c->denied_count && agree && q->stop == EQ_GO_ON; i += 1u)
    {
        uint32_t because = c->denied_why[i];
        agree = eq_agrees(q, c, eq_not(c->denied[i].bit), BUSTER_EQ_CASE_STEPS, &because);
        *why = agree ? *why : because;
    }
    return agree;
}

#define BUSTER_EQ_SAME_STEPS UINT64_C(10000)

// Whether A and B are equal in the case. WHY gets the reasons.
static bool eq_equal_in(Eq* q, EqCase* c, EqTerm a, EqTerm b, uint32_t* why)
{
    bool equal = a == b;
    if (!equal && a != 0u && b != 0u && eq_at(q, a)->width == eq_at(q, b)->width)
    {
        const EqBit same = eq_meaning(q, c, EQ_IS_EQUAL, a, b, why);
        equal = same == BUSTER_EQ_TRUE || (same != BUSTER_EQ_FALSE && !eq_agrees(q, c, eq_not(same), BUSTER_EQ_SAME_STEPS, why));
        if (!equal && same != BUSTER_EQ_FALSE)
        {
            eq_add_words(q, same, &c->words_of); // functions in the operands may be equal first
        }
    }
    return equal;
}

// Whether the words S and T are the same function of operands that are equal in the case: a byte of one memory at one address,
// a product, or a function by name.
static bool eq_same_function(Eq* q, EqCase* c, EqTerm s, EqTerm t, uint32_t* why)
{
    const EqTermNode x = *eq_at(q, s);
    const EqTermNode y = *eq_at(q, t);
    const bool alike = x.a == y.a && x.width == y.width;
    bool same = false;
    if (alike && x.a == EQ_W_BYTE)
    {
        same = x.b == y.b && eq_equal_in(q, c, x.c, y.c, why);
    }
    else if (alike && x.a == EQ_W_FUNC && x.c == 0u && y.c == 0u)
    {
        const EqTermNode f = *eq_at(q, x.b);
        const EqTermNode g = *eq_at(q, y.b);
        same = f.imm == g.imm && eq_equal_in(q, c, f.a, g.a, why) && eq_equal_in(q, c, f.b, g.b, why) && eq_equal_in(q, c, f.c, g.c, why);
    }
    else if (alike && x.a == EQ_W_FUNC && x.c != 0u && y.c != 0u)
    {
        same = eq_equal_in(q, c, x.b, y.b, why) && eq_equal_in(q, c, x.c, y.c, why);
        same = same || (eq_equal_in(q, c, x.b, y.c, why) && eq_equal_in(q, c, x.c, y.b, why));
    }
    return same;
}

#define BUSTER_EQ_PAIRED 160u // of more words, no pairs are looked at

// Adds to the case that words are equal which are the same function of equal operands. Returns how many pairs are that were not
// known to be.
static uint32_t eq_add_same(Eq* q, EqCase* c)
{
    EqWords* const words_of = &c->words_of;
    uint32_t added = 0u;
    for (uint32_t i = 0u; i < c->exact.count; i += 1u)
    {
        eq_add_words(q, c->exact.facts[i].bit, words_of);
    }
    // Each with all before it, since the list may grow on the way.
    for (uint32_t k = 1u; k < words_of->count && words_of->count <= BUSTER_EQ_PAIRED && q->stop == EQ_GO_ON; k += 1u)
    {
        const EqTerm t = q->word_terms[words_of->list[k]];
        const uint32_t kind = eq_at(q, t)->a;
        for (uint32_t i = 0u; i < k && q->stop == EQ_GO_ON && !c->full && (kind == EQ_W_BYTE || kind == EQ_W_FUNC); i += 1u)
        {
            const EqTerm s = q->word_terms[words_of->list[i]];
            const bool likely = q->word_places[words_of->list[i]] == q->word_places[words_of->list[k]]; // the same bytes of two values
            uint32_t why = 0u;
            if (likely && eq_same_function(q, c, s, t, &why))
            {
                const EqBit same = eq_bits_equal(q, eq_at(q, s)->width, &q->bits[eq_at(q, s)->bits], &q->bits[eq_at(q, t)->bits]);
                if (eq_known(&c->exact, same) == 2u)
                {
                    (void)eq_add_to_case(q, c, same, why);
                    added += 1u;
                }
            }
        }
    }
    return added;
}

// Whether the values THEIRS and OURS differ in the case in more than what clang's code leaves undefined there.
static bool eq_values_differ(Eq* q, EqCase* c, EqTerm theirs, EqTerm ours, uint32_t* why)
{
    EqTerm x = eq_resolve(q, c, theirs);
    EqTerm y = eq_resolve(q, c, ours);
    bool differ = false;
    *why = eq_join(c, eq_why_in_case(q, theirs), eq_why_in_case(q, ours));
    if (x != y && q->stop == EQ_GO_ON)
    {
        const uint32_t width = eq_at(q, x)->width;
        if (eq_flags(q, x, y) == 0u)
        {
            eq_cancel(q, &x, &y);
        }
        (void)eq_exact_bits(q, x);
        (void)eq_exact_bits(q, y);
        for (uint32_t i = 0u; i < width && !differ; i += 1u)
        {
            const EqBit apart = eq_xor(q, q->bits[eq_at(q, x)->exact + i], q->bits[eq_at(q, y)->exact + i]);
            differ = ((eq_flags(q, x, x) & BUSTER_EQ_CLANG_GARBAGE) != 0u ? eq_surely(q, apart) : apart) != BUSTER_EQ_FALSE;
        }
    }
    return differ;
}

// Whether the case can be, and the values differ in it if there are any. If not, WHY gets the reason.
static enum EqAnswer eq_check_case(Eq* q, EqPath* path, EqCase* c, EqTerm theirs, EqTerm ours, uint32_t* why)
{
    uint32_t done = 0u;
    uint32_t rest = 1u; // the reason that is the rest of the condition
    bool can = theirs == 0u || eq_values_differ(q, c, theirs, ours, why);
    c->equal = !can;
    if (can)
    {
        const EqBit left = eq_expand(q, c, c->rest, &rest);
        // The bit of clang's that differs may be undefined here.
        const EqBit surely = theirs != 0u && (eq_flags(q, theirs, theirs) & BUSTER_EQ_CLANG_GARBAGE) != 0u ? eq_surely(q, left) : left;
        c->equal = surely == BUSTER_EQ_FALSE && left != BUSTER_EQ_FALSE;
        can = eq_add_to_case(q, c, surely, rest);
        *why = can ? *why : rest;
    }
    for (uint32_t i = 0u; i < path->count && can && q->stop == EQ_GO_ON && !c->full; i += 1u)
    {
        EqFact* const f = &path->facts[i];
        if (f->tells)
        {
            uint32_t because = 0u;
            const EqBit fact = f->plain ? f->bit : f->exact != 0u ? f->exact - 2u : eq_expand(q, c, f->bit, &because);
            f->exact = f->plain || because != 0u ? f->exact : fact + 2u;
            can = eq_add_to_case(q, c, fact, because);
            *why = can ? *why : because;
        }
    }
    bool more = can;
    while (more && q->stop == EQ_GO_ON && !c->full)
    {
        can = eq_add_answers(q, c, &done, false, why) && eq_facts_agree(q, c, why);
        more = can && (eq_add_same(q, c) != 0u || done < c->answer_count);
    }
    done = 0u;
    can = can && eq_add_answers(q, c, &done, true, why) && eq_denials_agree(q, c, why);
    return !can && !c->full && q->stop == EQ_GO_ON ? EQ_CAN_NOT : c->full || q->gave_up ? EQ_MAY : EQ_CAN;
}

#define BUSTER_EQ_CASES 300u
#define BUSTER_EQ_HOLD_STEPS UINT64_C(600000)

// Starts a case of LEVEL in which R holds, with an answer to each question of R: no where it can be.
static void eq_start_case(Eq* q, EqCase* c, EqBit r, enum EqLevel level)
{
    q->case_number += 1u;
    q->gave_up = false;
    c->exact.count = 0u;
    c->denied_count = 0u;
    c->group_count = 0u;
    c->words_of.count = 0u;
    c->answer_count = 0u;
    c->reason_count = 2u;
    c->level = level;
    c->full = false;
    c->coarse = false;
    c->equal = false;
    memset(c->reasons, 0, 2u * sizeof(EqReason));
    c->reasons[1].rest = true;
    while (r > 1u && eq_question(q, q->word_terms[eq_word_of(q, r)]) != 0u)
    {
        const EqBit lo = q->nodes[r >> 1].lo ^ (r & 1u);
        const EqBit hi = q->nodes[r >> 1].hi ^ (r & 1u);
        c->full = c->full || c->answer_count == BUSTER_EQ_ANSWERS;
        c->words[c->full ? 0u : c->answer_count] = eq_word_of(q, r);
        c->yes[c->full ? 0u : c->answer_count] = lo == BUSTER_EQ_FALSE;
        c->answer_count += c->full ? 0u : 1u;
        r = lo == BUSTER_EQ_FALSE ? hi : lo;
    }
    c->rest = r;
}

// The condition that the answers of the reason WHY are given, or all if it is NULL, and the rest of the case's condition holds
// if that is part of it.
static EqBit eq_condition_of(Eq* q, const EqCase* c, const EqReason* why)
{
    EqBit all = why == NULL || why->rest ? c->rest : BUSTER_EQ_TRUE;
    for (uint32_t i = c->answer_count; i-- != 0u;)
    {
        const EqBit answer = q->bits[eq_at(q, q->word_terms[c->words[i]])->bits] ^ (c->yes[i] ? 0u : 1u);
        all = why == NULL || (why->of[i / 64u] >> (i % 64u) & 1u) != 0u ? eq_and(q, all, answer) : all;
    }
    return all;
}

// The facts of PATH that are about questions alone, and R.
static EqBit eq_with_answers(Eq* q, const EqPath* path, EqBit r)
{
    for (uint32_t i = 0u; i < path->count && r != BUSTER_EQ_FALSE && q->stop == EQ_GO_ON; i += 1u)
    {
        r = path->facts[i].asks && !path->facts[i].tells ? eq_and(q, r, path->facts[i].bit) : r;
    }
    return r;
}

// In tests/compiler/equiv_example.c.
static bool eq_show(Eq* q, const EqPath* path, const EqCase* c, EqBit apart, EqTerm theirs, EqTerm ours);

// Whether APART can hold with all that PATH says, working things out exactly in one case after another. It can if there is an
// example. PATH learns which cases can't be. If APART says that a bit of two values differs, these are THEIRS and OURS. They
// don't differ where clang's is undefined. UNEQUAL then learns in which cases they may differ at all, for the next bit of the
// same two.
static enum EqAnswer eq_can_hold(Eq* q, EqPath* path, EqPath* unequal, EqBit apart, EqTerm theirs, EqTerm ours)
{
    static EqCase c;
    EqBit wanted[EQ_LEVELS] = { apart };        // what a case of each level must have
    EqBit found[EQ_LEVELS] = { BUSTER_EQ_TRUE }; // and the case that the next level looks at more closely
    enum EqAnswer result = EQ_MAY;
    uint32_t level = 0u;
    const uint64_t from = q->steps;
    const uint8_t side = q->side;
    bool more = true;
    q->side = 0u;
    q->unshown = false;
    for (uint32_t tries = 0u; tries < BUSTER_EQ_CASES && more && q->stop == EQ_GO_ON && q->steps - from < BUSTER_EQ_HOLD_STEPS; tries += 1u)
    {
        EqBit r = eq_with_answers(q, path, wanted[level]);
        r = unequal != NULL ? eq_with_answers(q, unequal, r) : r;
        if (r == BUSTER_EQ_FALSE && level == 0u)
        {
            result = EQ_CAN_NOT;
            more = false;
        }
        else if (r == BUSTER_EQ_FALSE)
        {
            // What the level above found is no case.
            level -= 1u;
            wanted[level] = eq_and(q, wanted[level], eq_not(found[level]));
        }
        else
        {
            uint32_t why = 0u;
            eq_start_case(q, &c, r, (enum EqLevel)level);
            const enum EqAnswer can = eq_check_case(q, path, &c, theirs, ours, &why);
            if (can == EQ_CAN_NOT && why == 0u)
            {
                result = EQ_CAN_NOT;
                more = false;
            }
            else if (can == EQ_CAN_NOT)
            {
                const EqBit no = eq_not(eq_condition_of(q, &c, &c.reasons[why]));
                wanted[level] = eq_and(q, wanted[level], no);
                if (!c.reasons[why].rest)
                {
                    eq_learn(q, c.equal ? unequal : path, no);
                }
            }
            else if (can == EQ_CAN && c.coarse && level + 1u < EQ_LEVELS)
            {
                found[level] = eq_condition_of(q, &c, NULL);
                level += 1u;
                wanted[level] = found[level - 1u];
            }
            else
            {
                // An example of values that clang's code left undefined must show the bit that they don't decide.
                const bool undefined = theirs != 0u && (eq_flags(q, theirs, theirs) & BUSTER_EQ_CLANG_GARBAGE) != 0u;
                q->unshown = can == EQ_CAN && !eq_show(q, path, &c, undefined ? eq_surely(q, apart) : apart, undefined ? 0u : theirs, undefined ? 0u : ours);
                result = q->unshown ? EQ_MAY : can;
                more = false;
            }
        }
    }
    q->side = side;
    return q->stop == EQ_GO_ON ? result : EQ_MAY;
}

// ---------------------------------------------------------------------------

static void eq_open(Eq* q)
{
    memset(q, 0, sizeof(*q));
    q->nodes = (EqNode*)malloc((size_t)BUSTER_EQ_NODES * sizeof(EqNode));
    q->memos = (EqMemo*)calloc(BUSTER_EQ_CACHE, sizeof(EqMemo));
    q->frames = (EqFrame*)malloc((size_t)(BUSTER_EQ_DEPTH + 1u) * sizeof(EqFrame));
    q->terms = (EqTermNode*)malloc((size_t)BUSTER_EQ_TERMS * sizeof(EqTermNode));
    q->bits = (EqBit*)malloc((size_t)(BUSTER_EQ_BIT_SLOTS + 64u) * sizeof(EqBit));
    q->word_flags = (uint8_t*)malloc(BUSTER_EQ_WORDS);
    q->word_terms = (EqTerm*)malloc(BUSTER_EQ_WORDS * sizeof(EqTerm));
    q->word_places = (uint16_t*)malloc(BUSTER_EQ_WORDS * sizeof(uint16_t));
    q->word_chooses = (uint8_t*)malloc(BUSTER_EQ_WORDS);
    q->chooses = (EqTerm*)malloc(BUSTER_EQ_WORDS * sizeof(EqTerm));
    q->word_bits = (uint32_t*)malloc(BUSTER_EQ_WORDS * sizeof(uint32_t));
    q->word_in = (uint32_t*)calloc(BUSTER_EQ_WORDS, sizeof(uint32_t));
    q->word_why = (uint16_t*)malloc(BUSTER_EQ_WORDS * sizeof(uint16_t));
    q->elsewhere = (EqElsewhere*)calloc(BUSTER_EQ_ELSEWHERE, sizeof(EqElsewhere));
    q->resolved = (EqTerm*)malloc(BUSTER_EQ_TERMS * sizeof(EqTerm));
    q->resolved_in = (uint32_t*)calloc(BUSTER_EQ_TERMS, sizeof(uint32_t));
    q->resolved_why = (uint16_t*)malloc(BUSTER_EQ_TERMS * sizeof(uint16_t));
    q->node_mask = BUSTER_EQ_FIRST_TABLE - 1u;
    q->term_mask = BUSTER_EQ_FIRST_TABLE - 1u;
    q->node_table = eq_table_grow(NULL, &q->node_mask, 1u);
    q->term_table = eq_table_grow(NULL, &q->term_mask, 1u);
    const bool tables = q->nodes != NULL && q->memos != NULL && q->frames != NULL && q->terms != NULL && q->bits != NULL;
    const bool words = q->word_flags != NULL && q->word_terms != NULL && q->word_places != NULL && q->word_chooses != NULL && q->chooses != NULL && q->word_bits != NULL && q->word_in != NULL && q->word_why != NULL && q->elsewhere != NULL;
    if (!tables || !words || q->resolved == NULL || q->resolved_in == NULL || q->resolved_why == NULL)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
}

// Forgets everything, for another comparison.
static void eq_reset(Eq* q, uint32_t node_limit, uint64_t step_limit)
{
    const uint32_t first = BUSTER_EQ_FIRST_TABLE - 1u;
    if (q->node_mask != first)
    {
        q->node_mask = first;
        q->node_table = eq_table_grow(q->node_table, &q->node_mask, 1u);
    }
    else
    {
        memset(q->node_table, 0, ((size_t)q->node_mask + 1u) * sizeof(uint32_t));
    }
    if (q->term_mask != first)
    {
        q->term_mask = first;
        q->term_table = eq_table_grow(q->term_table, &q->term_mask, 1u);
    }
    else
    {
        memset(q->term_table, 0, ((size_t)q->term_mask + 1u) * sizeof(uint32_t));
    }
    q->run += 1u;
    if (q->run >= UINT32_C(1) << 29)
    {
        memset(q->memos, 0, (size_t)BUSTER_EQ_CACHE * sizeof(EqMemo));
        q->run = 1u;
    }
    q->nodes[0] = (EqNode){ .level = UINT32_MAX };
    q->node_count = 1u;
    q->terms[0] = (EqTermNode){ 0 };
    q->term_count = 1u;
    q->bits[1] = BUSTER_EQ_FALSE;
    q->bits[2] = BUSTER_EQ_TRUE;
    q->bit_count = 3u;
    q->word_count = 0u;
    q->steps = 0u;
    q->step_limit = step_limit;
    q->node_limit = node_limit < BUSTER_EQ_NODES ? node_limit : BUSTER_EQ_NODES;
    q->stop = EQ_GO_ON;
    q->gave_up = false;
}
