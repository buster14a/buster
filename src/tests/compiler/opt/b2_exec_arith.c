// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operations on vectors from shl.w on for wf_opt_b2_test --exec (#6125): conversions, shifts by lane, minima and maxima, permutes, and the fused
// ones and permutes of two tables, which write over one of three operands. Each at every length that x86-64-v3 or v4 has it at, with operands
// that live on or die, are the same, constants, in slots or a loop's. Those with three have each as a loop's variable too, and four of them every
// choice of the operands that live on and of the constants. Then division, a shift under a mask, and random functions with lanes of all sizes.
//
// tests/compiler/opt/ir_arith.c shows that the interpreters do what the operations mean. Here the machine operations and the native code have to
// do the same, so their operands are chosen to tell one instruction from another. tests/compiler/opt/b2_exec_cases.c
// includes this file.

#include "vec_division.c"

// What the blocks of @arith_in hold: for each kind of lanes three operands of four blocks of 64 bytes, of which two parameters choose one.
enum B2xArithLanes
{
    B2X_LANES_F32,
    B2X_LANES_F64,
    B2X_LANES_INT,
    B2X_LANES_COUNT_W, // small integers in the second operand: a shift's
    B2X_LANES_COUNT_D,
    B2X_LANES_COUNT_Q,
    B2X_LANES_KINDS,
};

#define BUSTER_B2X_ARITH_BLOCKS 4u

// Lane I of operand K for lanes of KIND.
static uint64_t b2x_arith_value(enum B2xArithLanes kind, uint32_t k, uint32_t i)
{
    // Halves and quarters, the limits of the integers on both sides, what no integer holds, and the ends of the format. A vector of 16 bytes
    // starts at each eighth one: the two there tell the ways to round and the kinds of integers from each other.
    static const double reals[32] = {
        1.5,    -1.5,  0.5,                   -0.75,                 2.5,                    3.75,         -2.5,         -0.0,
        2147483647.5, 3e9, 2147483648.0,      -2147483648.5,         -2147483649.0,          4294967295.5, 4294967296.0, 255.0,
        1.2e19, -7.25, 9223372036854774784.0, 9223372036854775808.0, -9223372036854775808.0, 1.9e19,       1e10,         -1e10,
        NAN,    1e300, INFINITY,              -INFINITY,             5e-324,                 1.7976931348623157e308, 0.1, 16777217.0,
    };
    uint64_t r = 0u;
    if (kind == B2X_LANES_F32 || kind == B2X_LANES_F64)
    {
        // A second operand is another number, or in every fourth lane the same one. The third is 1 or what cancels the product, or nearly, and a large
        // number where that is none.
        const double first = reals[i % 32u];
        const double second = i % 4u != 2u ? reals[(7u * i + 5u) % 32u] : first;
        const double third = -first * second;
        const bool finite = kind == B2X_LANES_F32 ? isfinite((float)third) : isfinite(third);
        const double d = k == 0u ? first : k == 1u ? second : i % 3u == 0u ? 1.0 : finite ? third : 3e30;
        const float f = (float)d;
        memcpy(&r, kind == B2X_LANES_F32 ? (const void*)&f : (const void*)&d, kind == B2X_LANES_F32 ? 4u : 8u);
        r += k == 2u && i % 3u == 1u ? 1u : 0u;
    }
    else if (kind == B2X_LANES_INT || k != 1u)
    {
        static const uint64_t ints[8] = { 0u, UINT64_MAX, UINT64_C(0x8000000000000000), UINT64_C(0xFFFFFFFF80000000), UINT64_C(0x0123456789ABCDEF), UINT64_C(0x80FF00800101FFFE), UINT64_C(0x8000000180000001), 5u };
        r = ints[(i + 3u * k) % 8u] ^ ((i / 8u + k) * UINT64_C(0x9E3779B97F4A7C15));
    }
    else
    {
        const uint32_t bits = kind == B2X_LANES_COUNT_W ? 16u : kind == B2X_LANES_COUNT_D ? 32u : 64u;
        for (uint32_t at = 0u; at < 64u; at += bits)
        {
            r |= (uint64_t)((11u * i + at / bits * 7u) % (bits + 2u)) << at;
        }
    }
    return r;
}

static void b2x_gen_arith_data(B2xGen* g)
{
    b2x_put(g, "global @arith_in data align 64 size %u = hex \"", (uint32_t)B2X_LANES_KINDS * 3u * BUSTER_B2X_ARITH_BLOCKS * 64u);
    for (uint32_t n = 0u; n < (uint32_t)B2X_LANES_KINDS * 3u; n += 1u)
    {
        const enum B2xArithLanes kind = (enum B2xArithLanes)(n / 3u);
        const uint32_t bytes = kind == B2X_LANES_F32 ? 4u : 8u;
        for (uint32_t b = 0u; b < BUSTER_B2X_ARITH_BLOCKS * 64u; b += 1u)
        {
            b2x_put(g, "%02x", (uint32_t)(b2x_arith_value(kind, n % 3u, b / bytes) >> (8u * (b % bytes))) & 255u);
        }
    }
    b2x_put(g, "\"\n");
}

// An operation from shl.w on whose longest vector is T's.
typedef struct B2xArith B2xArith;
struct B2xArith
{
    uint32_t what;
    uint32_t operands;
    enum B2xArithLanes lanes;
    const char* from; // the operands' type
    const char* to;   // the result's
    const char* name;
    const B2xWide* t;
};

// False if no instruction does that there.
static bool b2x_arith(B2xArith* a, uint32_t what, const B2xWide* t)
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t longest = b2x_vec_bytes(t);
    const uint32_t lane = wf_ir_vec_lanes[what];
    const uint32_t from_lane = shape == WF_VEC_SHAPE_CONVERT ? wf_ir_vec_from_lanes[what] : lane;
    const uint64_t isa = strstr(t->isa, "v3") != NULL ? BUSTER_WF_ISA_MASK_V3 : BUSTER_WF_ISA_MASK_V4;
    const uint32_t larger = from_lane > lane ? from_lane : lane;
    const char* const name = wf_ir_vec_names[what];
    const bool real = strstr(name, ".f") != NULL && (shape != WF_VEC_SHAPE_CONVERT || strstr(name, "cvt.f") != NULL || strncmp(name, "cvt", 3u) != 0);
    const uint32_t from = shape == WF_VEC_SHAPE_JOIN ? longest / 2u : shape == WF_VEC_SHAPE_HALF ? 64u : longest / (larger != 0u ? larger : 1u) * from_lane;
    const uint32_t to = shape == WF_VEC_SHAPE_HALF ? 16u : shape == WF_VEC_SHAPE_JOIN ? longest : longest / (larger != 0u ? larger : 1u) * lane;
    const uint64_t vbmi = lane == 1u && (shape == WF_VEC_SHAPE_PERM || shape == WF_VEC_SHAPE_PERM2) && isa == BUSTER_WF_ISA_MASK_V4 ? BUSTER_WF_ISA_AVX512VBMI : 0u;
    a->what = what;
    a->operands = wf_ir_op_operand_count_tbl[wf_ir_vec_op(what)];
    a->lanes = real ? (from_lane == 4u ? B2X_LANES_F32 : B2X_LANES_F64) : what > WF_VEC_SARQ ? B2X_LANES_INT : lane == 2u ? B2X_LANES_COUNT_W : lane == 4u ? B2X_LANES_COUNT_D : B2X_LANES_COUNT_Q;
    a->from = b2x_vec_type(from);
    a->to = b2x_vec_type(to);
    a->name = name;
    a->t = t;
    const bool sized = (shape != WF_VEC_SHAPE_HALF || longest == 64u) && (shape != WF_VEC_SHAPE_JOIN || longest > 16u);
    return sized && (longest > 16u || wf_ir_vec_sse[what] == 0u) && wf_vi_has_vec(what, longest, isa | vbmi);
}

// The features for A's functions: v4's have AVX512-VBMI too where the permutes of bytes need it.
static const char* b2x_arith_isa(const B2xArith* a)
{
    const bool bytes = a->what == WF_VEC_PERMB || a->what == WF_VEC_PERM2B;
    return bytes ? ", isa=0x27fffff" : a->t->isa;
}

// Rows that make %18, the address of the block that b2x_arith_load loads from, as the function's two parameters say.
static void b2x_arith_block(B2xGen* g)
{
    b2x_put(g, "  %%10:i64 = zext %%0\n  %%11:i64 = zext %%1\n  %%12:i64 = iconst 6\n  %%13:i64 = iconst 7\n  %%14:i64 = shl %%10, %%12\n  %%15:i64 = shl %%11, %%13\n  %%16:ptr = symaddr @arith_in\n"
               "  %%17:ptr = ptradd %%16, %%14\n  %%18:ptr = ptradd %%17, %%15\n");
}

static void b2x_arith_open(B2xGen* g, enum B2xInputs inputs, const char* name)
{
    b2x_wide_open(g, inputs, name, "i1, i1", "void");
    b2x_arith_block(g);
}

// Row ID: operand K of lanes of KIND, a TYPE.
static void b2x_arith_load(B2xGen* g, enum B2xArithLanes kind, uint32_t k, const char* type, uint32_t id)
{
    const uint32_t t = b2x_temps(g, 2u);
    b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%18, %%%u\n  %%%u:%s = load %%%u align 1 alias 0\n", t, ((uint32_t)kind * 3u + k) * BUSTER_B2X_ARITH_BLOCKS * 64u, t + 1u, t, id, type, t + 1u);
}

// Row ID: the same operand as a constant. Of a block that no load gives, so that one can't stand for the other.
static void b2x_arith_constant(B2xGen* g, enum B2xArithLanes kind, uint32_t k, const char* type, uint32_t id)
{
    const uint32_t pieces = type[1] == '5' ? 4u : type[1] == '2' ? 2u : 1u;
    b2x_put(g, "  %%%u:%s = fconst", id, type);
    for (uint32_t w = 0u; w < 2u * pieces; w += 1u)
    {
        const uint64_t low = b2x_arith_value(kind, k, kind == B2X_LANES_F32 ? 2u * w + 5u : w + 5u);
        const uint64_t high = kind == B2X_LANES_F32 ? b2x_arith_value(kind, k, 2u * w + 6u) << 32 : 0u;
        b2x_put(g, " 0x%llx", (unsigned long long)(low | high));
    }
    b2x_put(g, "\n");
}

#define BUSTER_B2X_HOME UINT32_MAX // the function's variable %h0 where a row's number stands

// Row ID: A of rows X, Y and Z, as many as it takes.
static void b2x_put_arith(B2xGen* g, const B2xArith* a, uint32_t id, uint32_t x, uint32_t y, uint32_t z, uint32_t imm)
{
    const uint32_t operands[3] = { x, y, z };
    b2x_put(g, "  %%%u:%s = vec.%s %s", id, a->to, a->operands == 1u ? "un" : a->operands == 2u ? "bin" : "ter", a->name);
    for (uint32_t k = 0u; k < a->operands; k += 1u)
    {
        b2x_put(g, operands[k] == BUSTER_B2X_HOME ? "%s%%h0" : "%s%%%u", k == 0u ? " " : ", ", operands[k]);
    }
    b2x_put(g, " imm %u\n", imm);
}

// How a function has its operands.
typedef struct B2xArithForm B2xArithForm;
struct B2xArithForm
{
    const char* name;
    uint8_t live;     // a bit for each operand that something behind the operation needs
    uint8_t constant; // and for each that is a constant
    uint8_t same;     // the operand that the last one is too, counted from 1, or 0
    bool square;      // the second of three operands is the first one
    uint8_t loop;     // the operand that is the last turn's result, counted from 1, or 0
    bool before;      // the constants are made in front of the loop instead of in it
    bool slots;       // the operands come from spill slots, and the result goes to one
};

static const B2xArithForm b2x_arith_one[] = {
    { .name = "dies" },
    { .name = "lives", .live = 1u },
    { .name = "constant", .constant = 1u },
    { .name = "slots", .live = 1u, .slots = true },
    { .name = "loop", .loop = 1u },
};

static const B2xArithForm b2x_arith_two[] = {
    { .name = "dies" },
    { .name = "lives", .live = 3u },
    { .name = "left", .live = 2u },
    { .name = "right", .live = 1u },
    { .name = "same", .same = 1u },
    { .name = "same_lives", .same = 1u, .live = 1u },
    { .name = "constant_a", .constant = 1u, .live = 2u },
    { .name = "constant_b", .constant = 2u, .live = 1u },
    { .name = "slots", .live = 3u, .slots = true },
    { .name = "loop", .loop = 1u, .live = 2u },
    { .name = "loop_b", .loop = 2u, .live = 1u },
};

// Each subset of three operands that live on, and each of constants, once with the constants needed again. Then two that are one, slots, and each
// operand as the last turn's result, with and without another use of it, and beside constants from in the loop and from in front of it.
static const B2xArithForm b2x_arith_three[] = {
    { .name = "dies" },
    { .name = "lives_c", .live = 4u },
    { .name = "lives_a", .live = 1u },
    { .name = "lives_b", .live = 2u },
    { .name = "loop_a", .loop = 1u, .live = 6u },
    { .name = "loop_c", .loop = 3u, .live = 3u },
    { .name = "lives", .live = 7u },
    { .name = "lives_ab", .live = 3u },
    { .name = "lives_ac", .live = 5u },
    { .name = "lives_bc", .live = 6u },
    { .name = "constant_a", .constant = 1u },
    { .name = "constant_b", .constant = 2u },
    { .name = "constant_ab", .constant = 3u },
    { .name = "constant_c", .constant = 4u },
    { .name = "constant_ac", .constant = 5u },
    { .name = "constant_bc", .constant = 6u },
    { .name = "constant_abc", .constant = 7u },
    { .name = "constant_a_again", .constant = 1u, .live = 1u },
    { .name = "constant_b_again", .constant = 2u, .live = 2u },
    { .name = "constant_ab_again", .constant = 3u, .live = 3u },
    { .name = "constant_c_again", .constant = 4u, .live = 4u },
    { .name = "constant_ac_again", .constant = 5u, .live = 5u },
    { .name = "constant_bc_again", .constant = 6u, .live = 6u },
    { .name = "constant_ab_lives_c", .constant = 3u, .live = 4u },
    { .name = "constant_bc_lives_a", .constant = 6u, .live = 1u },
    { .name = "same_ac", .same = 1u },
    { .name = "same_ac_lives", .same = 1u, .live = 1u },
    { .name = "same_bc", .same = 2u },
    { .name = "same_bc_lives", .same = 2u, .live = 2u },
    { .name = "square", .square = true },
    { .name = "square_lives", .square = true, .live = 5u },
    { .name = "loop_square", .square = true, .loop = 3u },
    { .name = "slots", .live = 7u, .slots = true },
    { .name = "loop_b", .loop = 2u, .live = 5u },
    { .name = "loop_a_again", .loop = 1u, .live = 7u },
    { .name = "loop_b_again", .loop = 2u, .live = 7u },
    { .name = "loop_c_again", .loop = 3u, .live = 7u },
    { .name = "loop_constant_ab", .loop = 3u, .constant = 3u },
    { .name = "loop_constant_bc", .loop = 1u, .constant = 6u },
    { .name = "loop_before_ab", .loop = 3u, .constant = 3u, .before = true },
    { .name = "loop_before_bc", .loop = 1u, .constant = 6u, .before = true },
    { .name = "loop_before_ac_again", .loop = 2u, .constant = 5u, .before = true, .live = 5u },
};
#define BUSTER_B2X_ARITH_FEW 6u // the first ones, which show both instructions of each operation

// Whether a mistake can change nothing in A with operands as F says, whatever they are. A later turn of a loop can hide it. A number that is shifted
// to the right by itself leaves nothing, and the least or the largest of a number and itself is that number. A quarter reads one half of its
// operand, and the lower half of a join is its first operand, which a register may have from it.
static bool b2x_arith_hides(const B2xArith* a, const B2xArithForm* f)
{
    const uint8_t shape = wf_ir_vec_shapes[a->what];
    const bool itself = f->same != 0u && shape == WF_VEC_SHAPE_LANES && a->what > WF_VEC_SHLQ && a->what <= WF_VEC_MAXF64;
    return f->loop != 0u || itself || (shape == WF_VEC_SHAPE_HALF && f->live == 0u) || (shape == WF_VEC_SHAPE_JOIN && f->slots);
}

// A as function A_T_FORM: its result goes to slot 0 of @wide_out, and operand K, if it lives on, to slot 1 + K.
static void b2x_gen_arith_form(B2xGen* g, const B2xArith* a, const B2xArithForm* f, uint32_t imm)
{
    char name[64];
    uint32_t ids[3] = { 50u, 51u, 52u };
    snprintf(name, sizeof(name), imm != 0u ? "%s_%s_%s_%u" : "%s_%s_%s", a->name, a->t->name, f->name, imm);
    g->isa = b2x_arith_isa(a);
    b2x_arith_open(g, b2x_arith_hides(a, f) ? B2X_LOOP : B2X_ANY, name);
    for (uint32_t k = 0u; k < a->operands; k += 1u)
    {
        if (f->same != 0u && k + 1u == a->operands)
        {
            ids[k] = ids[f->same - 1u];
        }
        else if (f->square && k == 1u)
        {
            ids[k] = ids[0];
        }
        else if (((f->constant >> k) & 1u) == 0u)
        {
            // Of two that are the same, the second's numbers: shifted by itself, anything but a small one is 0.
            b2x_arith_load(g, a->lanes, f->same != 0u && a->operands == 2u ? 1u : k, a->from, ids[k]);
        }
    }
    if (f->slots)
    {
        b2x_vec_away(g);
    }
    for (uint32_t k = 0u; k < a->operands && f->before; k += 1u)
    {
        if (((f->constant >> k) & 1u) != 0u)
        {
            b2x_arith_constant(g, a->lanes, k, a->from, ids[k]);
        }
    }
    if (f->loop != 0u)
    {
        // Three turns, in which %72 starts as the operand and goes on as the result.
        b2x_put(g, "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n  %%72:%s = phi2 %%%u, %%60\n", a->from, ids[f->loop - 1u]);
        ids[f->loop - 1u] = 72u;
    }
    for (uint32_t k = 0u; k < a->operands && !f->before; k += 1u)
    {
        if (((f->constant >> k) & 1u) != 0u)
        {
            b2x_arith_constant(g, a->lanes, k, a->from, ids[k]);
        }
    }
    b2x_put_arith(g, a, 60u, ids[0], ids[1], ids[2], imm);
    if (f->slots)
    {
        b2x_vec_away(g);
    }
    if (f->loop != 0u)
    {
        if (((f->live >> (f->loop - 1u)) & 1u) != 0u)
        {
            b2x_wide_store(g, 72u, 1u + f->loop - 1u);
        }
        b2x_put(g, "  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb2\nbb2:\n");
    }
    b2x_wide_store(g, 60u, 0u);
    for (uint32_t k = 0u; k < a->operands; k += 1u)
    {
        if (((f->live >> k) & 1u) != 0u && k + 1u != f->loop)
        {
            b2x_wide_store(g, ids[k], 1u + k);
        }
    }
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

static void b2x_gen_arith_forms(B2xGen* g)
{
    for (uint32_t i = 0u; i < (WF_VEC_COUNT - WF_VEC_SHLW) * BUSTER_B2X_COUNT(b2x_vecs); i += 1u)
    {
        B2xArith a;
        if (!b2x_arith(&a, WF_VEC_SHLW + i / BUSTER_B2X_COUNT(b2x_vecs), &b2x_vecs[i % BUSTER_B2X_COUNT(b2x_vecs)]))
        {
            continue;
        }
        const bool many = a.what == WF_VEC_MADDF32 || a.what == WF_VEC_NMSUBF64 || a.what == WF_VEC_PERM2D || a.what == WF_VEC_PERM2W;
        const B2xArithForm* const forms = a.operands == 1u ? b2x_arith_one : a.operands == 2u ? b2x_arith_two : b2x_arith_three;
        const uint32_t count = a.operands == 1u ? BUSTER_B2X_COUNT(b2x_arith_one) : a.operands == 2u ? BUSTER_B2X_COUNT(b2x_arith_two) : many ? BUSTER_B2X_COUNT(b2x_arith_three) : BUSTER_B2X_ARITH_FEW;
        const uint32_t last = wf_ir_vec_last_imm(a.what);
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            // A turn's result is the next one's operand only where both have one type.
            const bool there = forms[k].loop == 0u || strcmp(a.from, a.to) == 0;
            for (uint32_t imm = last > 3u ? 8u : 0u; imm <= last && there; imm += 1u)
            {
                b2x_gen_arith_form(g, &a, &forms[k], imm);
            }
        }
    }
}

// Each operation with three operands in a loop whose variable has a register: it is operand K, and the result goes to it. Only there does K-Match
// learn behind the selection which operand is written over. The others live on or don't.
static void b2x_gen_arith_homes(B2xGen* g)
{
    static const char letters[3] = { 'a', 'b', 'c' };
    for (uint32_t i = 0u; i < (WF_VEC_COUNT - WF_VEC_SHLW) * BUSTER_B2X_COUNT(b2x_vecs) * 6u; i += 1u)
    {
        const uint32_t k = i / 2u % 3u;
        const bool live = (i & 1u) != 0u;
        uint32_t ids[3] = { 50u, 51u, 52u };
        B2xArith a;
        if (!b2x_arith(&a, WF_VEC_SHLW + i / (BUSTER_B2X_COUNT(b2x_vecs) * 6u), &b2x_vecs[i / 6u % BUSTER_B2X_COUNT(b2x_vecs)]) || a.operands != 3u)
        {
            continue;
        }
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "%s_%s_variable_%c%s", a.name, a.t->name, letters[k], live ? "_lives" : "");
        c->inputs = B2X_LOOP;
        g->temp = BUSTER_B2X_TEMPS;
        b2x_put(g, "fn @%s(i1, i1) -> void [auto%s] {\n  homes [%s]\nbb0:\n  %%0:i1 = param 0\n  %%1:i1 = param 1\n", c->name, b2x_arith_isa(&a), a.to);
        b2x_arith_block(g);
        for (uint32_t o = 0u; o < 3u; o += 1u)
        {
            b2x_arith_load(g, a.lanes, o, a.from, ids[o]);
        }
        b2x_put(g, "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  home_write %%h0 = %%%u\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n", ids[k]);
        ids[k] = BUSTER_B2X_HOME;
        b2x_put_arith(g, &a, 60u, ids[0], ids[1], ids[2], 0u);
        b2x_put(g, "  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  home_write %%h0 = %%60\n  cond_br %%73, bb1, bb2\nbb2:\n  %%74:ptr = symaddr @wide_out\n  store %%74, %%h0 align 1 alias 0\n");
        for (uint32_t o = 0u; o < 3u && live; o += 1u)
        {
            if (o != k)
            {
                b2x_wide_store(g, ids[o], 1u + o);
            }
        }
        b2x_put(g, "  ret\n}\n");
    }
}

// C's / and % on integers of each size, by the rows of tests/compiler/opt/vec_division.c. The second operand has divisors
// of 0 and -1.
static void b2x_gen_arith_divisions(B2xGen* g)
{
    static char rows[8192];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint32_t lane = 1u << (i / 2u);
        const bool with_sign = (i & 1u) != 0u;
        char name[32];
        uint32_t quotient = 0u;
        uint32_t rest = 0u;
        snprintf(name, sizeof(name), "divide_%c%u", with_sign ? 'i' : 'u', 8u * lane);
        g->isa = ", x86-64-v4";
        b2x_arith_open(g, B2X_LOOP, name); // few numbers need each of its steps
        b2x_arith_load(g, B2X_LANES_INT, 0u, "v512", 50u);
        b2x_arith_load(g, (i & 2u) != 0u ? B2X_LANES_COUNT_W : B2X_LANES_INT, 1u, "v512", 51u);
        WfDivisionText t = { .out = rows, .room = sizeof(rows), .used = 0u, .row = 100u };
        wf_put_division(&t, lane, with_sign, WF_DIVISION_RIGHT, 50u, 51u, &quotient, &rest);
        g->failed = g->failed || t.used >= t.room;
        b2x_put(g, "%s", rows);
        b2x_wide_store(g, quotient, 0u);
        b2x_wide_store(g, rest, 1u);
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// if (s[i] < 32) out[i] = 1u << s[i]; in sixteen lanes: a count of 32 leaves its place in memory as it was.
static void b2x_gen_arith_shift_under_mask(B2xGen* g)
{
    g->isa = ", x86-64-v4";
    b2x_arith_open(g, B2X_ANY, "shift_under_mask");
    b2x_arith_load(g, B2X_LANES_COUNT_D, 1u, "v512", 50u);
    b2x_put(g, "  %%51:v512 = fconst 0x100000001 0x100000001\n  %%52:v512 = fconst 0x2000000020 0x2000000020\n  %%53:k16 = iconst 0xffff\n  %%54:k16 = vec.cmp cmp.u32 %%50, %%52, %%53 imm 1\n"
               "  %%55:v512 = vec.bin shl.d %%51, %%50 imm 0\n  %%56:ptr = symaddr @wide_out\n  vec.store store.d %%56, %%55, %%54 imm 0\n  ret\n}\n");
    g->isa = NULL;
}

#define BUSTER_B2X_RANDOM_ARITH 120u

// Row ID: a TYPE from slot SLOT of @wide_out, where a random function stores in between.
static void b2x_arith_reload(B2xGen* g, uint32_t slot, const char* type, uint32_t id)
{
    const uint32_t t = b2x_temps(g, 3u);
    b2x_put(g, "  %%%u:ptr = symaddr @wide_out\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n  %%%u:%s = load %%%u align 1 alias 0\n", t, t + 1u, 64u * slot, t + 2u, t, t + 1u, id, type, t + 2u);
}

// Random functions with vectors of three lengths and lanes of all sizes: what one operation makes, others take for lanes of another kind. A loop
// carries one value of each length, and calls, stores and loads of what is stored come in between.
static void b2x_gen_random_arith(B2xGen* g, uint32_t n)
{
    enum
    {
        PHI = 4000,
        NEXT = 4100,
        SUM = 6000,
    };
    static const char* const types[3] = { "v128", "v256", "v512" };
    const B2xWide v4[3] = { b2x_vecs[1], b2x_vecs[3], b2x_vecs[4] };
    char name[32];
    B2xPool pools[3] = { { .count = 0u }, { .count = 0u }, { .count = 0u } };
    B2xPool inner[3];
    snprintf(name, sizeof(name), "random_arith_%u", n);
    g->isa = ", x86-64-v4";
    g->seed = (n + 1u) * UINT64_C(0xA0761D6478BD642F);
    b2x_arith_open(g, B2X_RANDOM, name);
    uint32_t next = 1000u;
    for (uint32_t k = 0u; k < 9u; k += 1u)
    {
        const uint32_t block = b2x_pick(g, 3u * (uint32_t)B2X_LANES_KINDS);
        b2x_arith_load(g, (enum B2xArithLanes)(block / 3u), block % 3u, types[k % 3u], next);
        b2x_keep(&pools[k % 3u], next);
        next += 1u;
    }
    const uint32_t before = 16u + b2x_pick(g, 40u);
    const uint32_t inside = 4u + b2x_pick(g, 16u);
    memcpy(inner, pools, sizeof(inner));
    for (uint32_t k = 0u; k < before + inside; k += 1u)
    {
        if (k == before)
        {
            b2x_put(g, "  %%5000:i64 = iconst 0\n  br bb1\nbb1:\n  %%5001:i64 = phi2 %%5000, %%5005\n");
            memcpy(inner, pools, sizeof(inner));
            for (uint32_t c = 0u; c < 3u; c += 1u)
            {
                b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + c, types[c], b2x_any(g, &pools[c]), NEXT + c);
                b2x_keep(&inner[c], PHI + c);
            }
        }
        B2xPool* const from = k < before ? pools : inner;
        const uint32_t kind = b2x_pick(g, 16u);
        const uint32_t at = b2x_pick(g, 3u);
        if (kind == 0u)
        {
            b2x_vec_away(g);
        }
        else if (kind == 1u)
        {
            const uint32_t block = b2x_pick(g, 3u * (uint32_t)B2X_LANES_KINDS);
            b2x_arith_constant(g, (enum B2xArithLanes)(block / 3u), block % 3u, types[at], next);
            b2x_keep(&from[at], next);
            next += 1u;
        }
        else if (kind == 2u)
        {
            // Four places, so that a load finds what one of the last stores has left, often of another length.
            const uint32_t stores = 8u + b2x_pick(g, 4u);
            const uint32_t loads = 8u + b2x_pick(g, 4u);
            const uint32_t to = b2x_pick(g, 3u);
            b2x_wide_store(g, b2x_any(g, &from[at]), stores);
            b2x_arith_reload(g, loads, types[to], next);
            b2x_keep(&from[to], next);
            next += 1u;
        }
        else if (kind < 5u)
        {
            const uint32_t x = b2x_any(g, &from[at]);
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", next, types[at], kind == 3u ? "paddd" : "pxor", x, b2x_any(g, &from[at]));
            b2x_keep(&from[at], next);
            next += 1u;
        }
        else
        {
            // Two of three operations keep to integers: random bits are often NaNs, and what those give is often anybody's guess.
            B2xArith a;
            bool there = false;
            while (!there)
            {
                there = b2x_arith(&a, WF_VEC_SHLW + b2x_pick(g, WF_VEC_COUNT - WF_VEC_SHLW), &v4[at]) && a.what != WF_VEC_PERMB && a.what != WF_VEC_PERM2B &&
                        ((a.lanes != B2X_LANES_F32 && a.lanes != B2X_LANES_F64) || b2x_pick(g, 3u) == 0u);
            }
            const uint32_t source = a.from[1] == '1' ? 0u : a.from[1] == '2' ? 1u : 2u;
            const uint32_t target = a.to[1] == '1' ? 0u : a.to[1] == '2' ? 1u : 2u;
            const uint32_t last = wf_ir_vec_last_imm(a.what);
            const uint32_t x = b2x_any(g, &from[source]);
            const uint32_t y = b2x_any(g, &from[source]);
            const uint32_t z = b2x_any(g, &from[source]);
            const uint32_t imm = b2x_pick(g, 4u);
            b2x_put_arith(g, &a, next, x, y, z, last > 3u ? 8u + imm : last != 0u ? imm : 0u);
            b2x_keep(&from[target], next);
            next += 1u;
        }
    }
    for (uint32_t c = 0u; c < 3u; c += 1u)
    {
        b2x_put(g, "  %%%u:%s = vec.bin paddb %%%u, %%%u imm 0\n", NEXT + c, types[c], inner[c].ids[inner[c].count - 1u], (uint32_t)PHI + c);
    }
    b2x_put(g, "  %%5004:i64 = iconst 1\n  %%5005:i64 = add %%5001, %%5004\n  %%5006:i64 = iconst 3\n  %%5007:i1 = icmp ult %%5005, %%5006\n  cond_br %%5007, bb1, bb2\nbb2:\n");
    for (uint32_t c = 0u; c < 3u; c += 1u)
    {
        uint32_t sum = NEXT + c;
        for (uint32_t k = 0u; k < pools[c].count; k += 1u)
        {
            const uint32_t id = SUM + 200u * c + 2u * k;
            b2x_put(g, "  %%%u:%s = vec.un psllqi %%%u imm 1\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", id, types[c], sum, id + 1u, types[c], k % 2u == 0u ? "paddb" : "psubd", id, pools[c].ids[k]);
            sum = id + 1u;
        }
        b2x_wide_store(g, sum, c);
    }
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

static void b2x_gen_lane_arith(B2xGen* g)
{
    b2x_gen_arith_data(g);
    b2x_gen_arith_forms(g);
    b2x_gen_arith_homes(g);
    b2x_gen_arith_divisions(g);
    b2x_gen_arith_shift_under_mask(g);
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_ARITH; n += g->beside_step > 1u ? g->beside_step : 1u)
    {
        b2x_gen_random_arith(g, n);
    }
}
