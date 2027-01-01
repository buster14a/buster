// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The generated functions that wf_opt_b2_test --exec runs as B2's machine operations and as IR (#5833): one small
// function for each selection pattern of K-Match, operand type and address form, and random ones with more live values
// than registers, for K-RA. They are written as IR text, whose types C cannot reach (an i8 addition), and each says which
// inputs it takes. The operations that the IR's verifier refuses on narrow integers (#5947) are missing here.
// tests/compiler/opt/b2_exec.c includes this file.
#pragma once

#include <stdarg.h>

// The inputs a function takes, beside the boundary values of its parameters' types.
enum B2xInputs
{
    B2X_ANY,
    B2X_DIVIDE, // the last parameter is not 0, nor -1 beside the least dividend
    B2X_SHIFT,  // the last parameter is below its type's width
    B2X_MEMORY, // values beside a pointer: some of them are what it points to
    B2X_INDEX,  // the same, but the second parameter is an index or a length, and small
    B2X_FIT_I8, // floating point that the integer type can hold
    B2X_FIT_I16,
    B2X_FIT_I32,
    B2X_FIT_I64,
    B2X_FIT_U8,
    B2X_FIT_U16,
    B2X_FIT_U32,
    B2X_FIT_U64,
    B2X_RANDOM, // a few inputs for a large function
    B2X_LOOP,   // and for a loop, of which there are many
    B2X_FEW,    // and for a function in which every mistake must show with them
};

typedef struct B2xCase B2xCase;
struct B2xCase
{
    char name[80];
    uint32_t sym; // the function's symbol, once the module is there
    uint32_t of;  // the case that this is a twin of (tests/compiler/opt/b2_exec_homes.c), counted from 1
    uint32_t beside; // the case, counted from 1, that this is with values of more than 16 bytes beside its own (tests/compiler/opt/b2_exec_wide.c)
    uint8_t inputs;
    uint8_t most; // how many inputs it gets at most, or 0 without a limit of its own
};

#define BUSTER_B2X_TEXT_CAP (UINT32_C(192) << 20)
#define BUSTER_B2X_CASE_CAP 49152u
#define BUSTER_B2X_TEMPS 40000u // the numbers of a function's rows that the generator counts itself (B2xGen.temp) start here

typedef struct B2xGen B2xGen;
struct B2xGen
{
    char* text;
    size_t used;
    B2xCase* cases;
    uint32_t count;
    uint32_t temp;
    uint32_t beside_step; // every so many functions get a twin with wide values, and of those with such one with constants, or none do
    uint32_t beside_seen;
    uint8_t most; // the next functions' B2xCase.most
    bool failed;
    uint64_t seed;
    const char* isa; // the features that the next functions are for, behind a comma, or NULL
};

static void b2x_char(B2xGen* g, char c)
{
    if (g->used + 1u < BUSTER_B2X_TEXT_CAP)
    {
        g->text[g->used] = c;
        g->used += 1u;
    }
    else
    {
        g->failed = true;
    }
}

static void __attribute__((format(printf, 2, 3))) b2x_put(B2xGen* g, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const size_t room = BUSTER_B2X_TEXT_CAP - g->used;
    const int n = vsnprintf(g->text + g->used, room, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= room)
    {
        g->failed = true;
    }
    else
    {
        g->used += (size_t)n;
    }
}

// Copies T with $a, $b, ... replaced by ARGS[0], ARGS[1], ...
static void b2x_fill(B2xGen* g, const char* t, const char* const* args)
{
    for (const char* p = t; *p != '\0'; p += 1)
    {
        if (*p == '$')
        {
            p += 1;
            for (const char* a = args[*p - 'a']; *a != '\0'; a += 1)
            {
                b2x_char(g, *a);
            }
        }
        else
        {
            b2x_char(g, *p);
        }
    }
}

// Adds a function: NAME, its parameters (%0, %1, ... in the entry block), its result type and its body, each with $a, $b
// and so on for the strings after them. The entry block's label and its param rows are written here.
#define BUSTER_B2X_ARGS(...) ((const char* const[8]){ __VA_ARGS__ })
static void b2x_def(B2xGen* g, enum B2xInputs inputs, const char* name, const char* params, const char* ret, const char* body,
                    const char* const* args)
{
    if (g->count < BUSTER_B2X_CASE_CAP)
    {
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        b2x_put(g, "fn @");
        const size_t name_at = g->used;
        b2x_fill(g, name, args);
        const size_t len = g->used - name_at;
        g->failed = g->failed || len >= sizeof(c->name);
        memcpy(c->name, g->text + name_at, len < sizeof(c->name) ? len : 0u);
        c->name[len < sizeof(c->name) ? len : 0u] = '\0';
        c->inputs = (uint8_t)inputs;
        c->most = g->most;
        b2x_put(g, "(");
        const size_t params_at = g->used;
        b2x_fill(g, params, args);
        const size_t params_end = g->used;
        b2x_put(g, ") -> ");
        b2x_fill(g, ret, args);
        b2x_put(g, " [auto%s] {\nbb0:\n", g->isa != NULL ? g->isa : "");
        g->temp = BUSTER_B2X_TEMPS;
        uint32_t k = 0u;
        for (size_t at = params_at; at < params_end;)
        {
            size_t end = at;
            while (end < params_end && g->text[end] != ',')
            {
                end += 1u;
            }
            b2x_put(g, "  %%%u:%.*s = param %u\n", k, (int)(end - at), g->text + at, k);
            k += 1u;
            at = end + 2u;
        }
        b2x_fill(g, body, args);
        b2x_put(g, "}\n");
    }
    else
    {
        g->failed = true;
    }
}

static const char* const b2x_ints[4] = { "i8", "i16", "i32", "i64" };
static const char* const b2x_masks[4] = { "k8", "k16", "k32", "k64" }; // of the same sizes
static const char* const b2x_reals[2] = { "f32", "f64" };
static const char* const b2x_icmps[WF_IR_ICMP_COUNT] = { "eq", "ne", "slt", "sle", "sgt", "sge", "ult", "ule", "ugt", "uge" };
static const char* const b2x_fcmps[WF_IR_FCMP_COUNT] = {
    "oeq", "one", "olt", "ole", "ogt", "oge", "ord", "uno", "ueq", "une", "ult", "ule", "ugt", "uge",
};
#define BUSTER_B2X_COUNT(array) ((uint32_t)(sizeof(array) / sizeof((array)[0])))

// Address forms: rows that make %90, from pointer %0 and index %1.
typedef struct B2xAddress B2xAddress;
struct B2xAddress
{
    const char* name;
    const char* rows;
};

static const B2xAddress b2x_addresses[] = {
    { "base", "  %80:i64 = iconst 0\n  %90:ptr = ptradd %0, %80\n" },
    { "disp", "  %80:i64 = iconst 16\n  %90:ptr = ptradd %0, %80\n" },
    { "neg", "  %80:i64 = iconst 0xfffffffffffffff0\n  %90:ptr = ptradd %0, %80\n" },
    { "index", "  %90:ptr = ptradd %0, %1\n" },
    { "index1", "  %80:i64 = iconst 0\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n" },
    { "index2", "  %80:i64 = iconst 1\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n" },
    { "index4", "  %80:i64 = iconst 2\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n" },
    { "index8", "  %80:i64 = iconst 3\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n" },
    { "index16", "  %80:i64 = iconst 4\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n" },
    { "index_disp", "  %82:ptr = ptradd %0, %1\n  %83:i64 = iconst 8\n  %90:ptr = ptradd %82, %83\n" },
    { "index8_disp", "  %80:i64 = iconst 3\n  %81:i64 = shl %1, %80\n  %82:ptr = ptradd %0, %81\n  %83:i64 = iconst 24\n  %90:ptr = ptradd %82, %83\n" },
    { "global", "  %90:ptr = symaddr @buf\n" },
    { "global_disp", "  %80:ptr = symaddr @buf\n  %81:i64 = iconst 40\n  %90:ptr = ptradd %80, %81\n" },
    { "frame", "  %90:ptr = alloca size 64 align 16\n  %80:ptr = symaddr @buf\n  %81:i64 = iconst 64\n  memcpy %90, %80, %81\n" },
    { "frame_disp", "  %82:ptr = alloca size 8 align 8\n  %83:ptr = alloca size 64 align 16\n  %80:ptr = symaddr @buf\n  %81:i64 = iconst 64\n  memcpy %83, %80, %81\n"
                    "  %84:i64 = iconst 8\n  memcpy %82, %80, %84\n  %85:i64 = iconst 24\n  %90:ptr = ptradd %83, %85\n" },
    { "global_index", "  %80:ptr = symaddr @mid\n  %81:i64 = iconst 31\n  %82:i64 = and %1, %81\n  %90:ptr = ptradd %80, %82\n" },
};

// A 16-byte value from two halves, and to memory: the ABI's __int128 is not B2's (#5829).
#define BUSTER_B2X_WIDE(id, lo, hi) "  %" id ":i128 = i128.make %" lo ", %" hi "\n"
#define BUSTER_B2X_WIDE_OUT(id) "  %99:ptr = symaddr @out\n  store %99, %" id " align 16 alias 0\n  ret\n"

static void b2x_gen_arith(B2xGen* g)
{
    static const char* const ops[6] = { "add", "sub", "mul", "and", "or", "xor" };
    static const char* const consts[] = {
        "0", "1", "0xffffffffffffffff", "0x7f", "0x80", "0xffffffffffffff80", "0x12c", "0x12345678", "0xffffffff80000000",
    };
    static const char* const big[3] = { "0xffffffff", "0x123456789abcdef0", "0x80000000" };
    static const char* const shifts[3] = { "shl", "lshr", "ashr" };
    static const char* const by[4] = { "1", "3", "7", "4" };
    static const char* const divs[4] = { "sdiv", "udiv", "srem", "urem" };
    for (uint32_t t = 0u; t < 4u; t += 1u)
    {
        const char* const ty = b2x_ints[t];
        for (uint32_t o = 0u; o < 6u; o += 1u)
        {
            b2x_def(g, B2X_ANY, "$a_$b", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(ops[o], ty));
            b2x_def(g, B2X_ANY, "$a_$b_same", "$b, $b", "$b", "  %2:$b = $a %0, %0\n  %3:$b = xor %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(ops[o], ty));
            b2x_def(g, B2X_ANY, "$a_$b_live", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  %3:$b = sub %2, %0\n  %4:$b = xor %3, %1\n  ret %4\n",
                    BUSTER_B2X_ARGS(ops[o], ty));
            for (uint32_t c = 0u; c < BUSTER_B2X_COUNT(consts); c += 1u)
            {
                b2x_def(g, B2X_ANY, "$a_$b_imm_$c", "$b", "$b", "  %1:$b = iconst $c\n  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(ops[o], ty, consts[c]));
                b2x_def(g, B2X_ANY, "$a_$b_left_$c", "$b", "$b", "  %1:$b = iconst $c\n  %2:$b = $a %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(ops[o], ty, consts[c]));
            }
            for (uint32_t c = 0u; c < BUSTER_B2X_COUNT(big) && t == 3u; c += 1u)
            {
                b2x_def(g, B2X_ANY, "$a_$b_big_$c", "$b", "$b", "  %1:$b = iconst $c\n  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(ops[o], ty, big[c]));
            }
            // A folded load as the second and, for the commutative ones, the first operand.
            for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
            {
                const B2xAddress* const ad = &b2x_addresses[a];
                b2x_def(g, B2X_INDEX, "$a_$b_rm_$c", "ptr, i64, $b", "$b", "$d  %3:$b = load %90 align 1 alias 0\n  %4:$b = $a %2, %3\n  ret %4\n",
                        BUSTER_B2X_ARGS(ops[o], ty, ad->name, ad->rows));
            }
            b2x_def(g, B2X_MEMORY, "$a_$b_mr", "ptr, $b", "$b", "  %3:$b = load %0 align 1 alias 0\n  %4:$b = $a %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ops[o], ty));
        }
        // The upper half of a product (#7019), from either side, with an operand that lives on and a constant.
        static const char* const highs[2] = { "smulh", "umulh" };
        for (uint32_t o = 0u; o < 2u && t == 3u; o += 1u)
        {
            b2x_def(g, B2X_ANY, "$a", "i64, i64", "i64", "  %2:i64 = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(highs[o]));
            b2x_def(g, B2X_ANY, "$a_right", "i64, i64", "i64", "  %2:i64 = $a %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(highs[o]));
            b2x_def(g, B2X_ANY, "$a_same", "i64, i64", "i64", "  %2:i64 = $a %0, %0\n  %3:i64 = xor %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(highs[o]));
            b2x_def(g, B2X_ANY, "$a_live", "i64, i64", "i64", "  %2:i64 = $a %0, %1\n  %3:i64 = sub %2, %0\n  %4:i64 = xor %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(highs[o]));
            // Two of them with three values that live on.
            b2x_def(g, B2X_ANY, "$a_crowd", "i64, i64, i64", "i64", "  %3:i64 = $a %2, %1\n  %4:i64 = $a %0, %2\n  %5:i64 = sub %3, %4\n  %6:i64 = add %5, %2\n  %7:i64 = xor %6, %0\n  ret %7\n",
                    BUSTER_B2X_ARGS(highs[o]));
            for (uint32_t c = 0u; c < BUSTER_B2X_COUNT(big); c += 1u)
            {
                b2x_def(g, B2X_ANY, "$a_imm_$b", "i64", "i64", "  %1:i64 = iconst $b\n  %2:i64 = $a %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(highs[o], big[c]));
            }
        }
        // LEA: an addition whose operands live on, and one with a shifted operand.
        b2x_def(g, B2X_ANY, "lea_$a_imm", "$a", "$a", "  %1:$a = iconst 100\n  %2:$a = add %0, %1\n  %3:$a = mul %2, %0\n  ret %3\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "lea_$a_two", "$a, $a", "$a", "  %2:$a = add %0, %1\n  %3:$a = mul %2, %0\n  %4:$a = sub %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ty));
        static const char* const scales[4] = { "0", "1", "2", "3" };
        for (uint32_t s = 0u; s < 4u; s += 1u)
        {
            b2x_def(g, B2X_ANY, "lea_$a_scale_$b", "$a, $a", "$a", "  %2:$a = iconst $b\n  %3:$a = shl %1, %2\n  %4:$a = add %0, %3\n  ret %4\n",
                    BUSTER_B2X_ARGS(ty, scales[s]));
        }
        b2x_def(g, B2X_ANY, "andn_$a_right", "$a, $a", "$a", "  %2:$a = not %1\n  %3:$a = and %0, %2\n  ret %3\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "andn_$a_left", "$a, $a", "$a", "  %2:$a = not %0\n  %3:$a = and %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "blsi_$a", "$a", "$a", "  %2:$a = neg %0\n  %3:$a = and %0, %2\n  ret %3\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "blsr_$a", "$a", "$a", "  %1:$a = iconst 1\n  %2:$a = sub %0, %1\n  %3:$a = and %0, %2\n  ret %3\n", BUSTER_B2X_ARGS(ty));
        // Rotations (#6246): constant counts (|, ^, +, both directions, live operand), C-promoted 8/16-bit trunc,
        // variable counts (masked, unmasked, self-count), and non-rotates.
        {
            static const char* const rot_ops[3] = { "or", "xor", "add" };
            static const char* const rot_l[4][2] = { { "1", "3" }, { "5", "11" }, { "7", "16" }, { "13", "32" } };
            static const char* const rot_r[4][2] = { { "7", "5" }, { "11", "5" }, { "25", "16" }, { "51", "32" } };
            static const char* const rot_m[4] = { "7", "15", "31", "63" };
            static const char* const rot_w[4] = { "8", "16", "32", "64" };
            for (uint32_t o = 0u; o < 3u; o += 1u)
            {
                for (uint32_t c = 0u; c < 2u; c += 1u)
                {
                    b2x_def(g, B2X_ANY, "rotl_$a_$b_$c", "$a", "$a",
                            "  %1:$a = iconst $c\n  %2:$a = iconst $d\n  %3:$a = shl %0, %1\n  %4:$a = lshr %0, %2\n  %5:$a = $b %3, %4\n  ret %5\n",
                            BUSTER_B2X_ARGS(ty, rot_ops[o], rot_l[t][c], rot_r[t][c]));
                    b2x_def(g, B2X_ANY, "rotr_$a_$b_$c", "$a", "$a",
                            "  %1:$a = iconst $c\n  %2:$a = iconst $d\n  %3:$a = lshr %0, %1\n  %4:$a = shl %0, %2\n  %5:$a = $b %3, %4\n  ret %5\n",
                            BUSTER_B2X_ARGS(ty, rot_ops[o], rot_l[t][c], rot_r[t][c]));
                }
            }
            b2x_def(g, B2X_ANY, "rotl_$a_live", "$a", "$a",
                    "  %1:$a = iconst $b\n  %2:$a = iconst $c\n  %3:$a = shl %0, %1\n  %4:$a = lshr %0, %2\n  %5:$a = or %3, %4\n  %6:$a = add %5, %0\n  ret %6\n",
                    BUSTER_B2X_ARGS(ty, rot_l[t][0], rot_r[t][0]));
            if (t < 2u)
            {
                b2x_def(g, B2X_ANY, "rot_narrow_$a_const", "$a", "$a",
                        "  %1:i32 = zext %0\n  %2:i32 = iconst $b\n  %3:i32 = shl %1, %2\n  %4:i32 = zext %0\n  %5:i32 = iconst $c\n  %6:i32 = ashr %4, %5\n"
                        "  %7:i32 = or %3, %6\n  %8:$a = trunc %7\n  ret %8\n",
                        BUSTER_B2X_ARGS(ty, rot_l[t][0], rot_r[t][0]));
                b2x_def(g, B2X_ANY, "rot_narrow_$a_var", "$a, i32", "$a",
                        "  %2:i32 = iconst $b\n  %3:i32 = and %1, %2\n  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n"
                        "  %6:i32 = zext %0\n  %7:i32 = shl %6, %3\n  %8:i32 = zext %0\n  %9:i32 = ashr %8, %5\n"
                        "  %10:i32 = or %7, %9\n  %11:$a = trunc %10\n  ret %11\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t]));
            }
            else
            {
                b2x_def(g, B2X_ANY, "rotl_$a_var", "$a, $a", "$a",
                        "  %2:$a = iconst $b\n  %3:$a = and %1, %2\n  %4:$a = neg %1\n  %5:$a = and %4, %2\n"
                        "  %6:$a = shl %0, %3\n  %7:$a = lshr %0, %5\n  %8:$a = or %6, %7\n  ret %8\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t]));
                b2x_def(g, B2X_ANY, "rotr_$a_var", "$a, $a", "$a",
                        "  %2:$a = iconst $b\n  %3:$a = and %1, %2\n  %4:$a = iconst $c\n  %5:$a = sub %4, %1\n  %6:$a = and %5, %2\n"
                        "  %7:$a = lshr %0, %3\n  %8:$a = shl %0, %6\n  %9:$a = or %7, %8\n  ret %9\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t], rot_w[t]));
                b2x_def(g, B2X_ANY, "rotl_$a_self", "$a", "$a",
                        "  %1:$a = iconst $b\n  %2:$a = and %0, %1\n  %3:$a = neg %0\n  %4:$a = and %3, %1\n"
                        "  %5:$a = shl %0, %2\n  %6:$a = lshr %0, %4\n  %7:$a = or %5, %6\n  ret %7\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t]));
                b2x_def(g, B2X_ANY, "rotl_$a_var_live", "$a, $a", "$a",
                        "  %2:$a = iconst $b\n  %3:$a = and %1, %2\n  %4:$a = neg %1\n  %5:$a = and %4, %2\n"
                        "  %6:$a = shl %0, %3\n  %7:$a = lshr %0, %5\n  %8:$a = or %6, %7\n  %9:$a = xor %8, %0\n  %10:$a = add %9, %1\n  ret %10\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t]));
                b2x_def(g, B2X_ANY, "rotl_$a_var_xor_no", "$a, $a", "$a",
                        "  %2:$a = iconst $b\n  %3:$a = and %1, %2\n  %4:$a = neg %1\n  %5:$a = and %4, %2\n"
                        "  %6:$a = shl %0, %3\n  %7:$a = lshr %0, %5\n  %8:$a = xor %6, %7\n  ret %8\n",
                        BUSTER_B2X_ARGS(ty, rot_m[t]));
            }
        }
        b2x_def(g, B2X_ANY, "neg_$a", "$a", "$a", "  %1:$a = neg %0\n  ret %1\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "not_$a", "$a", "$a", "  %1:$a = not %0\n  ret %1\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "neg_$a_live", "$a", "$a", "  %1:$a = neg %0\n  %2:$a = not %0\n  %3:$a = mul %1, %2\n  %4:$a = xor %3, %0\n  ret %4\n", BUSTER_B2X_ARGS(ty));
        for (uint32_t s = 0u; s < 3u; s += 1u)
        {
            if (s == 0u || t >= 2u)
            {
                b2x_def(g, B2X_SHIFT, "$a_$b", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(shifts[s], ty));
            }
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                b2x_def(g, B2X_ANY, "$a_$b_by_$c", "$b", "$b", "  %1:$b = iconst $c\n  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(shifts[s], ty, by[c]));
            }
        }
        for (uint32_t d = 0u; d < 4u && t >= 2u; d += 1u)
        {
            b2x_def(g, B2X_DIVIDE, "$a_$b", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(divs[d], ty));
            b2x_def(g, B2X_DIVIDE, "$a_$b_live", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  %3:$b = mul %2, %1\n  %4:$b = sub %0, %3\n  ret %4\n",
                    BUSTER_B2X_ARGS(divs[d], ty));
            // The divisor in rdx, where the ABI puts a third argument and the division its remainder.
            b2x_def(g, B2X_DIVIDE, "$a_$b_rdx", "$b, $b, $b", "$b", "  %3:$b = $a %1, %2\n  %4:$b = xor %3, %0\n  ret %4\n", BUSTER_B2X_ARGS(divs[d], ty));
            // Both orders, with a use of the first result before the second row, and another after it.
            b2x_def(g, B2X_DIVIDE, "$a_$c_$b", "$b, $b, $b", "$b",
                    "  %3:$b = $a %1, %2\n  %4:$b = xor %3, %0\n  %5:$b = $c %1, %2\n  %6:$b = sub %4, %5\n  %7:$b = add %6, %3\n  ret %7\n",
                    BUSTER_B2X_ARGS(divs[d], ty, divs[d ^ 2u]));
        }
    }
    static const char* const wide_by[4] = { "1", "63", "64", "100" };
    for (uint32_t o = 0u; o < 6u; o += 1u)
    {
        b2x_def(g, B2X_ANY, "$a_i128", "i64, i64, i64", "void", BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("5", "2", "0") "  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
                BUSTER_B2X_ARGS(ops[o]));
        b2x_def(g, B2X_ANY, "$a_i128_imm", "i64, i64", "void", BUSTER_B2X_WIDE("4", "0", "1") "  %5:i128 = iconst 1000\n  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
                BUSTER_B2X_ARGS(ops[o]));
        b2x_def(g, B2X_ANY, "$a_i128_ones", "i64, i64", "void",
                BUSTER_B2X_WIDE("4", "0", "1") "  %5:i128 = iconst 0xffffffffffffffff\n  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"), BUSTER_B2X_ARGS(ops[o]));
    }
    for (uint32_t s = 0u; s < 3u; s += 1u)
    {
        for (uint32_t c = 0u; c < 4u; c += 1u)
        {
            b2x_def(g, B2X_ANY, "$a_i128_by_$b", "i64, i64", "void", BUSTER_B2X_WIDE("4", "0", "1") "  %5:i128 = iconst $b\n  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
                    BUSTER_B2X_ARGS(shifts[s], wide_by[c]));
        }
        b2x_def(g, B2X_SHIFT, "$a_i128", "i64, i64, i64", "void",
                BUSTER_B2X_WIDE("4", "0", "1") "  %5:i128 = zext %2\n  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"), BUSTER_B2X_ARGS(shifts[s]));
    }
    for (uint32_t d = 0u; d < 4u; d += 1u)
    {
        // The divisor is never 0, and -1 only where the dividend isn't the least value.
        b2x_def(g, B2X_ANY, "$a_i128", "i64, i64, i64", "void",
                "  %3:i64 = iconst 1\n  %7:i64 = or %0, %3\n" BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("5", "7", "2") "  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
                BUSTER_B2X_ARGS(divs[d]));
        b2x_def(g, B2X_ANY, "$a_i128_small", "i64, i64, i32", "void",
                "  %3:i32 = iconst 1\n  %7:i32 = or %2, %3\n  %5:i128 = sext %7\n  %9:i64 = iconst 1\n  %8:i64 = or %0, %9\n" BUSTER_B2X_WIDE("4", "8", "1") "  %6:i128 = $a %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
                BUSTER_B2X_ARGS(divs[d]));
    }
    b2x_def(g, B2X_ANY, "neg_i128", "i64, i64", "void", BUSTER_B2X_WIDE("4", "0", "1") "  %6:i128 = neg %4\n" BUSTER_B2X_WIDE_OUT("6"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "not_i128", "i64, i64", "void", BUSTER_B2X_WIDE("4", "0", "1") "  %6:i128 = not %4\n" BUSTER_B2X_WIDE_OUT("6"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "halves_i128", "i64, i64", "i64",
            BUSTER_B2X_WIDE("4", "0", "1") "  %5:i64 = i128.lo %4\n  %6:i64 = i128.hi %4\n  %7:i64 = sub %5, %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
}

// The instructions that C has no operator for. A zero has no index of its first or last bit, so those two take none.
static void b2x_gen_x86(B2xGen* g)
{
    static const char* const types[2] = { "i32", "i64" };
    static const char* const one[4] = { "tzcnt", "lzcnt", "popcnt", "bswap" };
    static const char* const some[2] = { "bsf", "bsr" };
    static const char* const set[2] = { "0x8000000", "1" };
    static const char* const lines[4] = { "prefetchnta", "prefetcht2", "prefetcht1", "prefetcht0" };
    for (uint32_t t = 0u; t < 2u; t += 1u)
    {
        const char* const ty = types[t];
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            b2x_def(g, B2X_ANY, "$a_$b", "$b", "$b", "  %1:$b = x86.un $a %0\n  ret %1\n", BUSTER_B2X_ARGS(one[i], ty));
            b2x_def(g, B2X_ANY, "$a_$b_live", "$b, $b", "$b", "  %2:$b = x86.un $a %0\n  %3:$b = sub %2, %0\n  %4:$b = x86.un $a %1\n  %5:$b = xor %3, %4\n  ret %5\n",
                    BUSTER_B2X_ARGS(one[i], ty));
        }
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            b2x_def(g, B2X_ANY, "$a_$b", "$b", "$b", "  %1:$b = iconst $c\n  %2:$b = or %0, %1\n  %3:$b = x86.un $a %2\n  %4:$b = sub %3, %0\n  ret %4\n",
                    BUSTER_B2X_ARGS(some[i], ty, set[i]));
        }
        // The square root of a float or double, and each as an integer in the rounding mode that there is.
        const char* const real[3] = { b2x_reals[t], t == 0u ? "cvtss2si" : "cvtsd2si", NULL };
        b2x_def(g, B2X_ANY, "sqrt_$a", "$a, $a", "$a", "  %2:$a = x86.un sqrt %0\n  %3:$a = fsub %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(real[0]));
        b2x_def(g, B2X_ANY, "$b", "$a, i64", "i64", "  %2:i64 = x86.un $b %0\n  %3:i64 = xor %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(real[0], real[1]));
        b2x_def(g, B2X_ANY, "bzhi_$a", "$a, $a", "$a", "  %2:$a = x86.bin bzhi %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "bzhi_$a_live", "$a, $a", "$a", "  %2:$a = x86.bin bzhi %1, %0\n  %3:$a = sub %2, %0\n  %4:$a = xor %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ty));
    }
    // These leave memory alone, and what is loaded after them is what was there.
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        b2x_def(g, B2X_MEMORY, "$a_load", "ptr, i64", "i64", "  x86.sys $a %0\n  %2:i64 = load %0 align 1 alias 0\n  %3:i64 = xor %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(lines[i]));
    }
    b2x_def(g, B2X_MEMORY, "keep_store", "ptr, i64", "i64", "  store %0, %1 align 1 alias 0\n  x86.sys keep %0\n  inline_asm\n  inline_asm pause\n  %2:i64 = load %0 align 1 alias 0\n  %3:i64 = add %2, %1\n  ret %3\n",
            BUSTER_B2X_ARGS(""));
}

// System calls and the thread pointer (#6094). The calls are the ones that wf_interp_syscall answers, and the native code makes them, too:
// one that no kernel has, with each number of arguments, whose registers the checker looks at, then two that read all six between them.
static void b2x_gen_syscalls(B2xGen* g)
{
    // Every parameter comes in another register than its argument wants, and lives on.
    static const char* const given[7] = { "%9", "%9, %5", "%9, %5, %4", "%9, %5, %4, %3", "%9, %2, %1, %0, %3", "%9, %1, %2, %5, %0, %3", "%9, %5, %4, %3, %2, %1, %0" };
    static const char* const counts[7] = { "0", "1", "2", "3", "4", "5", "6" };
    for (uint32_t n = 0u; n < 7u; n += 1u)
    {
        b2x_def(g, B2X_RANDOM, "syscall_none_$a", "i64, i64, i64, i64, i64, i64", "i64",
                "  %6:i64 = iconst 0xffff\n  %7:i64 = iconst 0x1000\n  %8:i64 = and %0, %6\n  %9:i64 = add %8, %7\n  %10:i64 = syscall ($b)\n  %11:i64 = sub %10, %0\n"
                "  %12:i64 = xor %11, %1\n  %13:i64 = sub %12, %2\n  %14:i64 = xor %13, %3\n  %15:i64 = sub %14, %4\n  %16:i64 = xor %15, %5\n  ret %16\n",
                BUSTER_B2X_ARGS(counts[n], given[n]));
    }
    // futex(&a, FUTEX_WAKE_OP_PRIVATE, %0, %1, &b, op): nobody waits, and b changes by the operation and operand in op.
    b2x_def(g, B2X_RANDOM, "syscall_wake_op", "i64, i64, i64", "i64",
            "  %3:ptr = alloca size 8 align 8\n  %4:i64 = iconst 4\n  %5:ptr = ptradd %3, %4\n  %6:i32 = trunc %0\n  store %3, %6 align 4 alias 0\n  %7:i32 = trunc %1\n"
            "  store %5, %7 align 4 alias 0\n  %8:i64 = ptrtoint %3\n  %9:i64 = ptrtoint %5\n  %10:i64 = iconst 0x77ffffff\n  %11:i64 = and %2, %10\n  %12:i64 = iconst 202\n"
            "  %13:i64 = iconst 133\n  %14:i64 = syscall (%12, %8, %13, %0, %1, %9, %11)\n  %15:i64 = load %3 align 8 alias 0\n  %16:i64 = mul %14, %13\n  %17:i64 = add %15, %16\n  ret %17\n",
            BUSTER_B2X_ARGS(""));
    // rt_sigprocmask(SIG_BLOCK, 0, &old, size), where the size is right or 0, which it refuses.
    b2x_def(g, B2X_RANDOM, "syscall_old_mask", "i64, i64", "i64",
            "  %2:ptr = alloca size 16 align 8\n  store %2, %0 align 8 alias 0\n  %3:i64 = iconst 8\n  %4:ptr = ptradd %2, %3\n  store %4, %1 align 8 alias 0\n  %5:i64 = ptrtoint %4\n"
            "  %6:i64 = iconst 14\n  %7:i64 = iconst 0\n  %8:i64 = and %1, %3\n  %9:i64 = syscall (%6, %7, %7, %5, %8)\n  %10:i64 = load %2 align 8 alias 0\n  %11:i64 = load %4 align 8 alias 0\n"
            "  %12:i64 = sub %10, %11\n  %13:i64 = mul %12, %3\n  %14:i64 = xor %13, %9\n  ret %14\n",
            BUSTER_B2X_ARGS(""));
    // The kernel's own registers hold values of the loop, some of them doubles. Nothing but the result may come from rcx or r11.
    b2x_def(g, B2X_RANDOM, "syscall_loop", "i64, i64, i64, f64", "i64",
            "  %4:i64 = iconst 7\n  %5:i64 = and %2, %4\n  %6:i64 = iconst 0\n  %7:i64 = iconst 0x2000\n  %8:i64 = iconst 1\n  br bb1\nbb1:\n  %10:i64 = phi2 %6, %20\n  %11:i64 = phi2 %0, %15\n"
            "  %12:f64 = phi2 %3, %16\n  %13:i64 = add %7, %10\n  %14:i64 = syscall (%13, %11, %1, %10, %0, %2, %11)\n  %15:i64 = sub %14, %11\n  %16:f64 = fneg %12\n  %20:i64 = add %10, %8\n"
            "  %21:i1 = icmp ult %20, %5\n  cond_br %21, bb1, bb2\nbb2:\n  %22:i64 = bitcast %16\n  %23:i64 = xor %22, %15\n  %24:i64 = sub %23, %1\n  ret %24\n",
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "thread_pointer", "i64", "i64", "  %1:i64 = x86.nul fs0\n  %2:i64 = sub %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(""));
    // A volatile one that nobody reads is still there, and the load before it isn't put into the operation behind it.
    b2x_def(g, B2X_MEMORY, "thread_pointer_volatile", "ptr, i64", "i64",
            "  %2:i64 = load %0 align 1 alias 0\n  %3:i64 = x86.nul.volatile fs0\n  %4:i64 = sub %1, %2\n  ret %4\n", BUSTER_B2X_ARGS(""));
    // More live values than registers: spilled arguments, and a thread pointer in each register or in a slot.
    static const char* const crowded[2] = { "syscall", "thread_pointer" };
    for (uint32_t which = 0u; which < 2u; which += 1u)
    {
        b2x_def(g, B2X_RANDOM, "$a_crowded", "i64, i64", "i64", "  %2:i64 = iconst 0xfff\n  %3:i64 = and %0, %2\n  %4:i64 = iconst 0x3000\n  %5:i64 = add %3, %4\n", BUSTER_B2X_ARGS(crowded[which]));
        g->used -= 2u; // reopen the body
        for (uint32_t k = 0u; k < 18u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 20u + k, k % 3u == 0u ? "mul" : k % 3u == 1u ? "sub" : "xor", k == 0u ? 1u : 19u + k, k % 2u);
            if (which == 1u)
            {
                b2x_put(g, "  %%%u:i64 = x86.nul fs0\n", 40u + k);
            }
        }
        b2x_put(g, which == 0u ? "  %%60:i64 = syscall (%%5, %%20, %%37, %%21, %%36, %%22, %%35)\n" : "  %%60:i64 = x86.nul fs0\n");
        for (uint32_t k = 0u; k < 18u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 61u + k, k % 2u == 0u ? "sub" : "mul", 60u + k, 20u + k);
        }
        uint32_t last = 78u;
        for (uint32_t k = 0u; k < 18u && which == 1u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 80u + k, k % 2u == 0u ? "sub" : "xor", last, 40u + k);
            last = 80u + k;
        }
        b2x_put(g, "  ret %%%u\n}\n", last);
    }
}

static void b2x_gen_compare(B2xGen* g)
{
    static const char* const consts[] = { "0", "1", "0xffffffffffffffff", "0x64", "0x12345678" };
    static const char* const types[5] = { "i8", "i16", "i32", "i64", "ptr" };
    static const char* const picks[8] = { "i8", "i16", "i32", "i64", "f32", "f64", "ptr", "i1" };
#define BUSTER_B2X_ARMS "bb1:\n  %50:i32 = iconst 1\n  ret %50\nbb2:\n  %51:i32 = iconst 2\n  ret %51\n"
    // Branch on the result, including widths which the ALU computes in a wider register (#7132).
    for (uint32_t t = 0u; t < 4u; t += 1u)
    {
        const char* const ty = types[t];
        // Return the live result in one arm so a swapped subtraction is observable even though its zero test is unchanged.
        static const char* const ops[] = { "add", "sub", "and", "or", "xor", "mul" };
        for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(ops); i += 1u)
        {
            b2x_def(g, B2X_ANY, "zero_$a_$b", "$b, $b", "$b",
                    "  %2:$b = $a %0, %1\n  %3:$b = iconst 0\n  %4:i1 = icmp eq %2, %3\n  cond_br %4, bb1, bb2\nbb1:\n  %5:$b = iconst 11\n  ret %5\nbb2:\n  ret %2\n",
                    BUSTER_B2X_ARGS(ops[i], ty));
        }
        static const char* const shifts[] = { "shl", "lshr", "ashr" };
        for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(shifts); i += 1u)
        {
            b2x_def(g, B2X_ANY, "zero_$a_$b", "$b", "i32",
                    "  %1:$b = iconst 3\n  %2:$b = $a %0, %1\n  %3:$b = iconst 0\n  %4:i1 = icmp eq %2, %3\n  cond_br %4, bb1, bb2\n" BUSTER_B2X_ARMS,
                    BUSTER_B2X_ARGS(shifts[i], ty));
        }
        b2x_def(g, B2X_ANY, "nonzero_neg_$a", "$a", "i32",
                "  %1:$a = neg %0\n  %2:$a = iconst 0\n  %3:i1 = icmp ne %2, %1\n  cond_br %3, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(ty));
        // A count of zero preserves the flags of the subtraction, which tests another value.
        b2x_def(g, B2X_ANY, "zero_shift_$a", "$a, $a", "$a",
                "  %2:$a = sub %1, %0\n  %3:$a = iconst 0\n  %4:$a = shl %0, %3\n  %5:i1 = icmp eq %4, %3\n  cond_br %5, bb1, bb2\nbb1:\n  ret %0\nbb2:\n  ret %2\n", BUSTER_B2X_ARGS(ty));
        if (t >= 2u)
        {
            b2x_def(g, B2X_SHIFT, "zero_variable_$a", "$a, $a", "i32",
                    "  %2:$a = shl %0, %1\n  %3:$a = iconst 0\n  %4:i1 = icmp ne %2, %3\n  cond_br %4, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(ty));
        }
    }
    b2x_def(g, B2X_ANY, "zero_clobbered", "i32, i32", "i32",
            "  %2:i32 = iconst 1\n  %3:i32 = sub %0, %2\n  %4:i32 = add %1, %2\n  %5:i32 = iconst 0\n  %6:i1 = icmp ne %3, %5\n  cond_br %6, bb1, bb2\nbb1:\n  ret %3\nbb2:\n  ret %4\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "zero_truncated", "i64", "i32",
            "  %1:i64 = iconst 1\n  %2:i64 = add %0, %1\n  %3:i32 = trunc %2\n  %4:i32 = iconst 0\n  %5:i1 = icmp eq %3, %4\n  cond_br %5, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(""));
    for (uint32_t p = 0u; p < WF_IR_ICMP_COUNT; p += 1u)
    {
        for (uint32_t t = 0u; t < 5u; t += 1u)
        {
            const char* const pr = b2x_icmps[p];
            const char* const ty = types[t];
            b2x_def(g, B2X_ANY, "icmp_$a_$b", "$b, $b", "i32", "  %2:i1 = icmp $a %0, %1\n  %3:i32 = zext %2\n  ret %3\n", BUSTER_B2X_ARGS(pr, ty));
            b2x_def(g, B2X_ANY, "icmp_$a_$b_jcc", "$b, $b", "i32", "  %2:i1 = icmp $a %0, %1\n  cond_br %2, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(pr, ty));
            b2x_def(g, B2X_ANY, "icmp_$a_$b_select", "$b, $b", "$b", "  %2:i1 = icmp $a %0, %1\n  %3:$b = select %2, %1, %0\n  ret %3\n", BUSTER_B2X_ARGS(pr, ty));
            b2x_def(g, B2X_MEMORY, "icmp_$a_$b_rm", "ptr, $b", "i32", "  %2:$b = load %0 align 1 alias 0\n  %3:i1 = icmp $a %1, %2\n  cond_br %3, bb1, bb2\n" BUSTER_B2X_ARMS,
                    BUSTER_B2X_ARGS(pr, ty));
            for (uint32_t c = 0u; c < BUSTER_B2X_COUNT(consts) && t < 4u; c += 1u)
            {
                b2x_def(g, B2X_ANY, "icmp_$a_$b_imm_$c", "$b", "i32", "  %1:$b = iconst $c\n  %2:i1 = icmp $a %0, %1\n  %3:i32 = zext %2\n  ret %3\n",
                        BUSTER_B2X_ARGS(pr, ty, consts[c]));
                b2x_def(g, B2X_ANY, "icmp_$a_$b_jcc_imm_$c", "$b", "i32", "  %1:$b = iconst $c\n  %2:i1 = icmp $a %0, %1\n  cond_br %2, bb1, bb2\n" BUSTER_B2X_ARMS,
                        BUSTER_B2X_ARGS(pr, ty, consts[c]));
                b2x_def(g, B2X_ANY, "icmp_$a_$b_jcc_left_$c", "$b", "i32", "  %1:$b = iconst $c\n  %2:i1 = icmp $a %1, %0\n  cond_br %2, bb1, bb2\n" BUSTER_B2X_ARMS,
                        BUSTER_B2X_ARGS(pr, ty, consts[c]));
            }
            if (t < 4u)
            {
                b2x_def(g, B2X_ANY, "icmp_$a_$b_jcc_and", "$b, $b", "i32",
                        "  %2:$b = and %0, %1\n  %3:$b = iconst 0\n  %4:i1 = icmp $a %2, %3\n  cond_br %4, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(pr, ty));
            }
        }
        for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
        {
            for (uint32_t t = 2u; t < 4u; t += 1u)
            {
                b2x_def(g, B2X_INDEX, "icmp_$a_$d_rm_$b", "ptr, i64, $d", "i32", "$c  %3:$d = load %90 align 1 alias 0\n  %4:i1 = icmp $a %2, %3\n  cond_br %4, bb1, bb2\n" BUSTER_B2X_ARMS,
                        BUSTER_B2X_ARGS(b2x_icmps[p], b2x_addresses[a].name, b2x_addresses[a].rows, b2x_ints[t]));
            }
        }
        b2x_def(g, B2X_ANY, "icmp_$a_i128", "i64, i64, i64", "i32", BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("5", "2", "1") "  %6:i1 = icmp $a %4, %5\n  %7:i32 = zext %6\n  ret %7\n",
                BUSTER_B2X_ARGS(b2x_icmps[p]));
        b2x_def(g, B2X_ANY, "icmp_$a_i128_jcc", "i64, i64, i64", "i32", BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("5", "0", "2") "  %6:i1 = icmp $a %4, %5\n  cond_br %6, bb1, bb2\n" BUSTER_B2X_ARMS,
                BUSTER_B2X_ARGS(b2x_icmps[p]));
    }
    // Each floating predicate over less, equal, greater and NaN on either side, both zeros included.
    for (uint32_t p = 0u; p < WF_IR_FCMP_COUNT; p += 1u)
    {
        for (uint32_t t = 0u; t < 2u; t += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(b2x_fcmps[p], b2x_reals[t]);
            b2x_def(g, B2X_ANY, "fcmp_$a_$b", "$b, $b", "i32", "  %2:i1 = fcmp $a %0, %1\n  %3:i32 = zext %2\n  ret %3\n", args);
            b2x_def(g, B2X_ANY, "fcmp_$a_$b_jcc", "$b, $b", "i32", "  %2:i1 = fcmp $a %0, %1\n  cond_br %2, bb1, bb2\n" BUSTER_B2X_ARMS, args);
            b2x_def(g, B2X_ANY, "fcmp_$a_$b_select", "$b, $b", "$b", "  %2:i1 = fcmp $a %0, %1\n  %3:$b = select %2, %1, %0\n  ret %3\n", args);
            b2x_def(g, B2X_MEMORY, "fcmp_$a_$b_rm", "ptr, $b", "i32", "  %2:$b = load %0 align 1 alias 0\n  %3:i1 = fcmp $a %1, %2\n  cond_br %3, bb1, bb2\n" BUSTER_B2X_ARMS, args);
        }
    }
    for (uint32_t t = 0u; t < 8u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "select_$a", "i1, $a, $a", "$a", "  %3:$a = select %0, %1, %2\n  ret %3\n", BUSTER_B2X_ARGS(picks[t]));
        b2x_def(g, B2X_ANY, "select_$a_icmp", "i32, i32, $a, $a", "$a", "  %4:i1 = icmp slt %0, %1\n  %5:$a = select %4, %2, %3\n  ret %5\n", BUSTER_B2X_ARGS(picks[t]));
        b2x_def(g, B2X_ANY, "select_$a_twice", "i32, i32, $a, $a", "$a",
                "  %4:i1 = icmp ult %0, %1\n  %5:$a = select %4, %2, %3\n  %6:$a = select %4, %3, %2\n  %7:ptr = symaddr @out\n  store %7, %5 align 8 alias 0\n  ret %6\n", BUSTER_B2X_ARGS(picks[t]));
        b2x_def(g, B2X_ANY, "phi_$a", "i1, $a, $a", "$a", "  cond_br %0, bb1, bb2\nbb1:\n  br bb3\nbb2:\n  br bb3\nbb3:\n  %4:$a = phi2 %1, %2\n  ret %4\n", BUSTER_B2X_ARGS(picks[t]));
    }
    b2x_def(g, B2X_ANY, "select_i128", "i1, i64, i64", "void", BUSTER_B2X_WIDE("4", "1", "2") BUSTER_B2X_WIDE("5", "2", "1") "  %6:i128 = select %0, %4, %5\n" BUSTER_B2X_WIDE_OUT("6"),
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "undef_unused", "i1, i32", "i32", "  %2:i32 = undef\n  %3:i32 = select %0, %1, %2\n  %4:i32 = select %0, %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "i1_logic", "i1, i1", "i1", "  %2:i1 = and %0, %1\n  %3:i1 = xor %2, %1\n  %4:i1 = or %3, %0\n  %5:i1 = iconst 1\n  %6:i1 = xor %4, %5\n  ret %6\n",
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "i1_branch", "i1", "i32", "  cond_br %0, bb1, bb2\n" BUSTER_B2X_ARMS, BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "never_unreachable", "i64", "i64", "  %1:i1 = icmp ne %0, %0\n  cond_br %1, bb1, bb2\nbb1:\n  unreachable\nbb2:\n  ret %0\n", BUSTER_B2X_ARGS(""));
}

static void b2x_gen_convert(B2xGen* g)
{
    static const enum B2xInputs fits[2][4] = {
        { B2X_FIT_I8, B2X_FIT_I16, B2X_FIT_I32, B2X_FIT_I64 },
        { B2X_FIT_U8, B2X_FIT_U16, B2X_FIT_U32, B2X_FIT_U64 },
    };
    for (uint32_t to = 0u; to < 4u; to += 1u)
    {
        const char* const ty = b2x_ints[to];
        b2x_def(g, B2X_ANY, "zext_i1_$a", "i1", "$a", "  %1:$a = zext %0\n  ret %1\n", BUSTER_B2X_ARGS(ty));
        for (uint32_t from = 0u; from < to; from += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(b2x_ints[from], ty);
            b2x_def(g, B2X_ANY, "zext_$a_$b", "$a", "$b", "  %1:$b = zext %0\n  ret %1\n", args);
            b2x_def(g, B2X_ANY, "sext_$a_$b", "$a", "$b", "  %1:$b = sext %0\n  ret %1\n", args);
            b2x_def(g, B2X_ANY, "trunc_$b_$a", "$b", "$a", "  %1:$a = trunc %0\n  ret %1\n", args);
            // What was above the width before the truncation must not come back.
            b2x_def(g, B2X_ANY, "trunc_zext_$b_$a", "$b", "$b", "  %1:$a = trunc %0\n  %2:$b = zext %1\n  ret %2\n", args);
            b2x_def(g, B2X_ANY, "add_sext_$a_$b", "$a, $a", "$b", "  %2:$a = add %0, %1\n  %3:$b = sext %2\n  ret %3\n", args);
            for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
            {
                const char* const* const at = BUSTER_B2X_ARGS(b2x_ints[from], ty, b2x_addresses[a].name, b2x_addresses[a].rows);
                b2x_def(g, B2X_INDEX, "zext_$a_$b_rm_$c", "ptr, i64", "$b", "$d  %3:$a = load %90 align 1 alias 0\n  %4:$b = zext %3\n  ret %4\n", at);
                b2x_def(g, B2X_INDEX, "sext_$a_$b_rm_$c", "ptr, i64", "$b", "$d  %3:$a = load %90 align 1 alias 0\n  %4:$b = sext %3\n  ret %4\n", at);
            }
        }
        b2x_def(g, B2X_ANY, "zext_$a_i128", "$a", "void", "  %1:i128 = zext %0\n" BUSTER_B2X_WIDE_OUT("1"), BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "sext_$a_i128", "$a", "void", "  %1:i128 = sext %0\n" BUSTER_B2X_WIDE_OUT("1"), BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "trunc_i128_$a", "i64, i64", "$a", BUSTER_B2X_WIDE("4", "0", "1") "  %5:$a = trunc %4\n  ret %5\n", BUSTER_B2X_ARGS(ty));
        for (uint32_t r = 0u; r < 2u; r += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(ty, b2x_reals[r]);
            b2x_def(g, fits[0][to], "fptosi_$b_$a", "$b", "$a", "  %1:$a = fptosi %0\n  ret %1\n", args);
            b2x_def(g, fits[1][to], "fptoui_$b_$a", "$b", "$a", "  %1:$a = fptoui %0\n  ret %1\n", args);
        }
    }
    for (uint32_t r = 0u; r < 2u; r += 1u)
    {
        const char* const re = b2x_reals[r];
        for (uint32_t from = 2u; from < 4u; from += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(b2x_ints[from], re);
            b2x_def(g, B2X_ANY, "sitofp_$a_$b", "$a", "$b", "  %1:$b = sitofp %0\n  ret %1\n", args);
            b2x_def(g, B2X_ANY, "uitofp_$a_$b", "$a", "$b", "  %1:$b = uitofp %0\n  ret %1\n", args);
        }
        for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
        {
            const char* const* const at = BUSTER_B2X_ARGS(re, b2x_addresses[a].name, b2x_addresses[a].rows);
            b2x_def(g, B2X_INDEX, "sitofp_i32_$a_rm_$b", "ptr, i64", "$a", "$c  %3:i32 = load %90 align 1 alias 0\n  %4:$a = sitofp %3\n  ret %4\n", at);
            b2x_def(g, B2X_INDEX, "sitofp_i64_$a_rm_$b", "ptr, i64", "$a", "$c  %3:i64 = load %90 align 1 alias 0\n  %4:$a = sitofp %3\n  ret %4\n", at);
        }
        // A short, as B1 converts one (#5947).
        b2x_def(g, B2X_INDEX, "sitofp_i16_$a_rm", "ptr", "$a", "  %3:i16 = load %0 align 1 alias 0\n  %4:i32 = sext %3\n  %5:$a = sitofp %4\n  ret %5\n", BUSTER_B2X_ARGS(re));
        // __int128 with a value that has one rounding in both interpreters.
        b2x_def(g, B2X_ANY, "sitofp_i128_$a", "i32", "$a", "  %1:i128 = sext %0\n  %2:$a = sitofp %1\n  ret %2\n", BUSTER_B2X_ARGS(re));
        b2x_def(g, B2X_ANY, "uitofp_i128_$a", "i32", "$a", "  %1:i128 = zext %0\n  %2:$a = uitofp %1\n  ret %2\n", BUSTER_B2X_ARGS(re));
        b2x_def(g, B2X_FIT_I64, "fptosi_$a_i128", "$a", "void", "  %1:i128 = fptosi %0\n" BUSTER_B2X_WIDE_OUT("1"), BUSTER_B2X_ARGS(re));
        b2x_def(g, B2X_FIT_U64, "fptoui_$a_i128", "$a", "void", "  %1:i128 = fptoui %0\n" BUSTER_B2X_WIDE_OUT("1"), BUSTER_B2X_ARGS(re));
    }
    b2x_def(g, B2X_ANY, "fpext", "f32", "f64", "  %1:f64 = fpext %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "fptrunc", "f64", "f32", "  %1:f32 = fptrunc %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
    {
        b2x_def(g, B2X_INDEX, "fpext_rm_$a", "ptr, i64", "f64", "$b  %3:f32 = load %90 align 1 alias 0\n  %4:f64 = fpext %3\n  ret %4\n",
                BUSTER_B2X_ARGS(b2x_addresses[a].name, b2x_addresses[a].rows));
    }
    b2x_def(g, B2X_ANY, "bitcast_i32_f32", "i32", "f32", "  %1:f32 = bitcast %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "bitcast_f32_i32", "f32", "i32", "  %1:i32 = bitcast %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "bitcast_i64_f64", "i64", "f64", "  %1:f64 = bitcast %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "bitcast_f64_i64", "f64", "i64", "  %1:i64 = bitcast %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "ptrtoint_i64", "ptr", "i64", "  %1:i64 = ptrtoint %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "ptrtoint_i32", "ptr", "i32", "  %1:i32 = ptrtoint %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "inttoptr_i64", "i64", "ptr", "  %1:ptr = inttoptr %0\n  ret %1\n", BUSTER_B2X_ARGS(""));
}

static void b2x_gen_float(B2xGen* g)
{
    static const char* const ops[4] = { "fadd", "fsub", "fmul", "fdiv" };
    static const char* const consts[5] = { "0", "0x3ff8000000000000", "0x8000000000000000", "0x7ff0000000000000", "0x3fc00000" };
    for (uint32_t t = 0u; t < 2u; t += 1u)
    {
        const char* const ty = b2x_reals[t];
        for (uint32_t o = 0u; o < 4u; o += 1u)
        {
            b2x_def(g, B2X_ANY, "$a_$b", "$b, $b", "$b", "  %2:$b = $a %0, %1\n  ret %2\n", BUSTER_B2X_ARGS(ops[o], ty));
            b2x_def(g, B2X_ANY, "$a_$b_live", "$b, $b", "$b", "  %2:$b = $a %1, %0\n  %3:$b = fsub %2, %0\n  %4:$b = fmul %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ops[o], ty));
            b2x_def(g, B2X_MEMORY, "$a_$b_mr", "ptr, $b", "$b", "  %3:$b = load %0 align 1 alias 0\n  %4:$b = $a %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ops[o], ty));
            for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
            {
                b2x_def(g, B2X_INDEX, "$a_$b_rm_$c", "ptr, i64, $b", "$b", "$d  %3:$b = load %90 align 1 alias 0\n  %4:$b = $a %2, %3\n  ret %4\n",
                        BUSTER_B2X_ARGS(ops[o], ty, b2x_addresses[a].name, b2x_addresses[a].rows));
            }
        }
        for (uint32_t c = 0u; c < 5u; c += 1u)
        {
            b2x_def(g, B2X_ANY, "fconst_$a_$b", "$a", "$a", "  %1:$a = fconst $b\n  %2:$a = fsub %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(ty, consts[c]));
        }
        b2x_def(g, B2X_ANY, "fneg_$a", "$a", "$a", "  %1:$a = fneg %0\n  ret %1\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_ANY, "fma_$a", "$a, $a, $a", "$a", "  %3:$a = fma %0, %1, %2\n  ret %3\n", BUSTER_B2X_ARGS(ty));
    }
}

static void b2x_gen_memory(B2xGen* g)
{
    static const char* const types[7] = { "i8", "i16", "i32", "i64", "f32", "f64", "ptr" };
    static const char* const consts[4] = { "0", "0x7b", "0xffffffffffffff85", "0x123456789abcdef0" };
    static const char* const rmws[5] = { "add", "sub", "and", "or", "xor" };
    for (uint32_t a = 0u; a < BUSTER_B2X_COUNT(b2x_addresses); a += 1u)
    {
        const B2xAddress* const ad = &b2x_addresses[a];
        for (uint32_t t = 0u; t < 7u; t += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(types[t], ad->name, ad->rows);
            b2x_def(g, B2X_INDEX, "load_$a_$b", "ptr, i64", "$a", "$c  %3:$a = load %90 align 1 alias 0\n  ret %3\n", args);
            b2x_def(g, B2X_INDEX, "store_$a_$b", "ptr, i64, $a", "void", "$c  store %90, %2 align 1 alias 0\n  ret\n", args);
            b2x_def(g, B2X_INDEX, "volatile_$a_$b", "ptr, i64, $a", "$a", "$c  %3:$a = load.volatile %90 align 1 alias 0\n  store.volatile %90, %2 align 1 alias 0\n  ret %3\n", args);
            for (uint32_t c = 0u; c < 4u && t < 4u; c += 1u)
            {
                b2x_def(g, B2X_INDEX, "store_$a_$b_$d", "ptr, i64", "void", "$c  %2:$a = iconst $d\n  store %90, %2 align 1 alias 0\n  ret\n",
                        BUSTER_B2X_ARGS(types[t], ad->name, ad->rows, consts[c]));
            }
        }
        b2x_def(g, B2X_INDEX, "load_i128_$a", "ptr, i64", "void", "$b  %3:i128 = load %90 align 1 alias 0\n" BUSTER_B2X_WIDE_OUT("3"), BUSTER_B2X_ARGS(ad->name, ad->rows));
        for (uint32_t t = 0u; t < 4u; t += 1u)
        {
            for (uint32_t o = 0u; o < 5u; o += 1u)
            {
                const char* const* const args = BUSTER_B2X_ARGS(rmws[o], b2x_ints[t], ad->name, ad->rows);
                b2x_def(g, B2X_INDEX, "rmw_$a_$b_$c", "ptr, i64, $b", "void", "$d  %3:$b = load %90 align 1 alias 0\n  %4:$b = $a %3, %2\n  store %90, %4 align 1 alias 0\n  ret\n", args);
                b2x_def(g, B2X_INDEX, "rmw_$a_$b_$c_imm", "ptr, i64", "void",
                        "$d  %2:$b = iconst 0x55\n  %3:$b = load %90 align 1 alias 0\n  %4:$b = $a %3, %2\n  store %90, %4 align 1 alias 0\n  ret\n", args);
            }
        }
    }
    b2x_def(g, B2X_MEMORY, "rmw_add_right", "ptr, i32", "void", "  %2:i32 = load %0 align 1 alias 0\n  %3:i32 = add %1, %2\n  store %0, %3 align 1 alias 0\n  ret\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "store_i128", "ptr, i64, i64", "void", BUSTER_B2X_WIDE("4", "1", "2") "  store %0, %4 align 1 alias 0\n  ret\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rmw_add_i128", "ptr, i64, i64", "void",
            BUSTER_B2X_WIDE("4", "1", "2") "  %5:i128 = load %0 align 1 alias 0\n  %6:i128 = add %5, %4\n  store %0, %6 align 1 alias 0\n  ret\n", BUSTER_B2X_ARGS(""));
    // A store between a load and its use keeps the load where it was.
    b2x_def(g, B2X_MEMORY, "load_before_store", "ptr, i64", "i64", "  %2:i64 = load %0 align 1 alias 0\n  store %0, %1 align 1 alias 0\n  %3:i64 = add %1, %2\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_INDEX, "address_twice", "ptr, i64", "i64",
            "  %2:i64 = iconst 3\n  %3:i64 = shl %1, %2\n  %4:ptr = ptradd %0, %3\n  %5:i64 = load %4 align 1 alias 0\n  %6:i64 = xor %5, %1\n  store %4, %6 align 1 alias 0\n  ret %5\n", BUSTER_B2X_ARGS(""));
    // Allocas of several sizes and alignments, one of them dead, through folded and through escaped addresses.
    b2x_def(g, B2X_ANY, "allocas", "i32, i64, i8", "i64",
            "  %3:ptr = alloca size 1 align 1\n  %4:ptr = alloca size 12 align 4\n  %5:ptr = alloca size 64 align 32\n  %6:ptr = alloca size 16 align 8\n"
            "  store %3, %2 align 1 alias 0\n  %7:i64 = iconst 8\n  %8:ptr = ptradd %4, %7\n  store %8, %0 align 4 alias 0\n  %9:i64 = iconst 40\n"
            "  %10:ptr = ptradd %6, %9\n  store %6, %1 align 8 alias 0\n  %11:ptr = symaddr @slot\n  store %11, %4 align 8 alias 0\n"
            "  %12:ptr = load %11 align 8 alias 0\n  %13:ptr = ptradd %12, %7\n  %14:i32 = load %13 align 4 alias 0\n  %15:i64 = sext %14\n"
            "  %16:i64 = load %6 align 8 alias 0\n  %17:i8 = load %3 align 1 alias 0\n  %18:i64 = zext %17\n  %19:i64 = mul %15, %16\n  %20:i64 = xor %19, %18\n  ret %20\n",
            BUSTER_B2X_ARGS(""));
    // The address one past a local's end, where nothing lies and where the next local starts (#6566).
    b2x_def(g, B2X_ANY, "frame_end", "i64", "i64",
            "  %1:ptr = alloca size 16 align 8\n  %2:i64 = iconst 16\n  %3:ptr = ptradd %1, %2\n  %4:i64 = ptrtoint %3\n"
            "  %5:i64 = ptrtoint %1\n  %6:i64 = sub %4, %5\n  %7:i64 = xor %0, %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "frame_end_adjacent", "i64", "i64",
            "  %1:ptr = alloca size 8 align 8\n  %2:ptr = alloca size 16 align 8\n  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n"
            "  %5:i64 = ptrtoint %4\n  %6:i64 = ptrtoint %2\n  %7:i64 = sub %5, %6\n"
            "  store %1, %0 align 8 alias 0\n  %8:i64 = load %1 align 8 alias 0\n  %9:i64 = xor %8, %7\n  ret %9\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "frame_end_call", "i64", "i64",
            "  %1:ptr = alloca size 8 align 8\n  %2:ptr = alloca size 16 align 8\n  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n  store %1, %0 align 8 alias 0\n"
            "  %5:i64 = call @h_apart(%4, %2)\n  %6:i64 = load %1 align 8 alias 0\n  %7:i64 = xor %5, %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
    // Ranked frame with >= 6 static locals (> 80 bytes) and frame-to-frame copies (#6314).
    b2x_def(g, B2X_ANY, "frame_rank", "i64", "i64",
            "  %1:ptr = alloca size 160 align 16\n  %2:ptr = alloca size 8 align 8\n  %3:ptr = alloca size 9 align 16\n"
            "  %4:ptr = alloca size 8 align 8\n  %5:ptr = alloca size 32 align 8\n  %6:ptr = alloca size 8 align 8\n"
            "  %7:i64 = iconst 8\n  %8:i64 = iconst 16\n  %9:i64 = iconst 24\n  %10:i64 = iconst 32\n"
            "  %11:i64 = iconst 11\n  %12:i64 = iconst 23\n  %13:i64 = iconst 37\n  %14:i64 = iconst 53\n  %15:i64 = iconst 71\n"
            "  %16:i64 = add %0, %11\n  %17:i64 = add %0, %12\n  %18:i64 = add %0, %13\n  %19:i64 = add %0, %14\n  %20:i64 = add %0, %15\n"
            "  %21:ptr = ptradd %1, %7\n  %22:ptr = ptradd %1, %8\n  %23:ptr = ptradd %1, %9\n  %24:ptr = ptradd %1, %10\n"
            "  store %1, %16 align 8 alias 0\n  store %21, %17 align 8 alias 0\n  store %22, %18 align 8 alias 0\n"
            "  store %23, %19 align 8 alias 0\n  store %24, %20 align 8 alias 0\n"
            "  memcpy %3, %1, %7\n  memcpy %6, %21, %7\n  memcpy %2, %22, %7\n  memcpy %4, %23, %7\n  memcpy %5, %24, %7\n"
            "  %25:i64 = load %6 align 8 alias 0\n  %26:i64 = load %6 align 8 alias 0\n  %27:i64 = load %2 align 8 alias 0\n"
            "  %28:i64 = load %4 align 8 alias 0\n  %29:i64 = load %3 align 8 alias 0\n  %30:i64 = load %5 align 8 alias 0\n"
            "  %31:i64 = add %25, %26\n  %32:i64 = shl %31, %7\n  %33:i64 = add %32, %27\n"
            "  %34:i64 = xor %33, %28\n  %35:i64 = add %34, %29\n  %36:i64 = xor %35, %30\n  ret %36\n", BUSTER_B2X_ARGS(""));
    // Ranked frames across boundary local counts (5, 6, 16, 17, 64, 256, 257) and shapes (align 8/16, mixed, dyn, dead).
    {
        static const uint32_t counts[] = { 5u, 6u, 16u, 17u, 64u, 256u, 257u };
        static const uint32_t sizes[] = { 1u, 7u, 8u, 9u, 15u, 16u, 17u, 24u, 32u, 64u, 96u, 128u, 129u, 160u };
        uint32_t fseed = 6314u;
        for (uint32_t ci = 0u; ci < sizeof(counts) / sizeof(counts[0]); ci += 1u)
        {
            const uint32_t n = counts[ci];
            for (uint32_t shape = 0u; shape < 3u; shape += 1u)
            {
                char name[64];
                snprintf(name, sizeof(name), "frame_rank_%u_%u", n, shape);
                b2x_def(g, B2X_FEW, name, "i64", "i64", "", BUSTER_B2X_ARGS(""));
                g->used -= 2u;
                uint32_t sz[257];
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    fseed = fseed * UINT32_C(1664525) + UINT32_C(1013904223);
                    const uint32_t pick = (fseed >> 8) % (sizeof(sizes) / sizeof(sizes[0]));
                    sz[i] = shape == 0u ? (i == 0u ? 160u : 8u) : shape == 1u ? (8u + (i & 1u) * 8u) : sizes[pick];
                    fseed = fseed * UINT32_C(1664525) + UINT32_C(1013904223);
                    const uint32_t al = shape == 0u ? 8u : shape == 1u ? 16u : (1u << ((fseed >> 8) % 5u));
                    b2x_put(g, "  %%%u:ptr = alloca size %u align %u\n", 1u + i, sz[i], al);
                    if (shape == 2u && (i % 7u) == 3u)
                    {
                        b2x_put(g, "  %%%u:ptr = alloca size 40 align 16\n", 400u + i);
                    }
                }
                if (shape == 1u && n == 16u)
                {
                    b2x_put(g, "  %%800:i64 = iconst 48\n  %%801:ptr = alloca dyn %%800 size 0 align 16\n  store %%801, %%0 align 8 alias 0\n");
                }
                b2x_put(g, "  %%990:i8 = trunc %%0\n  %%991:i8 = add %%990, %%990\n  %%992:i8 = add %%991, %%990\n"
                           "  %%993:i8 = add %%992, %%991\n  %%994:i8 = add %%993, %%991\n  %%995:i8 = iconst 1\n"
                           "  %%996:i8 = add %%993, %%995\n  %%997:i8 = iconst 3\n  %%998:i8 = add %%994, %%997\n");
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    const uint32_t j = 1000u + 10u * i;
                    if (i < 256u)
                    {
                        b2x_put(g, "  %%%u:i8 = iconst %u\n  %%%u:i8 = xor %%990, %%%u\n  store %%%u, %%%u align 1 alias 0\n",
                                j, i, j + 1u, j, i + 1u, j + 1u);
                    }
                    else
                    {
                        b2x_put(g, "  store %%%u, %%996 align 1 alias 0\n", i + 1u);
                    }
                    if (sz[i] > 1u)
                    {
                        b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n",
                                j + 2u, sz[i] - 1u, j + 3u, i + 1u, j + 2u);
                        if (i < 256u)
                        {
                            b2x_put(g, "  %%%u:i8 = iconst %u\n  %%%u:i8 = xor %%992, %%%u\n  store %%%u, %%%u align 1 alias 0\n",
                                    j + 4u, (i ^ 0xA5u) & 255u, j + 5u, j + 4u, j + 3u, j + 5u);
                        }
                        else
                        {
                            b2x_put(g, "  store %%%u, %%998 align 1 alias 0\n", j + 3u);
                        }
                    }
                }
                uint32_t prev = 0u;
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    const uint32_t j = 5000u + 10u * i;
                    const uint32_t k = n - i - 1u;
                    b2x_put(g, "  %%%u:i8 = load %%%u align 1 alias 0\n  %%%u:i64 = zext %%%u\n  %%%u:i64 = add %%%u, %%%u\n",
                            j, k + 1u, j + 2u, j, j + 4u, prev, j + 2u);
                    prev = j + 4u;
                    if (sz[k] > 1u)
                    {
                        b2x_put(g, "  %%%u:i8 = load %%%u align 1 alias 0\n  %%%u:i64 = zext %%%u\n  %%%u:i64 = xor %%%u, %%%u\n",
                                j + 1u, 1003u + 10u * k, j + 3u, j + 1u, j + 5u, prev, j + 3u);
                        prev = j + 5u;
                    }
                }
                if (shape == 1u && n == 16u)
                {
                    b2x_put(g, "  %%8500:i64 = load %%801 align 8 alias 0\n  %%8501:i64 = xor %%%u, %%8500\n", prev);
                    prev = 8501u;
                }
                for (uint32_t r = 0u; r < 6u; r += 1u)
                {
                    const uint32_t j = 9000u + 3u * r;
                    const uint32_t k = r < 2u ? n : (n >= 256u && r < 4u) ? 256u : 1u + (r % n);
                    b2x_put(g, "  %%%u:i8 = load %%%u align 1 alias 0\n  %%%u:i64 = zext %%%u\n  %%%u:i64 = add %%%u, %%%u\n",
                            j, k, j + 1u, j, j + 2u, prev, j + 1u);
                    prev = j + 2u;
                }
                b2x_put(g, "  ret %%%u\n}\n", prev);
            }
        }
    }
    // A vector that starts eight bytes in front of a local, in the one below it, with a mask of the lanes inside.
    g->isa = ", x86-64-v4";
    b2x_def(g, B2X_ANY, "frame_front_masked", "i64", "i64",
            "  %1:ptr = alloca size 16 align 8\n  %2:ptr = alloca size 8 align 8\n  %3:i64 = not %0\n  store %1, %3 align 8 alias 0\n  store %2, %0 align 8 alias 0\n"
            "  %4:i64 = iconst 8\n  %5:ptr = ptradd %1, %4\n  %6:i64 = add %0, %4\n  store %5, %6 align 8 alias 0\n"
            "  %7:i64 = iconst 0xfffffffffffffff8\n  %8:ptr = ptradd %1, %7\n  %9:k8 = iconst 12\n  %10:v128 = vec.load load.d %8, %9 imm 0\n"
            "  %11:ptr = symaddr @out\n  store %11, %10 align 1 alias 0\n  %12:i64 = load %2 align 8 alias 0\n  %13:i64 = load %5 align 8 alias 0\n"
            "  %14:i64 = mul %12, %13\n  ret %14\n", BUSTER_B2X_ARGS(""));
    g->isa = NULL;
    b2x_def(g, B2X_INDEX, "alloca_index", "ptr, i64, i64", "i64",
            "  %3:ptr = alloca size 128 align 16\n  %4:i64 = iconst 64\n  %5:ptr = ptradd %3, %4\n  %6:i64 = iconst 3\n  %7:i64 = shl %1, %6\n  %8:ptr = ptradd %5, %7\n"
            "  store %8, %2 align 8 alias 0\n  %9:i64 = load %8 align 8 alias 0\n  ret %9\n", BUSTER_B2X_ARGS(""));
    // Chained constant-offset addressing and two-load rotations (#6958).
    b2x_def(g, B2X_MEMORY, "chained_load_2hop", "ptr", "i32",
            "  %1:i64 = iconst 48\n  %2:ptr = ptradd %0, %1\n  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n"
            "  %5:i32 = load %4 align 1 alias 0\n  ret %5\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "chained_load_3hop", "ptr", "i32",
            "  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n  %3:i64 = iconst 48\n  %4:ptr = ptradd %2, %3\n"
            "  %5:i64 = iconst 16\n  %6:ptr = ptradd %4, %5\n  %7:i32 = load %6 align 1 alias 0\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "chained_store_2hop", "ptr, i32", "void",
            "  %2:i64 = iconst 48\n  %3:ptr = ptradd %0, %2\n  %4:i64 = iconst 16\n  %5:ptr = ptradd %3, %4\n"
            "  store %5, %1 align 1 alias 0\n  ret\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "chained_global_2hop", "i32", "i32",
            "  %1:ptr = symaddr @buf\n  %2:i64 = iconst 200\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 16\n"
            "  %5:ptr = ptradd %3, %4\n  %6:i32 = load %5 align 1 alias 0\n  %7:i32 = xor %6, %0\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "chained_frame_2hop", "i32", "i32",
            "  %1:ptr = alloca size 96 align 16\n  %2:i64 = iconst 64\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 16\n"
            "  %5:ptr = ptradd %3, %4\n  store %5, %0 align 4 alias 0\n  %6:ptr = ptradd %1, %2\n"
            "  %7:ptr = ptradd %6, %4\n  %8:i32 = load %7 align 4 alias 0\n  ret %8\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_INDEX, "chained_idx_member", "ptr, i64", "i32",
            "  %2:i64 = iconst 7\n  %3:i64 = and %1, %2\n  %4:i64 = iconst 2\n  %5:i64 = shl %3, %4\n"
            "  %6:i64 = iconst 12\n  %7:ptr = ptradd %0, %6\n  %8:ptr = ptradd %7, %5\n"
            "  %9:i32 = load %8 align 1 alias 0\n  ret %9\n", BUSTER_B2X_ARGS(""));
    g->isa = ", x86-64-v4";
    b2x_def(g, B2X_ANY, "chained_vec_global", "i32", "i32",
            "  %1:ptr = symaddr @buf\n  %2:i64 = iconst 64\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 16\n"
            "  %5:ptr = ptradd %3, %4\n  %6:k8 = iconst 15\n  %7:v128 = vec.load load.d %5, %6 imm 0\n"
            "  %8:ptr = symaddr @out\n  %9:i64 = iconst 8\n  %10:ptr = ptradd %8, %9\n  %11:ptr = ptradd %10, %9\n"
            "  vec.store store.d %11, %7, %6 imm 0\n  %12:ptr = symaddr @out\n  %13:i64 = iconst 16\n"
            "  %14:ptr = ptradd %12, %13\n  %15:i32 = load %14 align 1 alias 0\n  %16:i32 = xor %15, %0\n  ret %16\n",
            BUSTER_B2X_ARGS(""));
    g->isa = NULL;
    b2x_def(g, B2X_MEMORY, "rot2_bare_i32", "ptr", "i32",
            "  %1:i32 = load %0 align 1 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
            "  %4:i32 = load %0 align 1 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
            "  %7:i32 = or %3, %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_bare_i64", "ptr", "i64",
            "  %1:i64 = load %0 align 1 alias 0\n  %2:i64 = iconst 13\n  %3:i64 = shl %1, %2\n"
            "  %4:i64 = load %0 align 1 alias 0\n  %5:i64 = iconst 51\n  %6:i64 = lshr %4, %5\n"
            "  %7:i64 = or %6, %3\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_chained_i32", "ptr", "i32",
            "  %1:i64 = iconst 48\n  %2:ptr = ptradd %0, %1\n  %3:i64 = iconst 16\n  %4:ptr = ptradd %2, %3\n"
            "  %5:i32 = load %4 align 1 alias 0\n  %6:i32 = iconst 6\n  %7:i32 = lshr %5, %6\n"
            "  %8:i64 = iconst 48\n  %9:ptr = ptradd %0, %8\n  %10:i64 = iconst 16\n  %11:ptr = ptradd %9, %10\n"
            "  %12:i32 = load %11 align 1 alias 0\n  %13:i32 = iconst 26\n  %14:i32 = shl %12, %13\n"
            "  %15:i32 = or %7, %14\n  ret %15\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "rot2_global_i32", "i32", "i32",
            "  %1:ptr = symaddr @buf\n  %2:i64 = iconst 200\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 16\n"
            "  %5:ptr = ptradd %3, %4\n  %6:i32 = load %5 align 1 alias 0\n  %7:i32 = iconst 6\n  %8:i32 = lshr %6, %7\n"
            "  %9:ptr = symaddr @buf\n  %10:i64 = iconst 216\n  %11:ptr = ptradd %9, %10\n"
            "  %12:i32 = load %11 align 1 alias 0\n  %13:i32 = iconst 26\n  %14:i32 = shl %12, %13\n"
            "  %15:i32 = or %8, %14\n  %16:i32 = xor %15, %0\n  ret %16\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "rot2_frame_i32", "i32", "i32",
            "  %1:ptr = alloca size 64 align 16\n  %2:i64 = iconst 16\n  %3:ptr = ptradd %1, %2\n"
            "  store %3, %0 align 4 alias 0\n  %4:ptr = ptradd %1, %2\n  %5:i32 = load %4 align 4 alias 0\n"
            "  %6:i32 = iconst 11\n  %7:i32 = lshr %5, %6\n  %8:i64 = iconst 12\n  %9:ptr = ptradd %1, %8\n"
            "  %10:i64 = iconst 4\n  %11:ptr = ptradd %9, %10\n  %12:i32 = load %11 align 4 alias 0\n"
            "  %13:i32 = iconst 21\n  %14:i32 = shl %12, %13\n  %15:i32 = or %7, %14\n  ret %15\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_INDEX, "rot2_indexed_i32", "ptr, i32", "i32",
            "  %2:i32 = iconst 15\n  %3:i32 = sub %1, %2\n  %4:i32 = and %3, %2\n  %5:i64 = sext %4\n"
            "  %6:i64 = iconst 2\n  %7:i64 = shl %5, %6\n  %8:i64 = iconst 8\n  %9:ptr = ptradd %0, %8\n"
            "  %10:ptr = ptradd %9, %7\n  %11:i32 = load %10 align 1 alias 0\n  %12:i32 = iconst 7\n"
            "  %13:i32 = lshr %11, %12\n  %14:i32 = iconst 15\n  %15:i32 = sub %1, %14\n  %16:i32 = and %15, %14\n"
            "  %17:i64 = sext %16\n  %18:i64 = iconst 2\n  %19:i64 = shl %17, %18\n  %20:i64 = iconst 8\n"
            "  %21:ptr = ptradd %0, %20\n  %22:ptr = ptradd %21, %19\n  %23:i32 = load %22 align 1 alias 0\n"
            "  %24:i32 = iconst 25\n  %25:i32 = shl %23, %24\n  %26:i32 = or %13, %25\n  ret %26\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_narrow_i16", "ptr", "i16",
            "  %1:i64 = iconst 8\n  %2:ptr = ptradd %0, %1\n  %3:i16 = load %2 align 1 alias 0\n"
            "  %4:i32 = zext %3\n  %5:i32 = iconst 5\n  %6:i32 = shl %4, %5\n"
            "  %7:i64 = iconst 8\n  %8:ptr = ptradd %0, %7\n  %9:i16 = load %8 align 1 alias 0\n"
            "  %10:i32 = zext %9\n  %11:i32 = iconst 11\n  %12:i32 = ashr %10, %11\n"
            "  %13:i32 = or %6, %12\n  %14:i16 = trunc %13\n  ret %14\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_narrow_i8", "ptr", "i8",
            "  %1:i8 = load %0 align 1 alias 0\n  %2:i32 = zext %1\n  %3:i32 = iconst 3\n  %4:i32 = shl %2, %3\n"
            "  %5:i8 = load %0 align 1 alias 0\n  %6:i32 = zext %5\n  %7:i32 = iconst 5\n  %8:i32 = lshr %6, %7\n"
            "  %9:i32 = xor %4, %8\n  %10:i8 = trunc %9\n  ret %10\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_var_i32", "ptr, i32", "i32",
            "  %2:i32 = iconst 31\n  %3:i32 = and %1, %2\n  %4:i32 = neg %1\n  %5:i32 = and %4, %2\n"
            "  %6:i32 = load %0 align 1 alias 0\n  %7:i32 = shl %6, %3\n"
            "  %8:i32 = load %0 align 1 alias 0\n  %9:i32 = lshr %8, %5\n  %10:i32 = or %7, %9\n  ret %10\n",
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_live_first_i32", "ptr", "i32",
            "  %1:i32 = load %0 align 1 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
            "  %4:i32 = load %0 align 1 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
            "  %7:i32 = or %3, %6\n  %8:i32 = add %7, %1\n  ret %8\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_store_after_i32", "ptr, i32", "i32",
            "  %2:i32 = load %0 align 1 alias 0\n  %3:i32 = load %0 align 1 alias 0\n  store %0, %1 align 1 alias 0\n"
            "  %4:i32 = iconst 6\n  %5:i32 = lshr %2, %4\n  %6:i32 = iconst 26\n  %7:i32 = shl %3, %6\n"
            "  %8:i32 = or %5, %7\n  ret %8\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_neg_store_between_i32", "ptr, i32", "i32",
            "  %2:i32 = load %0 align 1 alias 0\n  %3:i32 = iconst 6\n  %4:i32 = lshr %2, %3\n"
            "  store %0, %1 align 1 alias 0\n  %5:i32 = load %0 align 1 alias 0\n  %6:i32 = iconst 26\n"
            "  %7:i32 = shl %5, %6\n  %8:i32 = or %4, %7\n  ret %8\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_neg_volatile_i32", "ptr", "i32",
            "  %1:i32 = load.volatile %0 align 1 alias 0\n  %2:i32 = iconst 6\n  %3:i32 = lshr %1, %2\n"
            "  %4:i32 = load.volatile %0 align 1 alias 0\n  %5:i32 = iconst 26\n  %6:i32 = shl %4, %5\n"
            "  %7:i32 = or %3, %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "rot2_neg_diff_off_i32", "ptr", "i32",
            "  %1:i64 = iconst 16\n  %2:ptr = ptradd %0, %1\n  %3:i32 = load %2 align 1 alias 0\n"
            "  %4:i32 = iconst 6\n  %5:i32 = lshr %3, %4\n  %6:i64 = iconst 20\n  %7:ptr = ptradd %0, %6\n"
            "  %8:i32 = load %7 align 1 alias 0\n  %9:i32 = iconst 26\n  %10:i32 = shl %8, %9\n"
            "  %11:i32 = or %5, %10\n  ret %11\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "alloca_dynamic_call", "i64, i8, i16, i32, i1", "i64",
            "  %5:i64 = iconst 48\n  %6:ptr = alloca dyn %5 size 0 align 16\n  %7:i64 = iconst 8\n  %8:ptr = ptradd %6, %7\n  %9:i64 = not %0\n  %10:i64 = iconst 40\n  %11:ptr = ptradd %6, %10\n"
            "  store %6, %0 align 8 alias 0\n  store %8, %9 align 8 alias 0\n  store %11, %0 align 8 alias 0\n  %12:i16 = call @h_stack(%0, %9, %0, %9, %0, %9, %1, %2, %3, %4, %9)\n"
            "  %13:i64 = load %6 align 8 alias 0\n  %14:i64 = load %8 align 8 alias 0\n  %15:i64 = load %11 align 8 alias 0\n  %16:i64 = sext %12\n  %17:i64 = mul %13, %10\n  %18:i64 = sub %17, %14\n"
            "  %19:i64 = mul %18, %10\n  %20:i64 = sub %19, %15\n  %21:i64 = add %20, %16\n  ret %21\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_INDEX, "alloca_dynamic", "ptr, i64", "i64",
            "  %2:i64 = iconst 32\n  %3:i64 = add %1, %2\n  %4:ptr = alloca dyn %3 size 0 align 16\n  store %4, %1 align 8 alias 0\n  %5:ptr = alloca dyn %2 size 0 align 16\n"
            "  store %5, %3 align 8 alias 0\n  %6:i64 = load %4 align 8 alias 0\n  %7:i64 = load %5 align 8 alias 0\n  %8:i64 = sub %6, %7\n  ret %8\n", BUSTER_B2X_ARGS(""));
    static const char* const lens[5] = { "0", "1", "8", "16", "37" };
    static const char* const blocks[2] = { "memcpy", "memmove" };
    for (uint32_t l = 0u; l < 5u; l += 1u)
    {
        for (uint32_t b = 0u; b < 2u; b += 1u)
        {
            b2x_def(g, B2X_INDEX, "$a_$b", "ptr", "void", "  %1:ptr = symaddr @out\n  %2:i64 = iconst $b\n  $a %1, %0, %2\n  ret\n", BUSTER_B2X_ARGS(blocks[b], lens[l]));
        }
        b2x_def(g, B2X_ANY, "memset_$a", "i32", "void", "  %1:ptr = symaddr @out\n  %2:i64 = iconst $a\n  memset %1, %0, %2\n  ret\n", BUSTER_B2X_ARGS(lens[l]));
        b2x_def(g, B2X_INDEX, "agg_copy_$a", "ptr", "void", "  %1:ptr = symaddr @out\n  %2:agg = agg.load %0 size $a align 1 alias 0\n  agg.store %1, %2 size $a align 1 alias 0\n  ret\n",
                BUSTER_B2X_ARGS(l == 0u ? "24" : lens[l]));
    }
    // The bytes of a vector move 16 at a time from 16 on, in whichever of the three rows says so.
    static const char* const whole[7] = { "3", "15", "16", "17", "31", "32", "33" };
    for (uint32_t l = 0u; l < 7u; l += 1u)
    {
        b2x_def(g, B2X_INDEX, "memcpy_whole_$a", "ptr", "void", "  %1:ptr = symaddr @out\n  %2:i64 = iconst $a\n  memcpy %1, %0, %2 piece 16\n  ret\n", BUSTER_B2X_ARGS(whole[l]));
        b2x_def(g, B2X_INDEX, "agg_whole_$a", "ptr", "void",
                "  %1:ptr = symaddr @big\n  %2:agg = agg.load %0 size $a piece 16 align 1 alias 0\n  agg.store %1, %2 size $a align 1 alias 0\n"
                "  %3:agg = agg.load %1 size $a align 1 alias 0\n  %4:i64 = iconst 40\n  %5:ptr = ptradd %1, %4\n  agg.store %5, %3 size $a piece 16 align 1 alias 0\n  ret\n",
                BUSTER_B2X_ARGS(whole[l]));
    }
    b2x_def(g, B2X_INDEX, "memmove_var", "ptr, i64", "void",
            "  %2:i64 = iconst 8\n  %3:i64 = add %1, %2\n  %4:ptr = ptradd %0, %2\n  memmove %4, %0, %3\n  %5:i32 = trunc %3\n  memmove %0, %4, %5\n  ret\n", BUSTER_B2X_ARGS(""));
    static const char* const subs[7] = { "xchg", "add", "sub", "and", "or", "xor", "nand" };
    for (uint32_t t = 0u; t < 4u; t += 1u)
    {
        const char* const ty = b2x_ints[t];
        b2x_def(g, B2X_MEMORY, "atomic_load_store_$a", "ptr, $a", "$a", "  %2:$a = atomic.load.acquire %0 align 8 alias 0\n  atomic.store.seq_cst %0, %1 align 8 alias 0\n  fence.seq_cst\n  ret %2\n",
                BUSTER_B2X_ARGS(ty));
        for (uint32_t s = 0u; s < 7u; s += 1u)
        {
            b2x_def(g, B2X_MEMORY, "atomic_$a_$b", "ptr, $b", "$b", "  %2:$b = atomic.rmw.seq_cst $a %0, %1 align 8 alias 0\n  %3:$b = add %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(subs[s], ty));
        }
        // Without a reader of the old value, some are one instruction on the operands where they are, which live on.
        for (uint32_t s = 0u; s < BUSTER_B2X_COUNT(subs); s += 1u)
        {
            b2x_def(g, B2X_MEMORY, "atomic_$a_$b_unread", "ptr, $b", "$b", "  %2:$b = atomic.rmw.seq_cst $a %0, %1 align 8 alias 0\n  %3:$b = load %0 align 8 alias 0\n  %4:$b = xor %3, %1\n  ret %4\n",
                    BUSTER_B2X_ARGS(subs[s], ty));
        }
        b2x_def(g, B2X_MEMORY, "atomic_cas_$a", "ptr, $a, $a", "$a", "  %3:$a = atomic.cas.seq_cst %0, %1, %2 align 8 alias 0\n  %4:$a = xor %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ty));
        b2x_def(g, B2X_MEMORY, "atomic_cas_$a_hit", "ptr, $a", "$a",
                "  %2:$a = atomic.load.relaxed %0 align 8 alias 0\n  %3:$a = atomic.cas.seq_cst %0, %2, %1 align 8 alias 0\n  %4:$a = sub %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(ty));
    }
}

static void b2x_gen_calls(B2xGen* g)
{
    // Callees whose result depends on every argument and on its place.
    b2x_put(g, "fn @h_ints(i64, i64, i64, i64, i64, i64, i64, i64, i64) -> i64 [auto] {\nbb0:\n");
    for (uint32_t k = 0u; k < 9u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = param %u\n", k, k);
    }
    b2x_put(g, "  %%20:i64 = iconst 31\n  %%30:i64 = add %%0, %%20\n");
    for (uint32_t k = 1u; k < 9u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%20\n  %%%u:i64 = add %%%u, %%%u\n", 50u + k, 29u + k, 30u + k, 50u + k, k);
    }
    b2x_put(g, "  ret %%38\n}\nfn @h_reals(f64, f64, f64, f64, f64, f64, f64, f64, f64, f64) -> f64 [auto] {\nbb0:\n");
    for (uint32_t k = 0u; k < 10u; k += 1u)
    {
        b2x_put(g, "  %%%u:f64 = param %u\n", k, k);
    }
    for (uint32_t k = 1u; k < 10u; k += 1u)
    {
        b2x_put(g, "  %%%u:f64 = fdiv %%%u, %%%u\n  %%%u:f64 = fsub %%%u, %%%u\n", 50u + k, k == 1u ? 0u : 29u + k, k, 30u + k, 50u + k, k);
    }
    b2x_put(g, "  ret %%39\n}\n"
               "fn @h_mixed(i8, f32, i16, ptr, f64, i1, i32) -> f64 [auto] {\nbb0:\n  %%0:i8 = param 0\n  %%1:f32 = param 1\n  %%2:i16 = param 2\n  %%3:ptr = param 3\n"
               "  %%4:f64 = param 4\n  %%5:i1 = param 5\n  %%6:i32 = param 6\n  %%7:i32 = sext %%0\n  %%8:i32 = zext %%2\n  %%9:i32 = mul %%7, %%8\n  %%10:i32 = select %%5, %%9, %%6\n"
               "  %%11:i32 = load %%3 align 1 alias 0\n  %%12:i32 = xor %%10, %%11\n  %%13:f64 = sitofp %%12\n  %%14:f64 = fpext %%1\n  %%15:f64 = fmul %%13, %%14\n  %%16:f64 = fadd %%15, %%4\n  ret %%16\n}\n"
               "fn @h_three(f64, f64, f64) -> f64 [auto] {\nbb0:\n  %%0:f64 = param 0\n  %%1:f64 = param 1\n  %%2:f64 = param 2\n  %%3:f64 = fdiv %%0, %%1\n  %%4:f64 = fsub %%3, %%2\n  ret %%4\n}\n"
               "fn @h_i8(i8, i8) -> i8 [auto] {\nbb0:\n  %%0:i8 = param 0\n  %%1:i8 = param 1\n  %%2:i8 = mul %%0, %%1\n  %%3:i8 = sub %%2, %%1\n  ret %%3\n}\n"
               "fn @h_i8b(i8, i8) -> i8 [auto] {\nbb0:\n  %%0:i8 = param 0\n  %%1:i8 = param 1\n  %%2:i8 = sub %%0, %%1\n  ret %%2\n}\n"
               "fn @h_i1(i32, i32) -> i1 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:i32 = param 1\n  %%2:i1 = icmp slt %%0, %%1\n  ret %%2\n}\n"
               "fn @h_f32(f32) -> f32 [auto] {\nbb0:\n  %%0:f32 = param 0\n  %%1:f32 = fmul %%0, %%0\n  ret %%1\n}\n"
               "fn @h_stack(i64, i64, i64, i64, i64, i64, i8, i16, i32, i1, i64) -> i16 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n"
               "  %%3:i64 = param 3\n  %%4:i64 = param 4\n  %%5:i64 = param 5\n  %%6:i8 = param 6\n  %%7:i16 = param 7\n  %%8:i32 = param 8\n  %%9:i1 = param 9\n  %%10:i64 = param 10\n"
               "  %%11:i32 = sext %%6\n  %%12:i32 = zext %%7\n  %%13:i32 = mul %%11, %%12\n  %%14:i32 = sub %%13, %%8\n  %%15:i32 = select %%9, %%14, %%12\n  %%16:i32 = trunc %%10\n"
               "  %%17:i32 = xor %%15, %%16\n  %%18:i64 = sub %%0, %%1\n  %%19:i64 = mul %%18, %%2\n  %%20:i64 = sub %%19, %%3\n  %%21:i64 = xor %%20, %%4\n  %%22:i64 = iconst 5\n"
               "  %%23:i64 = lshr %%21, %%22\n  %%24:i64 = sub %%23, %%5\n  %%25:i32 = trunc %%24\n  %%26:i32 = add %%17, %%25\n  %%27:i16 = trunc %%26\n  ret %%27\n}\n"
               "fn @h_store(ptr, i32) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i32 = param 1\n  store %%0, %%1 align 1 alias 0\n  ret\n}\n"
               "fn @h_apart(ptr, ptr) -> i64 [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:ptr = param 1\n  %%2:i64 = ptrtoint %%0\n  %%3:i64 = ptrtoint %%1\n  %%4:i64 = sub %%2, %%3\n  ret %%4\n}\n"
               "fn @h_none() -> void [auto] {\nbb0:\n  ret\n}\n"
               "fn @h_swap(agg 16) -> agg 16 [auto] {\nbb0:\n  %%0:agg = param 0 size 16 abi 5\n  %%1:ptr = alloca size 16 align 8\n  agg.store %%1, %%0 size 16 align 8 alias 0\n  %%2:i64 = iconst 8\n"
               "  %%3:ptr = ptradd %%1, %%2\n  %%4:i64 = load %%1 align 8 alias 0\n  %%5:i64 = load %%3 align 8 alias 0\n  store %%1, %%5 align 8 alias 0\n  store %%3, %%4 align 8 alias 0\n"
               "  %%6:agg = agg.load %%1 size 16 align 8 alias 0\n  ret %%6 abi 5\n}\n"
               "fn @h_var(i32, ...) -> i64 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:ptr = alloca size 24 align 8\n  %%2:ptr = alloca size 24 align 8\n  va_start %%1\n  %%3:i64 = va_arg %%1\n"
               "  va_copy %%2, %%1\n  %%4:f64 = va_arg %%1\n  %%5:i32 = va_arg %%1\n  %%6:f64 = va_arg %%2\n  %%7:i32 = va_arg %%2\n  va_end %%1\n  va_end %%2\n  %%8:i64 = bitcast %%4\n"
               "  %%9:i64 = bitcast %%6\n  %%10:i64 = sub %%8, %%9\n  %%11:i64 = sext %%5\n  %%12:i64 = sext %%7\n  %%13:i64 = mul %%11, %%12\n  %%14:i64 = add %%3, %%13\n  %%15:i64 = add %%14, %%10\n"
               "  %%16:i64 = sext %%0\n  %%17:i64 = xor %%15, %%16\n  ret %%17\n}\n");
    for (uint32_t t = 0u; t < 2u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "ret_signed_$a", "$a, $a", "$a", "  %2:$a = sub %0, %1\n  ret %2 signed\n", BUSTER_B2X_ARGS(b2x_ints[t]));
    }
    b2x_def(g, B2X_ANY, "call_ints", "i64, i64, i64", "i64", "  %3:i64 = iconst 7\n  %4:i64 = call @h_ints(%2, %1, %0, %3, %1, %2, %0, %3, %1)\n  %5:i64 = sub %4, %0\n  ret %5\n", BUSTER_B2X_ARGS(""));
    // The arguments in each other's registers: a parallel copy.
    b2x_def(g, B2X_ANY, "call_rotated", "i64, i64, i64, i64, i64, i64", "i64", "  %6:i64 = call @h_ints(%1, %2, %3, %4, %5, %0, %5, %1, %3)\n  %7:i64 = add %6, %4\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_reals", "f64, f64, f64", "f64", "  %3:f64 = call @h_reals(%1, %0, %2, %1, %0, %2, %0, %1, %2, %0)\n  %4:f64 = fadd %3, %1\n  ret %4\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_reals_swapped", "f64, f64, f64", "f64", "  %3:f64 = call @h_three(%1, %0, %2)\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_reals_const", "f64", "f64", "  %1:f64 = fconst 0x3ff8000000000000\n  %2:f64 = fconst 0x4008000000000000\n  %3:f64 = call @h_three(%1, %0, %2)\n  %4:f64 = call @h_three(%3, %1, %2)\n  ret %4\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_reals_rotated", "f64, f64, f64", "f64", "  %3:f64 = call @h_three(%1, %2, %0)\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "call_mixed", "ptr, i8, i16, f32, f64, i1, i32", "f64", "  %7:f64 = call @h_mixed(%1, %3, %2, %0, %4, %5, %6)\n  %8:f64 = fsub %7, %4\n  ret %8\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_i8", "i8, i8", "i32", "  %2:i8 = call @h_i8(%1, %0)\n  %3:i32 = sext %2\n  %4:i32 = zext %0\n  %5:i32 = add %3, %4\n  ret %5\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_i1", "i32, i32", "i32", "  %2:i1 = call @h_i1(%0, %1)\n  %3:i32 = select %2, %0, %1\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_stack", "i64, i8, i16, i32, i1", "i32",
            "  %10:i64 = neg %0\n  %11:i64 = not %0\n  %12:i64 = mul %0, %0\n  %13:i64 = xor %12, %0\n  %14:i64 = add %12, %11\n  %5:i16 = call @h_stack(%0, %10, %11, %12, %13, %14, %1, %2, %3, %4, %0)\n  %6:i32 = sext %5\n  %7:i32 = sub %6, %3\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_stack_indirect", "i64, i8, i16, i32, i1", "i32",
            "  %10:i64 = neg %0\n  %11:i64 = not %0\n  %12:i64 = mul %0, %0\n  %13:i64 = xor %12, %0\n  %14:i64 = add %12, %11\n  %8:ptr = symaddr @h_stack\n  %5:i16 = call.ind %8(%14, %13, %12, %0, %10, %11, %1, %2, %3, %4, %0)\n  %6:i32 = zext %5\n  %7:i32 = add %6, %3\n  ret %7\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "call_store_indirect", "ptr, i32", "i32", "  %2:ptr = symaddr @h_store\n  call.ind %2(%0, %1)\n  %3:i32 = load %0 align 1 alias 0\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_ints_indirect", "i64, i64", "i64", "  %2:ptr = symaddr @h_ints\n  %3:i64 = call.ind %2(%1, %0, %1, %0, %0, %1, %0, %1, %0)\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_extern_indirect", "i32, f64", "i32", "  %2:ptr = symaddr @fmt\n  %3:ptr = symaddr @printf\n  %4:i32 = call.ind %3(%2, %0, %1) variadic\n  ret %4\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_f32", "f32", "f32", "  %1:f32 = call @h_f32(%0)\n  %2:f32 = fsub %1, %0\n  ret %2\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_none", "i64, f64", "f64", "  call @h_none()\n  %2:f64 = sitofp %0\n  call @h_none()\n  %3:f64 = fadd %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(""));
    // More live values than preserved registers. Two calls share one save. The
    // arguments can read it directly, then the back edge needs registers again.
    b2x_def(g, B2X_ANY, "call_pressure_loop", "i64, i64, i64, i64, i64, i64", "i64",
            "  %6:i64 = iconst 0\n  %7:i64 = iconst 1\n  %8:i64 = iconst 3\n  br bb1\nbb1:\n  %9:i64 = phi2 %6, %17\n  %10:i64 = phi2 %0, %16\n"
            "  %20:i64 = sub %1, %10\n  %21:i64 = sub %2, %20\n  %22:i64 = sub %4, %21\n  %23:i64 = sub %1, %22\n  %24:i64 = sub %2, %23\n"
            "  %11:i64 = sub %5, %24\n  %12:i64 = or %4, %7\n  %13:i64 = udiv %11, %12\n  call @h_none()\n"
            "  %14:i64 = call @h_ints(%5, %0, %13, %1, %4, %3, %2, %10, %5)\n  %15:i64 = sub %13, %14\n  %16:i64 = xor %13, %15\n"
            "  %17:i64 = add %9, %7\n  %18:i1 = icmp ult %17, %8\n  cond_br %18, bb1, bb2\nbb2:\n  %19:i64 = xor %16, %10\n  ret %19\n", BUSTER_B2X_ARGS(""));
    // A clobber can itself read a value used again in a successor. Only one
    // of the two arms needs the store and the reload before its terminator.
    b2x_def(g, B2X_MEMORY, "call_pressure_copy", "ptr, i64, i64, i64, i64, i64, i64", "i64",
            "  %7:i1 = icmp ult %1, %2\n  cond_br %7, bb1, bb2\nbb1:\n  %8:ptr = symaddr @out\n  %9:i64 = iconst 7\n  %17:i64 = and %3, %9\n  memcpy %8, %0, %17\n  br bb2\nbb2:\n"
            "  %10:i64 = load %0 align 1 alias 0\n  %11:i64 = sub %1, %10\n  %12:i64 = sub %2, %11\n  %13:i64 = sub %3, %12\n  %14:i64 = sub %4, %13\n"
            "  %15:i64 = sub %5, %14\n  %16:i64 = sub %6, %15\n  ret %16\n", BUSTER_B2X_ARGS(""));
    // The XOR result is used only by the phi on the edge out of bb1. It
    // has no live-in bit. The exchange rules out rax for the other values.
    b2x_def(g, B2X_MEMORY, "call_pressure_phi", "ptr, i64, i64, i64, i64, i64, i64", "i64",
            "  %7:i1 = icmp ult %1, %2\n  cond_br %7, bb1, bb2\nbb1:\n  %8:i64 = xor %1, %3\n  call @h_none()\n  br bb3\nbb2:\n  br bb3\nbb3:\n"
            "  %9:i64 = phi2 %8, %2\n  %10:i64 = atomic.cas.seq_cst %0, %1, %2 align 8 alias 0\n  %11:i64 = sub %3, %10\n  %12:i64 = sub %4, %11\n"
            "  %13:i64 = sub %5, %12\n  %14:i64 = sub %6, %13\n  %15:i64 = xor %9, %14\n  ret %15\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_indirect", "i1, i8, i8", "i8", "  %3:ptr = symaddr @h_i8\n  %4:ptr = symaddr @h_i8b\n  %5:ptr = select %0, %3, %4\n  %6:i8 = call.ind %5(%2, %1)\n  ret %6\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "call_agg", "ptr", "void", "  %1:agg = agg.load %0 size 16 align 1 alias 0\n  %2:agg = call @h_swap(%1) abi 16:5, 16:5\n  agg.store %0, %2 size 16 align 1 alias 0\n  ret\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_var", "i32, i64, f64", "i64", "  %3:i64 = call @h_var(%0, %1, %2, %0) variadic\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_extern", "i32, f64", "i32", "  %2:ptr = symaddr @fmt\n  %3:i32 = call @printf(%2, %0, %1) variadic\n  %4:ptr = symaddr @fmt\n  %5:i64 = call @strlen(%4)\n  %6:i32 = trunc %5\n  %7:i32 = mul %3, %6\n  ret %7\n",
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "ten_params", "i64, i32, i16, i8, i64, i64, i32, i64, i8, i1", "i64",
            "  %10:i64 = sext %1\n  %11:i64 = zext %2\n  %12:i64 = sext %3\n  %13:i64 = zext %6\n  %14:i64 = sext %8\n  %15:i64 = zext %9\n  %16:i64 = mul %0, %10\n  %17:i64 = sub %16, %11\n"
            "  %18:i64 = mul %17, %12\n  %19:i64 = xor %18, %4\n  %20:i64 = sub %19, %5\n  %21:i64 = mul %20, %13\n  %22:i64 = xor %21, %7\n  %23:i64 = sub %22, %14\n  %24:i64 = add %23, %15\n  ret %24\n",
            BUSTER_B2X_ARGS(""));
}

// How System V passes and returns an aggregate (#5829): a size and a class (enum WfOptAbiClass), and what each case does with
// the bytes that arrive. A class with a padding eightbyte loses the first 8.
typedef struct B2xAggregate B2xAggregate;
struct B2xAggregate
{
    const char* name;
    const char* size;
    const char* cls;
    const char* in_memory; // of a function that returns one
    bool padded;
};

static const B2xAggregate b2x_aggregates[] = {
    { "int3", "3", "4", "", false },          { "int4", "4", "4", "", false },         { "int8", "8", "4", "", false },
    { "int_int12", "12", "5", "", false },    { "int_int16", "16", "5", "", false },   { "sse4", "4", "6", "", false },
    { "sse8", "8", "6", "", false },          { "sse_sse12", "12", "7", "", false },   { "sse_sse16", "16", "7", "", false },
    { "int_sse12", "12", "8", "", false },    { "int_sse16", "16", "8", "", false },   { "sse_int9", "9", "9", "", false },
    { "sse_int16", "16", "9", "", false },    { "pad_int", "16", "10", "", true },     { "pad_sse", "16", "11", "", true },
    { "vec16", "16", "12", "", false },       { "x87", "16", "3", "", false },         { "memory17", "17", "2", "in_memory ", false },
    { "memory64", "64", "2", "in_memory ", false }, { "memory100", "100", "2", "in_memory ", false }, { "memory16", "32", "13", "in_memory ", false },
    { "memory32", "32", "14", "in_memory ", false }, { "memory64_at64", "64", "15", "in_memory ", false }, { "memory96_at32", "96", "14", "in_memory ", false },
    { "vec32", "32", "16", "", false },       { "vec64", "64", "17", "", false },
};

// Rows that put aggregate %VALUE, which arrived, in the K-th 128 bytes of @big: a padded one's second eightbyte alone, by way
// of an alloca whose first is then written over.
static void b2x_keep_aggregate(char* out, size_t room, const B2xAggregate* a, uint32_t value, uint32_t k)
{
    const uint32_t t = 200u + 10u * k;
    const int n = snprintf(out, room, "  %%%u:ptr = symaddr @big\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n", t, t + 1u, 128u * k, t + 2u, t, t + 1u);
    if (a->padded)
    {
        snprintf(out + n, room - (size_t)n,
                 "  %%%u:ptr = alloca size %s align 16\n  agg.store %%%u, %%%u size %s align 8 alias 0\n  %%%u:i64 = iconst 8\n  %%%u:ptr = ptradd %%%u, %%%u\n  %%%u:i64 = load %%%u align 8 alias 0\n"
                 "  store %%%u, %%%u align 8 alias 0\n  store %%%u, %%%u align 8 alias 0\n",
                 t + 3u, a->size, t + 3u, value, a->size, t + 4u, t + 5u, t + 3u, t + 4u, t + 6u, t + 5u, t + 3u, t + 6u, t + 2u, t + 6u);
    }
    else
    {
        snprintf(out + n, room - (size_t)n, "  agg.store %%%u, %%%u size %s align 1 alias 0\n", t + 2u, value, a->size);
    }
}

// Choose the pointer and make the narrow argument after the twelve integers
// are live. The second call takes both from slots, and constants as well.
static void b2x_gen_crowded_calls(B2xGen* g)
{
    static const char* const results[3] = { "i64", "i32", "void" };
    for (uint32_t r = 0u; r < 3u; r += 1u)
    {
        for (uint32_t which = 0u; which < 2u; which += 1u)
        {
            b2x_put(g, "fn @h_crowd_%s_%u(i8, i16, i32, ptr, i64, i64) -> %s [auto] {\nbb0:\n  %%0:i8 = param 0\n  %%1:i16 = param 1\n  %%2:i32 = param 2\n  %%3:ptr = param 3\n  %%4:i64 = param 4\n"
                       "  %%5:i64 = param 5\n  %%6:i64 = %s %%0\n  %%7:i64 = %s %%1\n  %%8:i64 = sext %%2\n  %%9:i64 = iconst 3\n  %%10:i64 = mul %%6, %%9\n  %%11:i64 = sub %%10, %%7\n"
                       "  %%12:i64 = mul %%11, %%9\n  %%13:i64 = sub %%12, %%8\n  %%14:i64 = mul %%13, %%9\n  %%15:i64 = sub %%14, %%4\n  %%16:i64 = load %%3 align 1 alias 0\n  %%17:i64 = xor %%15, %%16\n"
                       "  %%18:i64 = mul %%17, %%9\n  %%19:i64 = sub %%18, %%5\n  %%20:ptr = symaddr @slot\n  store %%20, %%19 align 8 alias 0\n  %%21:i32 = trunc %%19\n",
                    results[r], which, results[r], which == 0u ? "sext" : "zext", which == 0u ? "zext" : "sext");
            b2x_put(g, r == 2u ? "  ret\n}\n" : r == 1u ? "  ret %%21\n}\n" : "  ret %%19\n}\n");
        }
        b2x_def(g, B2X_ANY, "call_crowded_$a", "i8, i16, i1, i64, i64, i32", "i64",
                "  %40:ptr = symaddr @mid\n  %41:i32 = iconst 0x1234\n  %42:i64 = iconst 0x123456789a\n  %70:i16 = iconst 0x7531\n", BUSTER_B2X_ARGS(results[r]));
        g->used -= 2u; // reopen the body
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 20u + k, k % 3u == 0u ? "mul" : k % 3u == 1u ? "sub" : "xor", k == 0u ? 3u : 19u + k, 3u + k % 2u);
        }
        b2x_put(g, "  %%6:ptr = symaddr @h_crowd_%s_0\n  %%7:ptr = symaddr @h_crowd_%s_1\n  %%8:ptr = select %%2, %%6, %%7\n"
                   "  %%71:i16 = xor %%1, %%70\n  %%72:i8 = iconst 0x85\n", results[r], results[r]);
        b2x_put(g, "  %%39:ptr = symaddr @big\n  store %%39, %%40 align 8 alias 0\n  %%38:i32 = mul %%41, %%5\n  %%37:i64 = iconst 8\n  %%36:ptr = ptradd %%39, %%37\n  store %%36, %%38 align 4 alias 0\n  call @h_none()\n");
        b2x_put(g, r == 2u   ? "  call.ind %%8(%%0, %%71, %%41, %%40, %%42, %%20) signed 2\n  %%43:i64 = iconst 9\n"
                   : r == 1u ? "  %%43:%s = call.ind %%8(%%72, %%70, %%41, %%40, %%42, %%20) signed 1\n"
                             : "  %%43:%s = call.ind %%8(%%0, %%71, %%41, %%40, %%42, %%20) signed 1\n", results[r]);
        b2x_put(g, r == 1u ? "  %%44:i64 = sext %%43\n" : "  %%44:i64 = add %%43, %%4\n");
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 45u + k, k % 2u == 0u ? "sub" : "mul", 44u + k, 20u + k);
        }
        b2x_put(g, "  %%60:i64 = sext %%5\n  %%61:i64 = sub %%56, %%60\n  %%62:i64 = sext %%0\n  %%63:i64 = xor %%61, %%62\n  %%64:i64 = zext %%1\n  %%65:i64 = sub %%63, %%64\n  ret %%65\n}\n");
    }
}

// Aggregates in variables (#6086), whose registers B2 may store there and load from there, without a copy. Each variable is written
// after it was passed, and each of a function's two parameters too, so a place that two of them shared would show. $g is the
// offset of a byte that arrives in every class. The variables are compared in the end, and no register brings a padding eightbyte, so
// $e and $h write over it.
static void b2x_gen_homes(B2xGen* g, const B2xAggregate* a)
{
    const char* const* const args = BUSTER_B2X_ARGS(a->name, a->size, a->cls, a->in_memory, a->padded ? "  store %3, %4 align 8 alias 0\n  store %9, %4 align 8 alias 0\n" : "",
                                                    g->isa != NULL ? g->isa : "", a->padded ? "8" : "0",
                                                    a->padded ? "  store %3, %5 align 8 alias 0\n  store %4, %5 align 8 alias 0\n" : "");
    // A parameter in its variable, which the function changes; the result is one of the two variables.
    b2x_fill(g, "fn @h_home_$a(agg $b, i64, agg $b) -> agg $b $d[auto$f] {\nbb0:\n  %0:agg = param 0 size $b abi $c\n  %1:i64 = param 1\n  %2:agg = param 2 size $b abi $c\n"
                "  %3:ptr = alloca size $b align 8\n  agg.store %3, %0 size $b align 8 alias 0\n  %4:ptr = alloca size $b align 8\n  agg.store %4, %2 size $b align 8 alias 0\n"
                "  %5:i64 = iconst $g\n  %6:ptr = ptradd %3, %5\n  %7:ptr = ptradd %4, %5\n  %8:i8 = trunc %1\n  store %6, %8 align 1 alias 0\n$h  %9:i8 = load %7 align 1 alias 0\n"
                "  %10:ptr = symaddr @slot\n  store %10, %9 align 1 alias 0\n  %11:i64 = iconst 0\n  %12:i1 = icmp slt %1, %11\n  cond_br %12, bb1, bb2\n"
                "bb1:\n  %13:agg = agg.load %3 size $b align 8 alias 0\n  ret %13 abi $c\nbb2:\n  %14:agg = agg.load %4 size $b align 8 alias 0\n  ret %14 abi $c\n}\n"
                // One parameter in two variables; the first is changed, the second returned after a store that could be to it.
                "fn @h_twice_$a(agg $b, i8, ptr) -> agg $b $d[auto$f] {\nbb0:\n  %0:agg = param 0 size $b abi $c\n  %1:i8 = param 1\n  %2:ptr = param 2\n"
                "  %3:ptr = alloca size $b align 8\n  agg.store %3, %0 size $b align 8 alias 0\n  %4:ptr = alloca size $b align 8\n  agg.store %4, %0 size $b align 8 alias 0\n"
                "  %5:i64 = iconst $g\n  %6:ptr = ptradd %3, %5\n  store %6, %1 align 1 alias 0\n$h  %7:agg = agg.load %4 size $b align 8 alias 0\n  store %2, %1 align 1 alias 0\n  ret %7 abi $c\n}\n"
                // A variable that is written and read before the parameter goes there, and the same with a part of a variable.
                "fn @h_used_$a(agg $b, i8, agg $b) -> agg $b $d[auto$f] {\nbb0:\n  %0:agg = param 0 size $b abi $c\n  %1:i8 = param 1\n  %2:agg = param 2 size $b abi $c\n"
                "  %3:ptr = alloca size $b align 8\n  %4:i64 = iconst $g\n  %5:ptr = ptradd %3, %4\n  store %5, %1 align 1 alias 0\n  %6:i8 = load %5 align 1 alias 0\n"
                "  agg.store %3, %0 size $b align 8 alias 0\n  %7:ptr = alloca size 136 align 8\n  %8:i64 = iconst 8\n  %18:ptr = ptradd %7, %8\n  %19:ptr = ptradd %18, %4\n  store %19, %1 align 1 alias 0\n"
                "  %20:i8 = load %19 align 1 alias 0\n  %9:ptr = ptradd %7, %8\n  store %7, %4 align 8 alias 0\n"
                "  agg.store %9, %2 size $b align 8 alias 0\n$e  %10:i64 = load %7 align 8 alias 0\n  %21:i8 = trunc %10\n  %11:i8 = xor %20, %21\n  %12:i8 = xor %6, %11\n  %13:ptr = symaddr @slot\n  store %13, %12 align 1 alias 0\n"
                "  %14:i8 = load %5 align 1 alias 0\n  %15:i1 = icmp slt %14, %6\n  cond_br %15, bb1, bb2\n"
                "bb1:\n  %16:agg = agg.load %3 size $b align 8 alias 0\n  ret %16 abi $c\nbb2:\n  %22:ptr = ptradd %7, %8\n  %17:agg = agg.load %22 size $b align 8 alias 0\n  ret %17 abi $c\n}\n",
             args);
    static const char* const variables = "  %50:ptr = alloca size $b align 8\n  %51:ptr = alloca size 136 align 8\n  %52:i64 = iconst 8\n  %53:ptr = ptradd %51, %52\n  %54:ptr = symaddr @buf\n"
                                         "  %55:agg = agg.load %0 size $b align 1 alias 0\n  agg.store %50, %55 size $b align 8 alias 0\n  %56:agg = agg.load %54 size $b align 1 alias 0\n"
                                         "  agg.store %53, %56 size $b align 8 alias 0\n  %57:i64 = iconst $g\n  %58:ptr = ptradd %50, %57\n  %59:ptr = ptradd %53, %57\n  %49:i8 = trunc %1\n  %48:i8 = trunc %2\n";
    char body[4096];
    char first[1024];
    char second[1024];
    char third[1024];
    b2x_keep_aggregate(first, sizeof(first), a, 70u, 0u);
    b2x_keep_aggregate(second, sizeof(second), a, 71u, 1u);
    b2x_keep_aggregate(third, sizeof(third), a, 72u, 2u);
    const char* const over = a->padded ? "  store %50, %2 align 8 alias 0\n  store %53, %2 align 8 alias 0\n" : "";
    // Results in a variable that is an argument, and in a member; each call's arguments come straight from variables.
    snprintf(body, sizeof(body), "%s  %%60:agg = agg.load %%50 size $b align 8 alias 0\n  %%61:agg = agg.load %%53 size $b align 8 alias 0\n"
                                 "  %%62:agg = call @h_home_$a(%%60, %%2, %%61) abi $b:$c, $b:$c, $b:$c\n  agg.store %%50, %%62 size $b align 8 alias 0\n"
                                 "  %%63:agg = agg.load %%53 size $b align 8 alias 0\n  %%64:agg = call @h_twice_$a(%%63, %%49, %%59) abi $b:$c, $b:$c\n  agg.store %%53, %%64 size $b align 8 alias 0\n"
                                 "  %%70:agg = agg.load %%50 size $b align 8 alias 0\n  %%71:agg = agg.load %%53 size $b align 8 alias 0\n%s%s%s  ret %%2\n", variables, first, second, over);
    b2x_def(g, B2X_MEMORY, "agg_home_$a", "ptr, i32, i64, f64", "i64", body, args);
    // A variable that changes between its load and the call, and one that is read, or written, between the call and the store.
    snprintf(body, sizeof(body), "%s  %%60:agg = agg.load %%50 size $b align 8 alias 0\n  store %%58, %%49 align 1 alias 0\n  %%61:agg = agg.load %%53 size $b align 8 alias 0\n"
                                 "  %%62:agg = call @h_used_$a(%%60, %%49, %%61) abi $b:$c, $b:$c, $b:$c\n  %%65:i8 = load %%58 align 1 alias 0\n  agg.store %%50, %%62 size $b align 8 alias 0\n"
                                 "  %%63:agg = agg.load %%50 size $b align 8 alias 0\n  %%64:agg = call @h_twice_$a(%%63, %%65, %%58) abi $b:$c, $b:$c\n  store %%59, %%49 align 1 alias 0\n"
                                 "  %%66:i8 = load %%59 align 1 alias 0\n  agg.store %%53, %%64 size $b align 8 alias 0\n  %%67:ptr = symaddr @mid\n  store %%67, %%66 align 1 alias 0\n"
                                 "  %%70:agg = agg.load %%50 size $b align 8 alias 0\n  %%71:agg = agg.load %%53 size $b align 8 alias 0\n%s%s%s  ret %%2\n", variables, first, second, over);
    b2x_def(g, B2X_MEMORY, "agg_used_$a", "ptr, i32, i64, f64", "i64", body, args);
    // Volatile accesses stay, and a result that two rows read keeps its copy. The second call changes a byte
    // of its argument's home. Observe the first copy restoring it before writing over it again (#6292).
    snprintf(body, sizeof(body), "%s  %%60:agg = agg.load.volatile %%50 size $b align 8 alias 0\n  %%62:agg = call @h_twice_$a(%%60, %%49, %%59) abi $b:$c, $b:$c\n"
                                 "  agg.store.volatile %%50, %%62 size $b align 8 alias 0\n  %%72:agg = agg.load %%50 size $b align 8 alias 0\n%s  %%63:agg = agg.load %%53 size $b align 8 alias 0\n  %%64:agg = call @h_twice_$a(%%63, %%48, %%59) abi $b:$c, $b:$c\n"
                                 "  agg.store %%53, %%64 size $b align 8 alias 0\n  %%65:i8 = load.volatile %%59 align 1 alias 0\n  store %%59, %%48 align 1 alias 0\n  agg.store %%50, %%64 size $b align 8 alias 0\n"
                                 "  %%70:agg = agg.load %%50 size $b align 8 alias 0\n  %%71:agg = agg.load %%53 size $b align 8 alias 0\n%s%s%s  ret %%2\n", variables, third, first, second, over);
    b2x_def(g, B2X_MEMORY, "agg_volatile_$a", "ptr, i32, i64, f64", "i64", body, args);
    // Loaded, passed and returned in one block, but read or stored in another, with a block that uses the variable in between, though
    // its rows come last. (A padded one is kept by way of an alloca, which only the entry block can have.)
    snprintf(body, sizeof(body), "%s  %%60:agg = agg.load %%50 size $b align 8 alias 0\n  %%40:i64 = iconst 0\n  %%41:i1 = icmp slt %%2, %%40\n  cond_br %%41, bb1, bb3\n"
                                 "bb1:\n  %%62:agg = call @h_twice_$a(%%60, %%49, %%59) abi $b:$c, $b:$c\n  cond_br %%41, bb2, bb4\n"
                                 "bb2:\n  agg.store %%50, %%62 size $b align 8 alias 0\n  %%70:agg = agg.load %%50 size $b align 8 alias 0\n  %%71:agg = agg.load %%53 size $b align 8 alias 0\n%s%s%s  ret %%2\n"
                                 "bb3:\n  store %%58, %%48 align 1 alias 0\n  br bb1\n"
                                 "bb4:\n  %%42:i8 = load %%58 align 1 alias 0\n  %%43:ptr = symaddr @mid\n  store %%43, %%42 align 1 alias 0\n  br bb2\n", variables, first, second, over);
    if (!a->padded)
    {
        b2x_def(g, B2X_MEMORY, "agg_across_$a", "ptr, i32, i64, f64", "i64", body, args);
    }
}

static void b2x_gen_aggregates(B2xGen* g)
{
    for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(b2x_aggregates); i += 1u)
    {
        const B2xAggregate* const a = &b2x_aggregates[i];
        char keep[1024];
        char body[2048];
        b2x_keep_aggregate(keep, sizeof(keep), a, 60u, 0u);
        // A ymm or zmm register never has an unnamed argument (#5849).
        const char* const unnamed = strcmp(a->cls, "16") == 0 ? "14" : strcmp(a->cls, "17") == 0 ? "15" : a->cls;
        g->isa = strcmp(a->cls, "16") == 0 ? ", x86-64-v3" : strcmp(a->cls, "17") == 0 ? ", x86-64-v4" : NULL;
        const char* const* const args = BUSTER_B2X_ARGS(a->name, a->size, a->cls, a->in_memory, unnamed, g->isa != NULL ? g->isa : "");
        // One of two aggregates, by the arguments around them; then with no register left for all of one, whose neighbour
        // takes the last.
        b2x_fill(g, "fn @h_pick_$a(i32, agg $b, f64, agg $b, i64) -> agg $b $d[auto$f] {\nbb0:\n  %0:i32 = param 0\n  %1:agg = param 1 size $b abi $c\n  %2:f64 = param 2\n"
                    "  %3:agg = param 3 size $b abi $c\n  %4:i64 = param 4\n  %5:i64 = bitcast %2\n  %6:i64 = sext %0\n  %7:i64 = xor %5, %6\n  %8:i64 = sub %7, %4\n"
                    "  %9:ptr = symaddr @slot\n  store %9, %8 align 8 alias 0\n  %10:i64 = iconst 0\n  %11:i1 = icmp slt %8, %10\n"
                    "  cond_br %11, bb1, bb2\nbb1:\n  ret %1 abi $c\nbb2:\n  ret %3 abi $c\n}\n"
                    "fn @h_late_$a(i64, i64, i64, i64, i64, f64, f64, f64, f64, f64, f64, f64, agg $b, i64, f64, agg $b) -> agg $b $d[auto$f] {\nbb0:\n", args);
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            const bool agg = k == 12u || k == 15u;
            b2x_put(g, agg ? "  %%%u:%s = param %u size %s abi %s\n" : "  %%%u:%s = param %u\n", k, agg ? "agg" : k < 5u || k == 13u ? "i64" : "f64", k, a->size, a->cls);
        }
        b2x_put(g, "  %%20:i64 = iconst 31\n  %%40:i64 = mul %%13, %%20\n");
        for (uint32_t k = 0u; k < 5u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = mul %%%u, %%20\n", 21u + k, 40u + k, k, 41u + k, 21u + k);
        }
        for (uint32_t k = 5u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = fdiv %%%u, %%%u\n  %%%u:f64 = fsub %%%u, %%%u\n", 45u + k, k == 5u ? 14u : 64u + k, k, 65u + k, 45u + k, k);
        }
        b2x_fill(g, "  %80:i64 = bitcast %76\n  %81:i64 = xor %80, %45\n  %82:ptr = symaddr @slot\n  store %82, %81 align 8 alias 0\n  %83:i64 = iconst 0\n  %84:i1 = icmp slt %81, %83\n"
                    "  cond_br %84, bb1, bb2\nbb1:\n  ret %12 abi $c\nbb2:\n  ret %15 abi $c\n}\n"
                    "fn @h_vararg_$a(i32, ...) -> void [auto$f] {\nbb0:\n  %0:i32 = param 0\n  %1:ptr = alloca size 24 align 8\n  va_start %1\n  %2:agg = va_arg %1 size $b abi $e\n"
                    "  %3:f64 = va_arg %1\n  %4:agg = va_arg %1 size $b abi $e\n  %5:i64 = va_arg %1\n  %6:agg = va_arg %1 size $b abi $e\n  %7:agg = va_arg %1 size $b abi $e\n  %8:agg = va_arg %1 size $b abi $e\n"
                    "  va_end %1\n  %9:i64 = bitcast %3\n  %10:i64 = xor %5, %9\n  %11:i64 = sext %0\n  %12:i64 = sub %10, %11\n  %13:ptr = symaddr @slot\n  store %13, %12 align 8 alias 0\n", args);
        static const uint8_t arrived[5] = { 2u, 4u, 6u, 7u, 8u };
        for (uint32_t k = 0u; k < 5u; k += 1u)
        {
            char rows[1024];
            b2x_keep_aggregate(rows, sizeof(rows), a, arrived[k], k);
            b2x_put(g, "%s", rows);
        }
        b2x_put(g, "  ret\n}\n");
        const char* const three = "  %50:agg = agg.load %0 size $b align 1 alias 0\n  %51:ptr = symaddr @buf\n  %52:agg = agg.load %51 size $b align 1 alias 0\n  %53:ptr = symaddr @mid\n"
                                  "  %54:agg = agg.load %53 size $b align 1 alias 0\n";
        snprintf(body, sizeof(body), "%s  %%60:agg = call @h_pick_$a(%%1, %%50, %%3, %%52, %%2) abi $b:$c, $b:$c, $b:$c\n%s  ret %%2\n", three, keep);
        b2x_def(g, B2X_MEMORY, "agg_pick_$a", "ptr, i32, i64, f64", "i64", body, args);
        snprintf(body, sizeof(body), "%s  %%55:ptr = symaddr @h_pick_$a\n  %%60:agg = call.ind %%55(%%1, %%52, %%3, %%50, %%2) abi $b:$c, $b:$c, $b:$c\n%s  ret %%2\n", three, keep);
        b2x_def(g, B2X_MEMORY, "agg_pick_indirect_$a", "ptr, i32, i64, f64", "i64", body, args);
        snprintf(body, sizeof(body), "%s  %%60:agg = call @h_late_$a(%%1, %%2, %%1, %%2, %%2, %%3, %%4, %%3, %%4, %%4, %%3, %%4, %%50, %%1, %%4, %%52) abi $b:$c, $b:$c, $b:$c\n%s  ret %%2\n", three, keep);
        b2x_def(g, B2X_MEMORY, "agg_late_$a", "ptr, i64, i64, f64, f64", "i64", body, args);
        snprintf(body, sizeof(body), "%s  call @h_vararg_$a(%%1, %%50, %%3, %%52, %%2, %%54, %%50, %%52) variadic abi $b:$e, $b:$e, $b:$e, $b:$e, $b:$e\n  ret %%2\n", three);
        b2x_def(g, B2X_MEMORY, "agg_vararg_$a", "ptr, i32, i64, f64", "i64", body, args);
        // With so many other values live that the addresses of the aggregates come from slots.
        snprintf(body, sizeof(body), "%s", "  %50:agg = agg.load %0 size $b align 1 alias 0\n  %51:ptr = symaddr @buf\n  %52:agg = agg.load %51 size $b align 1 alias 0\n");
        b2x_def(g, B2X_MEMORY, "agg_crowded_$a", "ptr, i32, i64, f64", "i64", body, args);
        g->used -= 2u; // reopen the body
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%2\n", 20u + k, k % 3u == 0u ? "mul" : k % 3u == 1u ? "sub" : "xor", k == 0u ? 2u : 19u + k);
        }
        b2x_put(g, "  call @h_none()\n");
        b2x_fill(g, "  %60:agg = call @h_pick_$a(%1, %50, %3, %52, %2) abi $b:$c, $b:$c, $b:$c\n", args);
        b2x_put(g, "%s", keep);
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 70u + k, k % 2u == 0u ? "sub" : "mul", k == 0u ? 2u : 69u + k, 20u + k);
        }
        b2x_put(g, "  ret %%81\n}\n");
        // Copied out of the way of a store to where it came from.
        snprintf(body, sizeof(body), "  %%60:agg = agg.load %%0 size $b align 1 alias 0\n  store %%0, %%1 align 1 alias 0\n%s  ret\n", keep);
        b2x_def(g, B2X_MEMORY, "agg_kept_$a", "ptr, i64", "void", body, args);
        b2x_gen_homes(g, a);
    }
    g->isa = NULL;
    // __int128 in two registers, in one and memory (which System V doesn't split), and in memory; and long double.
    b2x_put(g, "fn @h_wide(i128, i64, i64, i64, i128, i64, i128) -> i128 [auto] {\nbb0:\n  %%0:i128 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n  %%3:i64 = param 3\n  %%4:i128 = param 4\n"
               "  %%5:i64 = param 5\n  %%6:i128 = param 6\n  %%20:i64 = iconst 7\n  %%21:i64 = mul %%1, %%20\n  %%7:i64 = xor %%21, %%2\n  %%8:i64 = sub %%7, %%3\n  %%22:i64 = mul %%8, %%20\n  %%9:i64 = add %%22, %%5\n  %%10:i128 = zext %%9\n  %%11:i128 = sub %%0, %%4\n"
               "  %%12:i128 = xor %%11, %%6\n  %%13:i128 = add %%12, %%10\n  ret %%13\n}\n"
               "fn @h_long(f80, i64, f80, f64) -> f80 [auto] {\nbb0:\n  %%0:f80 = param 0\n  %%1:i64 = param 1\n  %%2:f80 = param 2\n  %%3:f64 = param 3\n  %%4:f80 = sitofp %%1\n  %%5:f80 = fpext %%3\n"
               "  %%6:f80 = fsub %%0, %%2\n  %%7:f80 = fmul %%6, %%5\n  %%8:f80 = fadd %%7, %%4\n  ret %%8\n}\n"
               "fn @h_var_wide(i32, ...) -> i64 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:ptr = alloca size 24 align 8\n  va_start %%1\n  %%2:i128 = va_arg %%1\n  %%3:f80 = va_arg %%1\n  %%4:i64 = va_arg %%1\n"
               "  %%5:i128 = va_arg %%1\n  %%6:i128 = va_arg %%1\n  va_end %%1\n  %%7:f64 = fptrunc %%3\n  %%8:i64 = bitcast %%7\n  %%9:i64 = i128.lo %%2\n  %%10:i64 = i128.hi %%5\n  %%11:i64 = i128.lo %%6\n"
               "  %%16:i128 = xor %%2, %%5\n  %%17:i128 = sub %%16, %%6\n  %%18:ptr = symaddr @out\n  store %%18, %%17 align 16 alias 0\n  %%19:ptr = symaddr @slot\n  store %%19, %%0 align 4 alias 0\n"
               "  %%12:i64 = sub %%8, %%9\n  %%13:i64 = xor %%12, %%10\n  %%14:i64 = add %%13, %%4\n  %%15:i64 = sub %%14, %%11\n  ret %%15\n}\n");
    b2x_def(g, B2X_ANY, "call_wide", "i64, i64, i64", "void", "  %10:i64 = not %0\n  %11:i64 = mul %1, %2\n  %12:i64 = sub %2, %0\n" BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("5", "2", "10")
            BUSTER_B2X_WIDE("6", "11", "2") "  %7:i128 = call @h_wide(%4, %10, %11, %12, %5, %12, %6)\n" BUSTER_B2X_WIDE_OUT("7"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_wide_const", "i64", "void", "  %1:i128 = iconst 0xffffffffffffffff\n  %2:i128 = iconst 77\n  %3:i128 = call @h_wide(%1, %0, %0, %0, %2, %0, %1)\n" BUSTER_B2X_WIDE_OUT("3"),
            BUSTER_B2X_ARGS(""));
    b2x_put(g, "fn @h_var_late(i64, i64, i64, i64, i64, i64, i64, ...) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n  %%3:i64 = param 3\n  %%4:i64 = param 4\n"
               "  %%5:i64 = param 5\n  %%6:i64 = param 6\n  %%7:ptr = alloca size 24 align 8\n  va_start %%7\n  %%8:f80 = va_arg %%7\n  %%9:i64 = va_arg %%7\n  %%10:i128 = va_arg %%7\n"
               "  %%11:f64 = va_arg %%7\n  va_end %%7\n  %%12:f64 = fptrunc %%8\n  %%13:i64 = bitcast %%12\n  %%14:i64 = i128.lo %%10\n  %%15:i64 = i128.hi %%10\n  %%16:i64 = bitcast %%11\n"
               "  %%17:i64 = iconst 7\n  %%30:i64 = mul %%0, %%17\n  %%31:i64 = sub %%30, %%1\n  %%32:i64 = mul %%31, %%17\n  %%33:i64 = sub %%32, %%2\n  %%34:i64 = mul %%33, %%17\n  %%35:i64 = sub %%34, %%3\n"
               "  %%36:i64 = mul %%35, %%17\n  %%37:i64 = sub %%36, %%4\n  %%38:i64 = mul %%37, %%17\n  %%39:i64 = sub %%38, %%5\n  %%40:i64 = mul %%39, %%17\n  %%41:i64 = sub %%40, %%6\n"
               "  %%18:i64 = mul %%41, %%17\n  %%19:i64 = sub %%18, %%9\n  %%20:i64 = mul %%19, %%17\n  %%21:i64 = xor %%20, %%13\n  %%22:i64 = sub %%21, %%14\n  %%23:i64 = mul %%22, %%17\n"
               "  %%24:i64 = xor %%23, %%15\n  %%25:i64 = sub %%24, %%16\n  ret %%25\n}\n");
    b2x_def(g, B2X_ANY, "call_var_late", "i64, f64", "i64", "  %2:i64 = not %0\n  %3:i64 = mul %0, %0\n" BUSTER_B2X_WIDE("4", "3", "0")
            "  %5:f80 = fpext %1\n  %6:i64 = call @h_var_late(%0, %2, %3, %0, %2, %3, %2, %5, %3, %4, %1) variadic\n  ret %6\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_var_wide", "i64, i64, f64", "i64", "  %10:i64 = not %0\n  %11:i64 = mul %1, %0\n" BUSTER_B2X_WIDE("4", "0", "1") BUSTER_B2X_WIDE("8", "11", "10")
            "  %5:f80 = fpext %2\n  %6:i32 = trunc %11\n  %7:i64 = call @h_var_wide(%6, %4, %5, %10, %8, %4) variadic\n  ret %7\n",
            BUSTER_B2X_ARGS(""));
#define BUSTER_B2X_LONG_OUT(id) "  %99:ptr = symaddr @out\n  store %99, %" id " align 16 alias 0\n  ret\n"
    b2x_def(g, B2X_RANDOM, "call_long", "f64, i64, f64", "void", "  %3:f80 = fpext %0\n  %4:f80 = fpext %2\n  %5:f80 = call @h_long(%3, %1, %4, %2)\n" BUSTER_B2X_LONG_OUT("5"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_RANDOM, "call_long_const", "i64, f64", "void",
            "  %2:f80 = fconst 0xc000000000000000 0x0000000000004000\n  %3:f80 = fconst 0x8000000000000000 0x000000000000bfff\n  %4:f80 = call @h_long(%2, %0, %3, %1)\n" BUSTER_B2X_LONG_OUT("4"), BUSTER_B2X_ARGS(""));
    static const char* const fops[4] = { "fadd", "fsub", "fmul", "fdiv" };
    for (uint32_t o = 0u; o < 4u; o += 1u)
    {
        b2x_def(g, B2X_RANDOM, "$a_f80", "f64, f64", "void", "  %2:f80 = fpext %0\n  %3:f80 = fpext %1\n  %4:f80 = $a %2, %3\n" BUSTER_B2X_LONG_OUT("4"), BUSTER_B2X_ARGS(fops[o]));
        b2x_def(g, B2X_RANDOM, "$a_f80_ret", "f64, f64", "f80", "  %2:f80 = fpext %0\n  %3:f80 = fpext %1\n  %4:f80 = $a %2, %3\n  ret %4\n", BUSTER_B2X_ARGS(fops[o]));
    }
    // An integer times 2**-16000, and times 2**-16001: results that differ in the exponent alone, and as a double are 0.
    static const char* const tiny[2][2] = { { "tiny", "0x17f" }, { "tinier", "0x17e" } };
    for (uint32_t t = 0u; t < 2u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "ret_f80_$a", "i64", "f80", "  %1:f80 = fconst 0x8000000000000000 $b\n  %2:f80 = sitofp %0\n  %3:f80 = fmul %2, %1\n  ret %3\n", BUSTER_B2X_ARGS(tiny[t][0], tiny[t][1]));
    }
    b2x_def(g, B2X_ANY, "fneg_f80", "f64", "f64", "  %1:f80 = fpext %0\n  %2:f80 = fneg %1\n  %3:f64 = fptrunc %2\n  ret %3\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_RANDOM, "fma_f80", "f64, f64, f64", "void", "  %3:f80 = fpext %0\n  %4:f80 = fpext %1\n  %5:f80 = fpext %2\n  %6:f80 = fma %3, %4, %5\n" BUSTER_B2X_LONG_OUT("6"), BUSTER_B2X_ARGS(""));
    for (uint32_t p = 0u; p < WF_IR_FCMP_COUNT; p += 1u)
    {
        b2x_def(g, B2X_ANY, "fcmp_$a_f80", "f64, f64", "i32", "  %2:f80 = fpext %0\n  %3:f80 = fpext %1\n  %4:i1 = fcmp $a %2, %3\n  %5:i32 = zext %4\n  ret %5\n", BUSTER_B2X_ARGS(b2x_fcmps[p]));
        b2x_def(g, B2X_ANY, "fcmp_$a_f80_jcc", "f64, f64", "i32", "  %2:f80 = fpext %0\n  %3:f80 = fpext %1\n  %4:i1 = fcmp $a %2, %3\n  cond_br %4, bb1, bb2\n" BUSTER_B2X_ARMS,
                BUSTER_B2X_ARGS(b2x_fcmps[p]));
    }
    b2x_def(g, B2X_ANY, "fpext_f32_f80", "f32", "void", "  %1:f80 = fpext %0\n" BUSTER_B2X_LONG_OUT("1"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "fptrunc_f80_f32", "f64", "f32", "  %1:f80 = fpext %0\n  %2:f32 = fptrunc %1\n  ret %2\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "sitofp_i32_f80", "i32", "void", "  %1:f80 = sitofp %0\n" BUSTER_B2X_LONG_OUT("1"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "sitofp_i64_f80", "i64", "void", "  %1:f80 = sitofp %0\n" BUSTER_B2X_LONG_OUT("1"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "sitofp_i128_f80", "i64", "void", "  %1:i128 = sext %0\n  %2:f80 = sitofp %1\n" BUSTER_B2X_LONG_OUT("2"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "uitofp_i128_f80", "i64", "void", "  %1:i128 = zext %0\n  %2:f80 = uitofp %1\n" BUSTER_B2X_LONG_OUT("2"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_FIT_I64, "fptosi_f80_i128", "f64", "void", "  %1:f80 = fpext %0\n  %2:i128 = fptosi %1\n" BUSTER_B2X_WIDE_OUT("2"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_FIT_U64, "fptoui_f80_i128", "f64", "void", "  %1:f80 = fpext %0\n  %2:i128 = fptoui %1\n" BUSTER_B2X_WIDE_OUT("2"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_FIT_I32, "fptosi_f80_i32", "f64", "i32", "  %1:f80 = fpext %0\n  %2:i32 = fptosi %1\n  ret %2\n", BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_FIT_I64, "fptosi_f80_i64", "f64", "i64", "  %1:f80 = fpext %0\n  %2:i64 = fptosi %1\n  ret %2\n", BUSTER_B2X_ARGS(""));
    // Fills of a constant byte, by stores and by a call.
    static const char* const lens[6] = { "0", "3", "8", "31", "64", "65" };
    static const char* const bytes[3] = { "0", "0xffffffffffffffff", "0x15a" };
    for (uint32_t l = 0u; l < 6u; l += 1u)
    {
        for (uint32_t b = 0u; b < 3u; b += 1u)
        {
            b2x_def(g, B2X_ANY, "fill_$a_$b", "i32", "void", "  %1:ptr = symaddr @mid\n  %2:i64 = iconst $a\n  %3:i32 = iconst $b\n  memset %1, %3, %2\n  ret\n",
                    BUSTER_B2X_ARGS(lens[l], bytes[b]));
            b2x_def(g, B2X_ANY, "fill_frame_$a_$b", "i32", "void",
                    "  %1:ptr = alloca size 80 align 16\n  %2:i64 = iconst $a\n  %3:i32 = iconst $b\n  %4:i64 = iconst 7\n  %5:ptr = ptradd %1, %4\n"
                    "  memset %5, %3, %2\n  br bb1\nbb1:\n  %6:ptr = symaddr @mid\n  memcpy %6, %5, %2\n  ret\n",
                    BUSTER_B2X_ARGS(lens[l], bytes[b]));
        }
    }
}

static void b2x_gen_control(B2xGen* g)
{
    static const char* const types[3] = { "i8", "i32", "i64" };
    for (uint32_t t = 0u; t < 3u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "switch_$a", "$a, i64", "i64",
                "  br_table %0, default bb4 [-2 => bb1, 0 => bb2, 1 => bb3, 2 => bb1, 100 => bb2]\nbb1:\n  %2:i64 = iconst 11\n  %3:i64 = mul %1, %2\n  br bb5\nbb2:\n  br bb5\n"
                "bb3:\n  %4:i64 = iconst 13\n  br bb5\nbb4:\n  %5:i64 = neg %1\n  br bb5\nbb5:\n  %6:i64 = phi %3, %1, %4, %5\n  ret %6\n", BUSTER_B2X_ARGS(types[t]));
    }
    // Ranges of cases with one target, which K-Emit searches. Most of their ends are values that the index takes, as are most of
    // the values beside them.
    static const char* const ranges[3][3] = {
        { "i32", "switch_ranges_i32", "-2147483648 => bb2, -2147483647 => bb2, -128 => bb1, -127 => bb1, -2 => bb3, -1 => bb3, 0 => bb3, 2 => bb3, 3 => bb3, 7 => bb2, 127 => bb3, "
                                      "128 => bb3, 255 => bb1, 32767 => bb2, 32768 => bb2, 65535 => bb3, 2147483646 => bb1, 2147483647 => bb1" },
        // An unsigned index's ascend as unsigned numbers.
        { "i32", "switch_ranges_u32", "0 => bb3, 1 => bb3, 7 => bb2, 127 => bb3, 128 => bb3, 2147483647 => bb1, 2147483648 => bb1, 4294967168 => bb2, 4294967294 => bb3, 4294967295 => bb3" },
        { "i64", "switch_ranges_i64", "-9223372036854775807 => bb1, -2147483648 => bb3, -2147483647 => bb3, -128 => bb1, -2 => bb2, -1 => bb2, 1 => bb1, 2 => bb1, 3 => bb1, 127 => bb3, "
                                      "128 => bb3, 2147483647 => bb2, 2147483648 => bb2, 4294967295 => bb1, 4294967296 => bb1, 1311768467463790320 => bb3, 9223372036854775806 => bb2, "
                                      "9223372036854775807 => bb2" },
    };
    for (uint32_t r = 0u; r < 3u; r += 1u)
    {
        b2x_def(g, B2X_ANY, ranges[r][1], "$a, i64", "i64",
                "  br_table %0, default bb4 [$b]\nbb1:\n  %2:i64 = iconst 11\n  %3:i64 = mul %1, %2\n  br bb5\nbb2:\n  br bb5\n"
                "bb3:\n  %4:i64 = iconst 13\n  br bb5\nbb4:\n  %5:i64 = neg %1\n  br bb5\nbb5:\n  %6:i64 = phi %3, %1, %4, %5\n  ret %6\n", BUSTER_B2X_ARGS(ranges[r][0], ranges[r][2]));
    }
    // Enough cases for a jump table: from -2 to 126, all up to 8 and the even ones above, so that 127 is the first value past its
    // end. A masked index lies inside more often. The last also has the least and the largest value, whose distance is 0 in 64
    // bits (#6144), and must be searched.
    for (uint32_t t = 0u; t < 5u; t += 1u)
    {
        const char* const ty = types[t == 4u ? 2u : 1u + (t & 1u)];
        const bool masked = t == 2u || t == 3u;
        b2x_def(g, B2X_ANY, t == 4u ? "switch_table_ends" : masked ? "switch_table_masked_$a" : "switch_table_$a", "$a, i64", "i64", "", BUSTER_B2X_ARGS(ty));
        g->used -= 2u; // reopen the body
        b2x_put(g, masked ? "  %%7:%s = iconst 127\n  %%8:%s = and %%0, %%7\n  br_table %%8, default bb4 [" : "  br_table %%0, default bb4 [", ty, ty);
        b2x_put(g, t == 4u ? "-9223372036854775808 => bb2, " : "");
        for (int32_t v = -2; v <= 126; v += v < 8 ? 1 : 2)
        {
            b2x_put(g, "%s%d => bb%d", v == -2 ? "" : ", ", v, 1 + (v + 2) * 5 % 3);
        }
        b2x_put(g, t == 4u ? ", 9223372036854775807 => bb3" : "");
        b2x_put(g, "]\nbb1:\n  %%2:i64 = iconst 11\n  %%3:i64 = mul %%1, %%2\n  br bb5\nbb2:\n  br bb5\nbb3:\n  %%4:i64 = iconst 13\n  br bb5\nbb4:\n  %%5:i64 = neg %%1\n  br bb5\n"
                   "bb5:\n  %%6:i64 = phi %%3, %%1, %%4, %%5\n  ret %%6\n}\n");
    }
    b2x_def(g, B2X_ANY, "computed_goto", "i1, i64", "i64",
            "  %2:ptr = blockaddr bb1\n  %3:ptr = blockaddr bb2\n  %4:ptr = select %0, %2, %3\n  indirect_br %4 [bb1, bb2]\nbb1:\n  %5:i64 = neg %1\n  ret %5\nbb2:\n  ret %1\n", BUSTER_B2X_ARGS(""));
    // One indirect jump that several ways lead to, with values that change on them (#6534): b2n_check_gotos looks at the jumps of
    // the first two. A loop, whose first way falls into the jump and whose other one doesn't.
    b2x_def(g, B2X_ANY, "goto_loop", "i64, i64", "i64",
            "  %2:ptr = blockaddr bb2\n  %3:ptr = blockaddr bb3\n  %4:i64 = iconst 7\n  %5:i64 = and %0, %4\n  %6:i64 = iconst 1\n  br bb1\n"
            "bb1:\n  %7:ptr = phi2 %2, %14\n  %8:i64 = phi2 %5, %11\n  %9:i64 = phi2 %1, %12\n  indirect_br %7 [bb2, bb3]\n"
            "bb2 [addr_taken]:\n  %11:i64 = sub %8, %6\n  %12:i64 = add %9, %8\n  %13:i1 = icmp ugt %8, %6\n  %14:ptr = select %13, %2, %3\n  br bb1\n"
            "bb3 [addr_taken]:\n  ret %9\n", BUSTER_B2X_ARGS(""));
    // Sixteen values that change places on one way and live past the jump: the address is in a stack slot.
    // B2X_RANDOM, because some of the moves between slots store a register back to where it was just loaded from.
    b2x_def(g, B2X_RANDOM, "goto_frame", "i1, i64, i64", "i64", "", BUSTER_B2X_ARGS(""));
    g->used -= 2u; // reopen the body
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = add %%%u, %%2\n", 10u + k, k == 0u ? 1u : 9u + k);
    }
    b2x_put(g, "  cond_br %%0, bb1, bb2\nbb1:\n  %%3:ptr = blockaddr bb4\n  br bb3\nbb2:\n  %%4:ptr = blockaddr bb5\n  br bb3\nbb3:\n");
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", 40u + k, 10u + k, 10u + (k + 1u) % 16u);
    }
    b2x_put(g, "  %%5:ptr = phi2 %%3, %%4\n  indirect_br %%5 [bb4, bb5]\nbb4 [addr_taken]:\n");
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = sub %%%u, %%%u\n", 70u + k, 40u + k, k == 0u ? 2u : 69u + k);
    }
    b2x_put(g, "  ret %%85\nbb5 [addr_taken]:\n");
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 100u + k, k % 2u == 0u ? "xor" : "sub", 40u + k, k == 0u ? 1u : 99u + k);
    }
    b2x_put(g, "  ret %%115\n}\n");
    // An addition before the jump, which no way may leave out.
    b2x_def(g, B2X_ANY, "goto_add", "i1, i64", "i64",
            "  cond_br %0, bb1, bb2\nbb1:\n  %2:ptr = blockaddr bb4\n  %3:i64 = iconst 27\n  br bb3\nbb2:\n  %4:ptr = blockaddr bb5\n  br bb3\n"
            "bb3:\n  %5:ptr = phi2 %2, %4\n  %6:i64 = phi2 %3, %1\n  %8:i64 = add %6, %1\n  indirect_br %5 [bb4, bb5]\n"
            "bb4 [addr_taken]:\n  ret %8\nbb5 [addr_taken]:\n  %7:i64 = neg %6\n  ret %7\n", BUSTER_B2X_ARGS(""));
    // Loops whose values change places on the back edge: exchanges, and cycles through memory.
    static const char* const rotated[4] = { "i64", "i32", "f64", "i8" };
    for (uint32_t t = 0u; t < 4u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "loop_swap_$a", "$a, $a, i64", "$a",
                "  %3:i64 = iconst 7\n  %4:i64 = and %2, %3\n  %5:i64 = iconst 0\n  br bb1\nbb1:\n  %6:$a = phi2 %0, %7\n  %7:$a = phi2 %1, %6\n  %8:i64 = phi2 %5, %10\n  %9:i64 = iconst 1\n"
                "  %10:i64 = add %8, %9\n  %11:i1 = icmp ult %10, %4\n  cond_br %11, bb1, bb2\nbb2:\n  ret %6\n", BUSTER_B2X_ARGS(rotated[t]));
        b2x_def(g, B2X_ANY, "loop_rotate_$a", "$a, $a, $a, i64", "$a",
                "  %4:i64 = iconst 7\n  %5:i64 = and %3, %4\n  %6:i64 = iconst 0\n  br bb1\nbb1:\n  %7:$a = phi2 %0, %8\n  %8:$a = phi2 %1, %9\n  %9:$a = phi2 %2, %7\n  %10:i64 = phi2 %6, %12\n"
                "  %11:i64 = iconst 1\n  %12:i64 = add %10, %11\n  %13:i1 = icmp ult %12, %5\n  cond_br %13, bb1, bb2\nbb2:\n  ret %8\n", BUSTER_B2X_ARGS(rotated[t]));
    }
    // Twenty values that live through a loop, each changed by its neighbour: operands folded from their spill slots.
    static const char* const steps[2][6] = { { "add", "sub", "xor", "and", "or", "mul" }, { "fadd", "fsub", "fmul", "fdiv", "fsub", "fadd" } };
    static const char* const crowded[5] = { "i16", "i32", "i64", "f32", "f64" };
    for (uint32_t t = 0u; t < 5u; t += 1u)
    {
        const char* const ty = crowded[t];
        const bool real = t >= 3u;
        b2x_def(g, B2X_RANDOM, "crowded_$a", "$a, $a, i64", "$a", "", BUSTER_B2X_ARGS(ty));
        g->used -= 2u; // reopen the body
        for (uint32_t k = 0u; k < 20u; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 10u + k, ty, steps[real ? 1u : 0u][k % 3u], k == 0u ? 0u : 9u + k, k % 2u);
        }
        b2x_put(g, "  %%4:i64 = iconst 0\n  br bb1\nbb1:\n");
        for (uint32_t k = 0u; k < 20u; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", 40u + k, ty, 10u + k, 70u + k);
        }
        b2x_put(g, "  %%5:i64 = phi2 %%4, %%7\n");
        for (uint32_t k = 0u; k < 20u; k += 1u)
        {
            const uint32_t next = 40u + (k + 7u) % 20u;
            if (k % 6u == 5u && !real)
            {
                b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  %%%u:%s = zext %%%u\n  %%%u:%s = sub %%%u, %%%u\n", 100u + k, b2x_icmps[k % WF_IR_ICMP_COUNT], 40u + k, next, 160u + k, ty, 100u + k, 70u + k, ty,
                        next, 160u + k);
            }
            else if (k % 3u == 2u)
            {
                b2x_put(g, "  %%%u:i1 = %s %s %%%u, %%%u\n  %%%u:%s = select %%%u, %%%u, %%%u\n", 100u + k, real ? "fcmp" : "icmp", real ? "ogt" : b2x_icmps[k % WF_IR_ICMP_COUNT], 40u + k, next, 70u + k, ty, 100u + k, next, 40u + k);
            }
            else
            {
                b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 70u + k, ty, steps[real ? 1u : 0u][(k / 3u + k) % 6u], 40u + k, next);
            }
        }
        b2x_put(g, "  %%6:i64 = iconst 1\n  %%7:i64 = add %%5, %%6\n  %%8:i64 = iconst 4\n  %%9:i1 = icmp ult %%7, %%8\n  cond_br %%9, bb1, bb2\nbb2:\n");
        for (uint32_t k = 1u; k < 20u; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 130u + k, ty, real ? "fsub" : "add", k == 1u ? 70u : 129u + k, 70u + k);
        }
        uint32_t sum = 149u;
        for (uint32_t k = 0u; k < 20u && !real; k += 1u)
        {
            b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  %%%u:%s = zext %%%u\n  %%%u:%s = mul %%%u, %%%u\n  %%%u:%s = sub %%%u, %%%u\n", 200u + k, b2x_icmps[k % WF_IR_ICMP_COUNT], 70u + k, 70u + (k + 9u) % 20u,
                    220u + k, ty, 200u + k, 240u + k, ty, 220u + k, 70u + k, 260u + k, ty, sum, 240u + k);
            sum = 260u + k;
        }
        for (uint32_t k = 0u; k < 20u && real; k += 1u)
        {
            b2x_put(g, "  %%%u:i1 = fcmp oge %%%u, %%%u\n  %%%u:i32 = zext %%%u\n  %%%u:%s = sitofp %%%u\n  %%%u:%s = fsub %%%u, %%%u\n", 200u + k, 70u + k, 70u + (k + 9u) % 20u, 220u + k, 200u + k, 240u + k, ty,
                    220u + k, 260u + k, ty, sum, 240u + k);
            sum = 260u + k;
        }
        b2x_put(g, "  ret %%%u\n}\n", sum);
    }
    b2x_def(g, B2X_ANY, "both_edges", "i1, i64, i64", "i64", "  cond_br %0, bb1#0, bb1#1\nbb1:\n  %3:i64 = phi2 %1, %2\n  ret %3\n", BUSTER_B2X_ARGS(""));
}

static uint32_t b2x_pick(B2xGen* g, uint32_t n)
{
    g->seed ^= g->seed << 13;
    g->seed ^= g->seed >> 7;
    g->seed ^= g->seed << 17;
    return (uint32_t)((g->seed >> 20) % n);
}

// Values of one type that dominate the point the generator is at.
typedef struct B2xPool B2xPool;
struct B2xPool
{
    uint32_t ids[96];
    uint32_t count;
};

static uint32_t b2x_any(B2xGen* g, const B2xPool* p)
{
    return p->ids[b2x_pick(g, p->count)];
}

static void b2x_keep(B2xPool* p, uint32_t id)
{
    if (p->count < 96u)
    {
        p->ids[p->count] = id;
        p->count += 1u;
    }
}

// One random row or a few, from the pools and into them.
static void b2x_random_row(B2xGen* g, B2xPool* words, B2xPool* halves, B2xPool* reals, B2xPool* shorts, uint32_t* next)
{
    static const char* const ops[8] = { "add", "sub", "mul", "and", "or", "xor", "smulh", "umulh" };
    static const char* const shifts[3] = { "shl", "lshr", "ashr" };
    static const char* const fops[4] = { "fadd", "fsub", "fmul", "fdiv" };
    static const char* const divs[4] = { "sdiv", "udiv", "srem", "urem" };
    // The eight predicates that are right with a NaN (#5832 has the other six).
    static const char* const fcmps[8] = { "one", "ogt", "oge", "ord", "uno", "ueq", "ult", "ule" };
    const uint32_t id = *next;
    const uint32_t a = b2x_any(g, words);
    const uint32_t b = b2x_any(g, words);
    const uint32_t h = b2x_any(g, halves);
    const uint32_t x = b2x_any(g, reals);
    const uint32_t w = b2x_any(g, shorts);
    switch (b2x_pick(g, 19u))
    {
        case 0:
        case 1:
        case 2:
        case 3:
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", id, ops[b2x_pick(g, 8u)], a, b);
            b2x_keep(words, id);
            break;
        case 4:
            b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = %s %%%u, %%%u\n", id, b2x_pick(g, 1000u), id + 1u, ops[b2x_pick(g, 6u)], a, id);
            b2x_keep(words, id + 1u);
            break;
        case 5:
            b2x_put(g, "  %%%u:i64 = iconst 63\n  %%%u:i64 = and %%%u, %%%u\n  %%%u:i64 = %s %%%u, %%%u\n", id, id + 1u, b, id, id + 2u, shifts[b2x_pick(g, 3u)], a, id + 1u);
            b2x_keep(words, id + 2u);
            break;
        case 6:
            b2x_put(g, "  %%%u:i64 = iconst 255\n  %%%u:i64 = and %%%u, %%%u\n  %%%u:i64 = iconst 1\n  %%%u:i64 = or %%%u, %%%u\n  %%%u:i64 = %s %%%u, %%%u\n", id, id + 1u, b, id, id + 2u, id + 3u,
                    id + 1u, id + 2u, id + 4u, divs[b2x_pick(g, 4u)], a, id + 3u);
            b2x_keep(words, id + 4u);
            break;
        case 7:
            b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  %%%u:i64 = select %%%u, %%%u, %%%u\n", id, b2x_icmps[b2x_pick(g, WF_IR_ICMP_COUNT)], a, b, id + 1u, id, b2x_any(g, words), b);
            b2x_keep(words, id + 1u);
            break;
        case 8:
            b2x_put(g, "  %%%u:i32 = %s %%%u, %%%u\n", id, ops[b2x_pick(g, 6u)], h, b2x_any(g, halves));
            b2x_keep(halves, id);
            break;
        case 9:
            b2x_put(g, "  %%%u:i32 = trunc %%%u\n  %%%u:i64 = %s %%%u\n", id, a, id + 1u, b2x_pick(g, 2u) == 0u ? "sext" : "zext", h);
            b2x_keep(halves, id);
            b2x_keep(words, id + 1u);
            break;
        case 10:
            b2x_put(g, "  %%%u:i8 = trunc %%%u\n  %%%u:i8 = trunc %%%u\n  %%%u:i8 = %s %%%u, %%%u\n  %%%u:i32 = %s %%%u\n", id, a, id + 1u, h, id + 2u, ops[b2x_pick(g, 6u)], id, id + 1u, id + 3u,
                    b2x_pick(g, 2u) == 0u ? "sext" : "zext", id + 2u);
            b2x_keep(halves, id + 3u);
            break;
        case 11:
            b2x_put(g, "  %%%u:f64 = %s %%%u, %%%u\n", id, fops[b2x_pick(g, 4u)], x, b2x_any(g, reals));
            b2x_keep(reals, id);
            break;
        case 12:
            b2x_put(g, "  %%%u:f64 = sitofp %%%u\n", id, b2x_pick(g, 2u) == 0u ? a : h);
            b2x_keep(reals, id);
            break;
        case 13:
            b2x_put(g, "  %%%u:i1 = fcmp %s %%%u, %%%u\n  %%%u:i64 = zext %%%u\n", id, fcmps[b2x_pick(g, 8u)], x, b2x_any(g, reals), id + 1u, id);
            b2x_keep(words, id + 1u);
            break;
        case 15:
            b2x_put(g, "  %%%u:i16 = %s %%%u, %%%u\n  %%%u:i32 = %s %%%u\n", id, ops[b2x_pick(g, 6u)], w, b2x_any(g, shorts), id + 1u, b2x_pick(g, 2u) == 0u ? "sext" : "zext", w);
            b2x_keep(shorts, id);
            b2x_keep(halves, id + 1u);
            break;
        case 16:
            b2x_put(g, "  %%%u:i16 = trunc %%%u\n", id, h);
            b2x_keep(shorts, id);
            break;
        case 17:
            b2x_put(g, "  %%%u:i1 = icmp %s %%%u, %%%u\n  %%%u:i32 = select %%%u, %%%u, %%%u\n", id, b2x_icmps[b2x_pick(g, WF_IR_ICMP_COUNT)], h, b2x_any(g, halves), id + 1u, id, b2x_any(g, halves), h);
            b2x_keep(halves, id + 1u);
            break;
        case 14:
            b2x_put(g, "  %%%u:ptr = symaddr @mid\n  %%%u:i64 = iconst 56\n  %%%u:i64 = and %%%u, %%%u\n  %%%u:ptr = ptradd %%%u, %%%u\n  %%%u:i64 = load %%%u align 8 alias 0\n  store %%%u, %%%u align 8 alias 0\n",
                    id, id + 1u, id + 2u, a, id + 1u, id + 3u, id, id + 2u, id + 4u, id + 3u, id + 3u, b);
            b2x_keep(words, id + 4u);
            break;
        default:
            b2x_put(g, "  %%%u:i64 = call @h_ints(%%%u, %%%u, %%%u, %%%u, %%%u, %%%u, %%%u, %%%u, %%%u)\n", id, a, b, b2x_any(g, words), b2x_any(g, words), b2x_any(g, words), b, a, b2x_any(g, words),
                    b2x_any(g, words));
            b2x_keep(words, id);
            break;
    }
    *next = id + 8u;
}

// A function of a few blocks: rows, a loop that carries several values and changes their places, a branch in it, more
// rows, and a result that depends on everything still live.
static void b2x_gen_random(B2xGen* g, uint32_t n)
{
    char name[32];
    snprintf(name, sizeof(name), "random_%u", n);
    // Its own seed, so that no other function changes it.
    g->seed = (n + 1u) * UINT64_C(0x9E3779B97F4A7C15);
    b2x_def(g, B2X_RANDOM, "$a", "i64, i64, i32, f64, f64", "i64", "", BUSTER_B2X_ARGS(name));
    g->used -= 2u; // reopen the body
    B2xPool words = { .ids = { 0u, 1u }, .count = 2u };
    B2xPool halves = { .ids = { 2u }, .count = 1u };
    B2xPool reals = { .ids = { 3u, 4u }, .count = 2u };
    B2xPool shorts = { .ids = { 5u }, .count = 1u };
    uint32_t next = 10u;
    b2x_put(g, "  %%5:i16 = trunc %%0\n");
    const uint32_t before = 6u + b2x_pick(g, 30u);
    const uint32_t carried = 2u + b2x_pick(g, 10u);
    for (uint32_t k = 0u; k < before; k += 1u)
    {
        b2x_random_row(g, &words, &halves, &reals, &shorts, &next);
    }
    const uint32_t zero = next;
    b2x_put(g, "  %%%u:i64 = iconst 0\n  br bb1\nbb1:\n", zero);
    const uint32_t phi = zero + 1u;
    const uint32_t counter = phi + carried;
    // Each carried value takes its neighbour's, but for one that takes a new value from the loop's body.
    const uint32_t fresh = counter + 200u;
    for (uint32_t k = 0u; k < carried; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", phi + k, b2x_any(g, &words), k + 1u == carried ? fresh : phi + k + 1u);
    }
    b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", counter, zero, fresh + 1u);
    for (uint32_t k = 0u; k < carried; k += 1u)
    {
        b2x_keep(&words, phi + k);
    }
    B2xPool inner_words = words;
    B2xPool inner_halves = halves;
    B2xPool inner_reals = reals;
    B2xPool inner_shorts = shorts;
    next = counter + 1u;
    const uint32_t rows = 2u + b2x_pick(g, 10u);
    for (uint32_t k = 0u; k < rows; k += 1u)
    {
        b2x_random_row(g, &inner_words, &inner_halves, &inner_reals, &inner_shorts, &next);
    }
    const uint32_t cond = next;
    if (b2x_pick(g, 4u) == 0u)
    {
        b2x_put(g, "  br_table %%%u, default bb3 [1 => bb2]\nbb2:\n", b2x_any(g, &words));
    }
    else
    {
        b2x_put(g, "  %%%u:i1 = icmp slt %%%u, %%%u\n  cond_br %%%u, bb2, bb3\nbb2:\n", cond, b2x_any(g, &inner_words), b2x_any(g, &inner_words), cond);
    }
    B2xPool arm_words = inner_words;
    next = cond + 1u;
    b2x_random_row(g, &arm_words, &inner_halves, &inner_reals, &inner_shorts, &next);
    b2x_put(g, "  br bb4\nbb3:\n  br bb4\nbb4:\n  %%%u:i64 = phi2 %%%u, %%%u\n", next, arm_words.ids[arm_words.count - 1u], b2x_any(g, &inner_words));
    b2x_put(g, "  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = iconst 1\n  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = iconst 5\n  %%%u:i1 = icmp ult %%%u, %%%u\n  cond_br %%%u, bb1, bb5\nbb5:\n", fresh, next,
            phi, fresh + 2u, fresh + 1u, counter, fresh + 2u, fresh + 3u, fresh + 4u, fresh + 1u, fresh + 3u, fresh + 4u);
    next = fresh + 8u;
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        b2x_random_row(g, &words, &halves, &reals, &shorts, &next);
    }
    uint32_t sum = zero;
    for (uint32_t k = 0u; k < words.count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%%u\n  %%%u:i64 = add %%%u, %%%u\n", next, sum == zero ? words.ids[0] : sum, words.ids[0], next + 1u, next, words.ids[k]);
        sum = next + 1u;
        next += 2u;
    }
    for (uint32_t k = 0u; k < shorts.count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = zext %%%u\n  %%%u:i64 = sub %%%u, %%%u\n", next, shorts.ids[k], next + 1u, sum, next);
        sum = next + 1u;
        next += 2u;
    }
    for (uint32_t k = 0u; k < halves.count; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = sext %%%u\n  %%%u:i64 = xor %%%u, %%%u\n", next, halves.ids[k], next + 1u, sum, next);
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

// Vectors of 16 bytes (#5994, #6036). Their inputs come as i64 halves and their results go to @out, so that a lane that is wrong
// or undefined shows by itself. %50 is made of %0 and %1, and %51 of %2 and %3.
#define BUSTER_B2X_VECTOR(id, lo, hi) \
    "  %" id "0:v128 = vec.un from.int %" lo " imm 0\n  %" id "1:v128 = vec.un from.int %" hi " imm 0\n  %" id ":v128 = vec.bin punpcklqdq %" id "0, %" id "1 imm 0\n"
#define BUSTER_B2X_VECTORS BUSTER_B2X_VECTOR("50", "0", "1") BUSTER_B2X_VECTOR("51", "2", "3")

// Appends rows that fold vector %ADD into %SUM, whose lanes it turns first so that the order of the additions counts.
static uint32_t b2x_fold_vector(B2xGen* g, uint32_t sum, uint32_t add, uint32_t next)
{
    b2x_put(g, "  %%%u:v128 = vec.un pshufd %%%u imm 57\n  %%%u:v128 = vec.bin paddb %%%u, %%%u imm 0\n", next, sum, next + 1u, next, add);
    return next + 1u;
}

static void b2x_gen_vector_calls(B2xGen* g)
{
    // Seven vectors and a double in registers, then three vectors on the stack behind an i64.
    enum
    {
        PARAMS = 17,
        REAL = 2,
        FIRST_WORD = 8,
        LAST_WORD = 14,
        VARIABLE = 11,
        NARROW = 9,
    };
    b2x_put(g, "fn @h_vectors(v128, v128, f64, v128, v128, v128, v128, v128, i64, i64, i64, i64, i64, i64, i64, v128, v128, v128) -> v128 [auto] {\nbb0:\n");
    for (uint32_t k = 0u; k <= PARAMS; k += 1u)
    {
        b2x_put(g, "  %%%u:%s = param %u\n", k, k == REAL ? "f64" : k >= FIRST_WORD && k <= LAST_WORD ? "i64" : "v128", k);
    }
    b2x_put(g, "  %%90:i64 = iconst 3\n");
    for (uint32_t k = FIRST_WORD; k < LAST_WORD; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%90\n  %%%u:i64 = add %%%u, %%%u\n", 100u + k, k == FIRST_WORD ? k : 199u + k, 200u + k, 100u + k, k + 1u);
    }
    b2x_put(g, "  %%20:v128 = vec.un from.fp %%%u imm 0\n  %%21:v128 = vec.un from.int %%%u imm 0\n  %%22:v128 = vec.bin punpcklqdq %%21, %%20 imm 0\n", REAL, 199u + LAST_WORD);
    uint32_t sum = 22u;
    for (uint32_t k = 0u; k <= PARAMS; k += 1u)
    {
        sum = k == REAL || (k >= FIRST_WORD && k <= LAST_WORD) ? sum : b2x_fold_vector(g, sum, k, 30u + 2u * k);
    }
    b2x_put(g, "  ret %%%u\n}\nfn @h_variable(i32, ...) -> v128 [auto] {\nbb0:\n  %%0:i32 = param 0\n  %%1:ptr = alloca size 24 align 8\n  va_start %%1\n", sum);
    for (uint32_t k = 0u; k < VARIABLE; k += 1u)
    {
        b2x_put(g, "  %%%u:%s = va_arg %%1\n", 2u + k, k == NARROW ? "i32" : "v128");
    }
    b2x_put(g, "  va_end %%1\n  %%20:v128 = vec.un from.int %%0 imm 0\n  %%21:v128 = vec.un from.int %%%u imm 0\n  %%22:v128 = vec.bin punpckldq %%20, %%21 imm 0\n", 2u + NARROW);
    sum = 22u;
    for (uint32_t k = 0u; k < VARIABLE; k += 1u)
    {
        sum = k == NARROW ? sum : b2x_fold_vector(g, sum, 2u + k, 30u + 2u * k);
    }
    b2x_put(g, "  ret %%%u\n}\nfn @h_vector(v128, v128) -> v128 [auto] {\nbb0:\n  %%0:v128 = param 0\n  %%1:v128 = param 1\n  %%2:v128 = vec.bin psubd %%1, %%0 imm 0\n  ret %%2\n}\n", sum);
    static const char* const how[2][2] = { { "direct", "call @h_vectors" }, { "indirect", "call.ind %60" } };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        b2x_def(g, B2X_ANY, "call_vectors_$a", "i64, i64, i64, i64, f64", "void",
                BUSTER_B2X_VECTORS "  %60:ptr = symaddr @h_vectors\n  %61:v128 = vec.bin pxor %50, %51 imm 0\n  %62:v128 = fconst 0x0706050403020100 0x0f0e0d0c0b0a0908\n  %63:v128 = fconst 0x0 0x0\n"
                                   "  %64:v128 = $b(%51, %50, %4, %50, %61, %62, %63, %51, %0, %1, %2, %3, %0, %1, %2, %62, %61, %50)\n  %65:v128 = vec.bin psubb %64, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("65"),
                BUSTER_B2X_ARGS(how[i][0], how[i][1]));
    }
    b2x_def(g, B2X_ANY, "call_vector_twice", "i64, i64, i64, i64", "void",
            BUSTER_B2X_VECTORS "  %60:v128 = call @h_vector(%51, %50)\n  %61:v128 = call @h_vector(%50, %60)\n  %62:v128 = vec.bin psubw %61, %60 imm 0\n" BUSTER_B2X_WIDE_OUT("62"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "call_vector_variable", "i64, i64, i64, i64, i32", "void",
            BUSTER_B2X_VECTORS "  %60:v128 = fconst 0xffffffffffffffff 0xffffffffffffffff\n"
                               "  %61:v128 = call @h_variable(%4, %50, %51, %60, %51, %50, %50, %51, %60, %50, %4, %51) variadic\n" BUSTER_B2X_WIDE_OUT("61"), BUSTER_B2X_ARGS(""));
}

// The instructions of x86.sys that have a meaning: on 64 bytes made of the parameters, at addresses in a block, with values that
// live across. Every one is what a call is to K-RA.
static void b2x_gen_vector_blocks(B2xGen* g)
{
    static const char* const preds[8] = { "0", "1", "2", "3", "4", "5", "6", "7" };
    // Three objects of 64 bytes at %10, %11 and %12, and a block at %13.
#define BUSTER_B2X_BLOCKS \
    "  %10:ptr = alloca size 64 align 16\n  %11:ptr = alloca size 64 align 16\n  %12:ptr = alloca size 64 align 16\n  %13:ptr = alloca size 48 align 16\n  %20:i64 = iconst 16\n  %21:i64 = iconst 32\n" \
    "  %22:i64 = iconst 48\n  %23:i64 = iconst 8\n  %24:i64 = iconst 24\n" BUSTER_B2X_VECTORS \
    "  %52:v128 = vec.bin paddb %50, %51 imm 0\n  %53:v128 = vec.bin pxor %50, %51 imm 0\n  %30:ptr = ptradd %10, %20\n  %31:ptr = ptradd %10, %21\n  %32:ptr = ptradd %10, %22\n" \
    "  %33:ptr = ptradd %11, %20\n  %34:ptr = ptradd %11, %21\n  %35:ptr = ptradd %11, %22\n  %36:ptr = ptradd %13, %23\n  %37:ptr = ptradd %13, %20\n  %38:ptr = ptradd %13, %24\n" \
    "  store %10, %50 align 1 alias 0\n  store %30, %51 align 1 alias 0\n  store %31, %52 align 1 alias 0\n  store %32, %53 align 1 alias 0\n" \
    "  store %11, %52 align 1 alias 0\n  store %33, %50 align 1 alias 0\n  store %34, %51 align 1 alias 0\n  store %35, %53 align 1 alias 0\n" \
    "  %40:i64 = ptrtoint %10\n  %41:i64 = ptrtoint %11\n  %42:i64 = ptrtoint %12\n"
    for (uint32_t p = 0u; p < BUSTER_B2X_COUNT(preds); p += 1u)
    {
        b2x_def(g, B2X_ANY, "vpcmpub_$a", "i64, i64, i64, i64", "i64",
                BUSTER_B2X_BLOCKS "  store %13, %40 align 8 alias 0\n  store %36, %41 align 8 alias 0\n  x86.sys vpcmpub %13 imm $a\n  %60:i64 = load %13 align 8 alias 0\n  %61:i64 = xor %60, %2\n  ret %61\n",
                BUSTER_B2X_ARGS(preds[p]));
    }
    b2x_def(g, B2X_ANY, "vpermi2b", "i64, i64, i64, i64", "void",
            BUSTER_B2X_BLOCKS "  store %13, %40 align 8 alias 0\n  store %36, %41 align 8 alias 0\n  store %37, %40 align 8 alias 0\n  store %38, %42 align 8 alias 0\n  x86.sys vpermi2b %13\n"
                              "  %60:ptr = ptradd %12, %21\n  %61:v128 = load %12 align 1 alias 0\n  %62:v128 = load %60 align 1 alias 0\n  %63:v128 = vec.bin psubb %61, %62 imm 0\n  %64:v128 = vec.bin paddw %63, %53 imm 0\n" BUSTER_B2X_WIDE_OUT("64"),
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "vmovdqu8", "i64, i64, i64, i64", "void",
            BUSTER_B2X_BLOCKS "  store %13, %2 align 8 alias 0\n  store %36, %40 align 8 alias 0\n  store %37, %41 align 8 alias 0\n  store %38, %42 align 8 alias 0\n  x86.sys vmovdqu8 %13\n"
                              "  %60:ptr = ptradd %12, %22\n  %61:v128 = load %12 align 1 alias 0\n  %62:v128 = load %60 align 1 alias 0\n  %63:v128 = vec.bin psubb %61, %62 imm 0\n  %64:v128 = vec.bin paddw %63, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("64"),
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "sha256rnds2", "i64, i64, i64, i64", "void",
            BUSTER_B2X_BLOCKS "  store %13, %50 align 16 alias 0\n  store %37, %51 align 16 alias 0\n  %60:ptr = ptradd %13, %21\n  store %60, %52 align 16 alias 0\n  x86.sys sha256rnds2 %13\n"
                              "  %61:v128 = load %13 align 16 alias 0\n  %62:v128 = vec.bin paddd %61, %51 imm 0\n" BUSTER_B2X_WIDE_OUT("62"),
            BUSTER_B2X_ARGS(""));
#undef BUSTER_B2X_BLOCKS
}

static void b2x_gen_vectors(B2xGen* g)
{
    static const char* const small[8] = { "0", "1", "2", "3", "4", "5", "6", "7" };
    static const char* const lanes[8] = { "0", "5", "15", "16", "27", "78", "177", "238" };
    static const char* const bytes[8] = { "1", "3", "5", "7", "8", "10", "13", "15" }; // palignr's that take some of each
    static const char* const shuffles[8] = { "0", "8", "27", "57", "68", "177", "238", "245" };
    static const char* const scalars[2] = { "i32", "i64" };
    // The operations that write over their first operand. The others are tests/compiler/opt/b2_exec_vec.c's and
    // tests/compiler/opt/b2_exec_arith.c's.
    for (uint32_t what = 0u; what < WF_VEC_COUNT; what += 1u)
    {
        const uint32_t last = wf_ir_vec_last_imm(what);
        for (uint32_t p = 0u; p <= (last < 7u ? last : 7u) && what < WF_VEC_SHLW && wf_ir_vec_ties(what, 16u); p += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(wf_ir_vec_names[what], what == WF_VEC_PALIGNR ? bytes[p] : last > 7u ? lanes[p] : small[p]);
            b2x_def(g, B2X_ANY, "$a_$b", "i64, i64, i64, i64", "void", BUSTER_B2X_VECTORS "  %60:v128 = vec.bin $a %50, %51 imm $b\n" BUSTER_B2X_WIDE_OUT("60"), args);
            // The operands live on, and the result can take the register of neither.
            b2x_def(g, B2X_ANY, "$a_$b_live", "i64, i64, i64, i64", "void",
                    BUSTER_B2X_VECTORS "  %60:v128 = vec.bin $a %50, %51 imm $b\n  %61:v128 = vec.bin psubb %60, %51 imm 0\n  %62:v128 = vec.bin paddw %61, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("62"), args);
            // The second operand dies here and the first doesn't.
            b2x_def(g, B2X_ANY, "$a_$b_right", "i64, i64, i64, i64", "void",
                    BUSTER_B2X_VECTORS "  %60:v128 = vec.bin $a %50, %51 imm $b\n  %61:v128 = vec.bin psubb %60, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("61"), args);
            b2x_def(g, B2X_ANY, "$a_$b_same", "i64, i64", "void", BUSTER_B2X_VECTOR("50", "0", "1") "  %60:v128 = vec.bin $a %50, %50 imm $b\n  %61:v128 = vec.bin paddw %60, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("61"), args);
            b2x_def(g, B2X_ANY, "$a_$b_constant", "i64, i64", "void",
                    BUSTER_B2X_VECTOR("50", "0", "1") "  %51:v128 = fconst 0x5 0x8000000000000003\n  %60:v128 = vec.bin $a %50, %51 imm $b\n  %61:v128 = vec.bin $a %51, %60 imm $b\n  %62:v128 = vec.bin paddb %61, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("62"), args);
        }
    }
    for (uint32_t what = WF_VEC_PSLLW; what <= WF_VEC_PSRAD; what += 1u)
    {
        // Constant-count SSE2 shifts fold to 66 0F 71/72/73 ib, saturating counts above 255 without wrapping (#6150).
        const uint32_t bits = 8u * wf_ir_vec_lanes[what];
        const char* const op = wf_ir_vec_names[what];
        const char* const counts[9] = {
            "0x0", "0x1", bits == 16u ? "0xf" : bits == 32u ? "0x1f" : "0x3f",
            bits == 16u ? "0x10" : bits == 32u ? "0x20" : "0x40",
            bits == 16u ? "0x11" : bits == 32u ? "0x21" : "0x41",
            "0xff", "0x100", "0x101", "0x100000003",
        };
        for (uint32_t c = 0u; c < 9u; c += 1u)
        {
            const char* const* const args = BUSTER_B2X_ARGS(op, counts[c], c == 1u ? "0xdeadbeefcafebabe" : "0x0");
            b2x_def(g, B2X_ANY, "$a_imm_$b", "i64, i64", "void",
                    BUSTER_B2X_VECTOR("50", "0", "1") "  %51:v128 = fconst $b $c\n  %60:v128 = vec.bin $a %50, %51 imm 0\n" BUSTER_B2X_WIDE_OUT("60"),
                    args);
        }
        b2x_def(g, B2X_ANY, "$a_imm_live", "i64, i64", "void",
                BUSTER_B2X_VECTOR("50", "0", "1") "  %51:v128 = fconst 0x3 0x0\n  %60:v128 = vec.bin $a %50, %51 imm 0\n"
                "  %61:v128 = vec.bin paddd %60, %50 imm 0\n  %62:v128 = vec.bin pxor %61, %51 imm 0\n" BUSTER_B2X_WIDE_OUT("62"),
                BUSTER_B2X_ARGS(op));
        b2x_def(g, B2X_ANY, "$a_from_i32", "i64, i64", "void",
                BUSTER_B2X_VECTOR("50", "0", "1") "  %51:i32 = iconst 7\n  %52:v128 = vec.un from.int %51 imm 0\n"
                "  %60:v128 = vec.bin $a %50, %52 imm 0\n  %53:i32 = iconst 0xffffffff\n  %54:v128 = vec.un from.int %53 imm 0\n"
                "  %61:v128 = vec.bin $a %50, %54 imm 0\n  %62:v128 = vec.bin pxor %60, %61 imm 0\n" BUSTER_B2X_WIDE_OUT("62"),
                BUSTER_B2X_ARGS(op));
        b2x_def(g, B2X_ANY, "$a_from_i64_hi", "i64, i64", "void",
                BUSTER_B2X_VECTOR("50", "0", "1") "  %51:i64 = iconst 0x100000003\n  %52:v128 = vec.un from.int %51 imm 0\n"
                "  %60:v128 = vec.bin $a %50, %52 imm 0\n" BUSTER_B2X_WIDE_OUT("60"),
                BUSTER_B2X_ARGS(op));
    }
    for (uint32_t s = 0u; s < BUSTER_B2X_COUNT(shuffles); s += 1u)
    {
        b2x_def(g, B2X_ANY, "pshufd_$a", "i64, i64", "void",
                BUSTER_B2X_VECTOR("50", "0", "1") "  %60:v128 = vec.un pshufd %50 imm $a\n  %61:v128 = vec.bin psubd %60, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("61"), BUSTER_B2X_ARGS(shuffles[s]));
    }
    for (uint32_t t = 0u; t < 2u; t += 1u)
    {
        b2x_def(g, B2X_ANY, "vector_from_$a", "$a, i64", "void",
                "  %50:v128 = vec.un from.int %0 imm 0\n  %51:v128 = vec.un from.int %1 imm 0\n  %60:v128 = vec.bin psubb %50, %51 imm 0\n" BUSTER_B2X_WIDE_OUT("60"), BUSTER_B2X_ARGS(scalars[t]));
        b2x_def(g, B2X_ANY, "vector_to_$a", "i64, i64", "$a", BUSTER_B2X_VECTOR("50", "0", "1") "  %60:v128 = vec.un pshufd %50 imm 78\n  %61:$a = vec.un to.int %60 imm 0\n  ret %61\n", BUSTER_B2X_ARGS(scalars[t]));
        b2x_def(g, B2X_ANY, "vector_from_$a", "$a, $a", "void",
                "  %50:v128 = vec.un from.fp %0 imm 0\n  %51:v128 = vec.un from.fp %1 imm 0\n  %60:v128 = vec.bin $b %50, %51 imm 0\n  %61:v128 = vec.bin punpcklqdq %60, %60 imm 0\n" BUSTER_B2X_WIDE_OUT("61"),
                BUSTER_B2X_ARGS(b2x_reals[t], t == 0u ? "punpckldq" : "punpcklqdq"));
        b2x_def(g, B2X_ANY, "vector_to_$a", "i64, i64", "$a", BUSTER_B2X_VECTOR("50", "0", "1") "  %60:v128 = vec.un pshufd %50 imm 78\n  %61:$a = vec.un to.fp %60 imm 0\n  ret %61\n", BUSTER_B2X_ARGS(b2x_reals[t]));
    }
    b2x_def(g, B2X_ANY, "vector_mask", "i64, i64", "i32", BUSTER_B2X_VECTOR("50", "0", "1") "  %60:v128 = vec.un pshufd %50 imm 78\n  %61:i32 = vec.un pmovmskb %60 imm 0\n  %62:i32 = vec.un pmovmskb %50 imm 0\n  %63:i32 = sub %61, %62\n  ret %63\n", BUSTER_B2X_ARGS(""));
    b2x_gen_vector_blocks(g);
    // As an __int128 and back, through memory at both ends, and as what a condition picks.
    b2x_def(g, B2X_ANY, "vector_i128", "i64, i64, i64, i64", "void",
            BUSTER_B2X_VECTORS "  %60:i128 = bitcast %50\n  %61:i128 = bitcast %51\n  %62:i128 = sub %60, %61\n  %63:v128 = bitcast %62\n  %64:v128 = vec.bin pxor %63, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("64"), BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_MEMORY, "vector_memory", "ptr, i64", "void",
            "  %50:v128 = load %0 align 1 alias 0\n  %51:v128 = vec.un from.int %1 imm 0\n  %60:v128 = vec.bin paddw %50, %51 imm 0\n  store %0, %60 align 1 alias 0\n  %61:v128 = load %0 align 1 alias 0\n" BUSTER_B2X_WIDE_OUT("61"),
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "vector_select", "i64, i64, i64, i64", "void",
            BUSTER_B2X_VECTORS "  %60:i1 = icmp slt %0, %3\n  %61:v128 = select %60, %50, %51\n  %62:v128 = vec.bin psubd %61, %50 imm 0\n" BUSTER_B2X_WIDE_OUT("62"), BUSTER_B2X_ARGS(""));
    b2x_gen_vector_calls(g);
}

// More vectors than there are registers: rows on any that are there, a call, a loop that carries four and changes their places,
// and a result from every one.
static void b2x_gen_random_vectors(B2xGen* g, uint32_t n)
{
    char name[32];
    snprintf(name, sizeof(name), "random_vectors_%u", n);
    g->seed = (n + 1u) * UINT64_C(0xD1B54A32D192ED03);
    b2x_def(g, B2X_RANDOM, "$a", "i64, i64, i64, i64", "void", BUSTER_B2X_VECTORS, BUSTER_B2X_ARGS(name));
    g->used -= 2u; // reopen the body
    B2xPool pool = { .ids = { 50u, 51u }, .count = 2u };
    uint32_t next = 1000u;
    const uint32_t before = 12u + b2x_pick(g, 30u);
    const uint32_t inside = 2u + b2x_pick(g, 12u);
    const uint32_t phi = 4000u;
    const uint32_t kept = 2u + before;
    B2xPool inner = pool;
    for (uint32_t k = 0u; k < before + inside; k += 1u)
    {
        if (k == before)
        {
            b2x_put(g, "  %%5000:i64 = iconst 0\n  br bb1\nbb1:\n");
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                b2x_put(g, "  %%%u:v128 = phi2 %%%u, %%%u\n", phi + c, b2x_any(g, &pool), c == 3u ? 5003u : phi + c + 1u);
            }
            b2x_put(g, "  %%5001:i64 = phi2 %%5000, %%5005\n");
            inner = pool;
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                b2x_keep(&inner, phi + c);
            }
        }
        B2xPool* const from = k < before ? &pool : &inner;
        const uint32_t a = b2x_any(g, from);
        const uint32_t b = b2x_any(g, from);
        const uint32_t kind = b2x_pick(g, 12u);
        if (kind == 0u)
        {
            b2x_put(g, "  %%%u:v128 = call @h_vector(%%%u, %%%u)\n", next, a, b);
        }
        else if (kind == 1u)
        {
            b2x_put(g, "  %%%u:v128 = vec.un pshufd %%%u imm %u\n", next, a, b2x_pick(g, 256u));
        }
        else if (kind == 2u)
        {
            b2x_put(g, "  %%%u:v128 = fconst 0x%x 0x%x\n", next, b2x_pick(g, 1u << 16), b2x_pick(g, 1u << 16));
        }
        else
        {
            // Floating point would turn most of the bits into NaNs.
            uint32_t what = WF_VEC_PAND + b2x_pick(g, WF_VEC_SHA256MSG2 + 1u - WF_VEC_PAND);
            what = what >= WF_VEC_ADDPS && what <= WF_VEC_CMPPD ? WF_VEC_PSUBB : what;
            b2x_put(g, "  %%%u:v128 = vec.bin %s %%%u, %%%u imm %u\n", next, wf_ir_vec_names[what], a, b, b2x_pick(g, wf_ir_vec_last_imm(what) + 1u));
        }
        b2x_keep(from, next);
        next += 1u;
    }
    b2x_put(g, "  %%5002:v128 = vec.bin pxor %%%u, %%%u imm 0\n  %%5003:v128 = vec.bin paddq %%5002, %%%u imm 0\n  %%5004:i64 = iconst 1\n  %%5005:i64 = add %%5001, %%5004\n  %%5006:i64 = iconst 4\n"
               "  %%5007:i1 = icmp ult %%5005, %%5006\n  cond_br %%5007, bb1, bb2\nbb2:\n", next - 1u, phi, phi + 1u);
    uint32_t sum = 5003u;
    for (uint32_t k = 0u; k < kept && k < pool.count; k += 1u)
    {
        sum = b2x_fold_vector(g, sum, pool.ids[k], 6000u + 2u * k);
    }
    b2x_put(g, "  %%9000:ptr = symaddr @out\n  store %%9000, %%%u align 16 alias 0\n  ret\n}\n", sum);
}

// Sixteen doubles and a value of 16 bytes live through a loop, one more than there are registers. On the back edge two of
// the doubles change places or one becomes a constant, in their spill slots, so the edge borrows a register: at some places
// of the wide value among the others, the one that holds it, whose upper half has to come back too (#6100).
static void b2x_gen_borrowed_edges(B2xGen* g)
{
    enum
    {
        REALS = 16,
        WORD = 100,
        INIT = 200,
        PHI = 300,
        SCALED = 400,
        NEXT = 500,
        SUM = 600,
    };
    static const char* const types[3] = { "v128", "i128", "f80" };
    for (uint32_t n = 0u; n < 3u * 2u * (REALS + 1u); n += 1u)
    {
        const char* const ty = types[n % 3u];
        const uint32_t place = n / 6u;
        const bool constant = (n / 3u) % 2u != 0u;
        const uint32_t moved = constant ? 1u : 2u; // the last doubles, which no operation in the loop uses
        char name[48];
        snprintf(name, sizeof(name), "loop_borrow_%s_%s_%u", ty, constant ? "constant" : "swap", place);
        b2x_def(g, B2X_RANDOM, "$a", "i64, i64, i64", "void",
                "  %4:ptr = symaddr @buf\n  %5:f64 = fconst 0x3ff0000000000000\n  %6:f64 = fconst 0x3fe0000000000000\n  %7:f64 = fconst 0x3ff8000000000000\n"
                "  %8:i64 = iconst 3\n  %9:i64 = and %2, %8\n  %10:i64 = iconst 0\n  %11:ptr = symaddr @big\n  %12:i64 = iconst 16\n  %13:ptr = ptradd %11, %12\n",
                BUSTER_B2X_ARGS(name));
        g->used -= 2u; // reopen the body
        for (uint32_t k = 0u; k <= REALS; k += 1u)
        {
            if (k == place)
            {
                b2x_put(g, "  %%20:%s = load %%4 align 16 alias 0\n", ty);
            }
            if (k < REALS)
            {
                b2x_put(g, "  %%%u:i64 = add %%%u, %%1\n  %%%u:f64 = sitofp %%%u\n", WORD + k, k == 0u ? 0u : WORD + k - 1u, INIT + k, WORD + k);
            }
        }
        b2x_put(g, "  br bb1\nbb1:\n  %%30:i64 = phi2 %%10, %%32\n");
        for (uint32_t k = 0u; k < REALS; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = phi2 %%%u, %%%u\n", PHI + k, INIT + k, k + moved < REALS ? NEXT + k : constant ? 7u : PHI + (k ^ 1u));
        }
        b2x_put(g, "  store %%11, %%20 align 16 alias 0\n  store %%13, %%20 align 16 alias 0\n");
        for (uint32_t k = 0u; k + moved < REALS; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = fmul %%%u, %%6\n  %%%u:f64 = fadd %%%u, %%5\n", SCALED + k, PHI + k, NEXT + k, SCALED + k);
        }
        b2x_put(g, "  %%31:i64 = iconst 1\n  %%32:i64 = add %%30, %%31\n  %%33:i1 = icmp ule %%32, %%9\n  cond_br %%33, bb1, bb2\nbb2:\n");
        for (uint32_t k = 0u; k < REALS; k += 1u)
        {
            b2x_put(g, "  %%%u:f64 = fsub %%%u, %%%u\n", SUM + k, k == 0u ? 5u : SUM + k - 1u, k + moved < REALS ? NEXT + k : PHI + k);
        }
        b2x_put(g, "  %%40:i64 = iconst 32\n  %%41:ptr = ptradd %%11, %%40\n  store %%41, %%%u align 16 alias 0\n  %%42:ptr = symaddr @out\n  store %%42, %%20 align 16 alias 0\n  ret\n}\n", SUM + REALS - 1u);
    }
}

#include "b2_exec_loops.c"
#include "b2_exec_wide.c"
#include "b2_exec_vec.c"
#include "b2_exec_mask.c"
#include "b2_exec_mem.c"
#include "b2_exec_arith.c"
#include "b2_exec_calls.c"

#define BUSTER_B2X_RANDOM_FUNCS 200u
#define BUSTER_B2X_RANDOM_VECTORS 60u

// Direct register-ABI aggregate unpack/pack (#6315): agg.get on param/call/call.ind (register, stack, spilled, single-part,
// swapped), agg.make/agg.make2 into ret/call/call.ind (register, stack, spilled, swapped), and unfolded fallback paths.
static void b2x_gen_agg_direct(B2xGen* g)
{
    static const struct
    {
        const char* name;
        const char* size;
        const char* cls;
        const char* t0;
        const char* t1; // NULL for 1-part agg.make
        uint32_t off0;
        uint32_t w0;
        uint32_t w1;
        const char* isa;
    } shapes[] = {
        { "int3", "3", "4", "i32", NULL, 0u, 4u, 0u, NULL },
        { "int4", "4", "4", "i32", NULL, 0u, 4u, 0u, NULL },
        { "int8", "8", "4", "i64", NULL, 0u, 8u, 0u, NULL },
        { "int_int12", "12", "5", "i64", "i32", 0u, 8u, 4u, NULL },
        { "int_int16", "16", "5", "i64", "i64", 0u, 8u, 8u, NULL },
        { "sse4", "4", "6", "f32", NULL, 0u, 4u, 0u, NULL },
        { "sse8", "8", "6", "f64", NULL, 0u, 8u, 0u, NULL },
        { "sse_sse12", "12", "7", "f64", "f32", 0u, 8u, 4u, NULL },
        { "sse_sse16", "16", "7", "f64", "f64", 0u, 8u, 8u, NULL },
        { "int_sse12", "12", "8", "i64", "f32", 0u, 8u, 4u, NULL },
        { "int_sse16", "16", "8", "i64", "f64", 0u, 8u, 8u, NULL },
        { "sse_int9", "9", "9", "f64", "i8", 0u, 8u, 1u, NULL },
        { "sse_int16", "16", "9", "f64", "i64", 0u, 8u, 8u, NULL },
        { "pad_int", "16", "10", "i64", NULL, 8u, 8u, 0u, NULL },
        { "pad_sse", "16", "11", "f64", NULL, 8u, 8u, 0u, NULL },
        { "vec16", "16", "12", "v128", NULL, 0u, 16u, 0u, NULL },
        { "vec32", "32", "16", "v256", NULL, 0u, 32u, 0u, ", x86-64-v3" },
        { "vec64", "64", "17", "v512", NULL, 0u, 64u, 0u, ", x86-64-v4" },
    };
    for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(shapes); i += 1u)
    {
        const bool two = shapes[i].t1 != NULL;
        const bool is_int3 = strcmp(shapes[i].name, "int3") == 0;
        const char* const isa = shapes[i].isa != NULL ? shapes[i].isa : "";
        g->isa = shapes[i].isa;
        // 1. Direct callee: unpacks register param via agg.get, optionally spills across @h_none, returns via agg.make/agg.make2.
        b2x_put(g, "fn @h_dir_%s(agg %s, i64) -> agg %s [auto%s] {\nbb0:\n"
                   "  %%0:agg = param 0 size %s abi %s\n  %%1:i64 = param 1\n"
                   "  %%2:%s = agg.get %%0, %u\n",
                shapes[i].name, shapes[i].size, shapes[i].size, isa, shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%3:%s = agg.get %%0, 8\n", shapes[i].t1);
        }
        if (is_int3)
        {
            b2x_put(g, "  %%4:i32 = iconst 0xffffff\n  %%5:i32 = and %%2, %%4\n  %%6:agg = agg.make %%5 size 3\n  ret %%6 abi 4\n}\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%6:agg = agg.make2 %%2, %%3 size %s\n  ret %%6 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%6:agg = agg.make %%2 off %u size %s\n  ret %%6 abi %s\n}\n", shapes[i].off0, shapes[i].size, shapes[i].cls);
        }
        else
        {
            b2x_put(g, "  %%6:agg = agg.make %%2 size %s\n  ret %%6 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        // 2. Crowded callee: forces PARAM_IN part(s) to spill across @h_none() and reloads 1-2 spilled inputs to direct RET.
        b2x_put(g, "fn @h_dir_crowd_%s(agg %s, i64) -> agg %s [auto%s] {\nbb0:\n"
                   "  %%0:agg = param 0 size %s abi %s\n  %%1:i64 = param 1\n"
                   "  %%2:%s = agg.get %%0, %u\n",
                shapes[i].name, shapes[i].size, shapes[i].size, isa, shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%3:%s = agg.get %%0, 8\n", shapes[i].t1);
        }
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%1\n", 20u + k, k % 2u == 0u ? "add" : "xor", k == 0u ? 1u : 19u + k);
        }
        b2x_put(g, "  call @h_none()\n");
        for (uint32_t k = 0u; k < 12u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", 40u + k, k % 2u == 0u ? "sub" : "xor", k == 0u ? 1u : 39u + k, 20u + k);
        }
        b2x_put(g, "  %%55:ptr = symaddr @slot\n  store %%55, %%51 align 8 alias 0\n");
        if (is_int3)
        {
            b2x_put(g, "  %%60:i32 = iconst 0xffffff\n  %%61:i32 = and %%2, %%60\n  %%62:agg = agg.make %%61 size 3\n  ret %%62 abi 4\n}\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%62:agg = agg.make2 %%2, %%3 size %s\n  ret %%62 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%62:agg = agg.make %%2 off %u size %s\n  ret %%62 abi %s\n}\n", shapes[i].off0, shapes[i].size, shapes[i].cls);
        }
        else
        {
            b2x_put(g, "  %%62:agg = agg.make %%2 size %s\n  ret %%62 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        // 3. Stack-passed callee: 6 GPRs + 8 XMMs exhaust all arg registers so param 14 arrives on the stack and is unpacked via agg.get.
        b2x_put(g, "fn @h_dir_stk_%s(i64, i64, i64, i64, i64, i64, f64, f64, f64, f64, f64, f64, f64, f64, agg %s) -> agg %s [auto%s] {\nbb0:\n",
                shapes[i].name, shapes[i].size, shapes[i].size, isa);
        for (uint32_t k = 0u; k < 14u; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = param %u\n", k, k < 6u ? "i64" : "f64", k);
        }
        b2x_put(g, "  %%14:agg = param 14 size %s abi %s\n  %%15:%s = agg.get %%14, %u\n",
                shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%16:%s = agg.get %%14, 8\n", shapes[i].t1);
        }
        b2x_put(g, "  %%20:i64 = iconst 3\n  %%21:i64 = add %%0, %%1\n  %%22:i64 = mul %%21, %%20\n"
                   "  %%23:i64 = xor %%22, %%2\n  %%24:i64 = add %%23, %%3\n  %%25:i64 = mul %%24, %%20\n"
                   "  %%26:i64 = xor %%25, %%4\n  %%27:i64 = add %%26, %%5\n");
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = bitcast %%%u\n  %%%u:i64 = mul %%%u, %%20\n  %%%u:i64 = xor %%%u, %%%u\n",
                    30u + 3u * k, 6u + k, 31u + 3u * k, k == 0u ? 27u : 29u + 3u * k,
                    32u + 3u * k, 31u + 3u * k, 30u + 3u * k);
        }
        b2x_put(g, "  %%60:ptr = symaddr @out\n  store %%60, %%53 align 8 alias 0\n");
        if (is_int3)
        {
            b2x_put(g, "  %%64:i32 = iconst 0xffffff\n  %%65:i32 = and %%15, %%64\n  %%66:agg = agg.make %%65 size 3\n  ret %%66 abi 4\n}\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%66:agg = agg.make2 %%15, %%16 size %s\n  ret %%66 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%66:agg = agg.make %%15 off %u size %s\n  ret %%66 abi %s\n}\n", shapes[i].off0, shapes[i].size, shapes[i].cls);
        }
        else
        {
            b2x_put(g, "  %%66:agg = agg.make %%15 size %s\n  ret %%66 abi %s\n}\n", shapes[i].size, shapes[i].cls);
        }
        // 4. Caller exercising direct agg.make/agg.make2 -> call (reg + stk + call.ind) -> unpacked RESULT (reg + spilled) -> store to @wide_out.
        char cname[64];
        snprintf(cname, sizeof(cname), "agg_direct_%s", shapes[i].name);
        b2x_def(g, B2X_FEW, "$a", "i64, f64", "i64",
                "  %2:ptr = symaddr @wide_in\n  %3:ptr = symaddr @wide_out\n",
                BUSTER_B2X_ARGS(cname));
        g->used -= 2u; // reopen body
        b2x_put(g, "  %%4:%s = load %%2 align 64 alias 0\n", shapes[i].t0);
        if (is_int3)
        {
            b2x_put(g, "  %%40:i32 = trunc %%0\n  %%41:i32 = xor %%4, %%40\n  %%5:i32 = iconst 0xffffff\n"
                       "  %%6:i32 = and %%41, %%5\n  %%10:agg = agg.make %%6 size 3\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%7:i64 = iconst 8\n  %%8:ptr = ptradd %%2, %%7\n  %%9:%s = load %%8 align 8 alias 0\n"
                       "  %%10:agg = agg.make2 %%4, %%9 size %s\n", shapes[i].t1, shapes[i].size);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%10:agg = agg.make %%4 off %u size %s\n", shapes[i].off0, shapes[i].size);
        }
        else
        {
            b2x_put(g, "  %%10:agg = agg.make %%4 size %s\n", shapes[i].size);
        }
        b2x_put(g, "  %%11:agg = call @h_dir_%s(%%10, %%0) abi %s:%s, %s:%s\n"
                   "  %%12:%s = agg.get %%11, %u\n",
                shapes[i].name, shapes[i].size, shapes[i].cls, shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%13:%s = agg.get %%11, 8\n", shapes[i].t1);
        }
        // Pass unpacked result via direct agg.make/agg.make2 into stack-arg callee AND call.ind crowded callee.
        if (is_int3)
        {
            b2x_put(g, "  %%15:agg = agg.make %%12 size 3\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%15:agg = agg.make2 %%12, %%13 size %s\n", shapes[i].size);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%15:agg = agg.make %%12 off %u size %s\n", shapes[i].off0, shapes[i].size);
        }
        else
        {
            b2x_put(g, "  %%15:agg = agg.make %%12 size %s\n", shapes[i].size);
        }
        b2x_put(g, "  %%16:agg = call @h_dir_stk_%s(%%0, %%0, %%0, %%0, %%0, %%0, %%1, %%1, %%1, %%1, %%1, %%1, %%1, %%1, %%15) abi %s:%s, %s:%s\n"
                   "  %%17:%s = agg.get %%16, %u\n",
                shapes[i].name, shapes[i].size, shapes[i].cls, shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%18:%s = agg.get %%16, 8\n", shapes[i].t1);
        }
        // Force RESULT spill across another call!
        b2x_put(g, "  %%19:ptr = symaddr @h_dir_crowd_%s\n", shapes[i].name);
        if (is_int3)
        {
            b2x_put(g, "  %%21:agg = agg.make %%17 size 3\n");
        }
        else if (two)
        {
            b2x_put(g, "  %%21:agg = agg.make2 %%17, %%18 size %s\n", shapes[i].size);
        }
        else if (shapes[i].off0 != 0u)
        {
            b2x_put(g, "  %%21:agg = agg.make %%17 off %u size %s\n", shapes[i].off0, shapes[i].size);
        }
        else
        {
            b2x_put(g, "  %%21:agg = agg.make %%17 size %s\n", shapes[i].size);
        }
        b2x_put(g, "  %%22:agg = call.ind %%19(%%21, %%0) abi %s:%s, %s:%s\n"
                   "  %%23:%s = agg.get %%22, %u\n",
                shapes[i].size, shapes[i].cls, shapes[i].size, shapes[i].cls, shapes[i].t0, shapes[i].off0);
        if (two)
        {
            b2x_put(g, "  %%24:%s = agg.get %%22, 8\n", shapes[i].t1);
        }
        b2x_put(g, "  call @h_none()\n");
        if (is_int3)
        {
            b2x_put(g, "  %%25:i32 = and %%23, %%5\n  store %%3, %%25 align 4 alias 0\n  %%26:i64 = zext %%25\n  ret %%26\n}\n");
        }
        else
        {
            b2x_put(g, "  store %%3, %%23 align 64 alias 0\n");
            if (two)
            {
                b2x_put(g, "  %%25:i64 = iconst 8\n  %%26:ptr = ptradd %%3, %%25\n  store %%26, %%24 align 8 alias 0\n");
            }
            b2x_put(g, "  ret %%0\n}\n");
        }
    }
    g->isa = NULL;
    // 5. Register swap (rax <-> rdx), single-part String8 s = f(); return s.size, and unfolded agg.make2 / agg.get fallback!
    b2x_put(g, "fn @h_dir_swap(agg 16) -> agg 16 [auto] {\nbb0:\n"
               "  %%0:agg = param 0 size 16 abi 5\n  %%1:i64 = agg.get %%0, 0\n  %%2:i64 = agg.get %%0, 8\n"
               "  %%3:agg = agg.make2 %%2, %%1 size 16\n  ret %%3 abi 5\n}\n");
    b2x_def(g, B2X_ANY, "agg_direct_swap_fallback", "i64, i64", "i64",
            "  %2:agg = agg.make2 %0, %1 size 16\n"
            "  %3:ptr = symaddr @big\n"
            "  agg.store %3, %2 size 16 align 8 alias 0\n"
            "  %4:agg = agg.load %3 size 16 align 8 alias 0\n"
            "  %5:i64 = agg.get %4, 8\n"
            "  %6:agg = agg.make2 %0, %5 size 16\n"
            "  %7:agg = call @h_dir_swap(%6) abi 16:5, 16:5\n"
            "  %8:i64 = agg.get %7, 0\n"
            "  %9:i64 = agg.get %7, 8\n"
            "  %10:agg = agg.make2 %9, %8 size 16\n"
            "  %11:agg = call @h_dir_swap(%10) abi 16:5, 16:5\n"
            "  %12:i64 = agg.get %11, 8\n"
            "  %13:i64 = sub %8, %12\n"
            "  ret %13\n",
            BUSTER_B2X_ARGS(""));
    // 6. Unpack cache, fallback, consecutive-call, 64/65-param cutoff, and RA pref overflow exec controls (#6523).
    b2x_put(g, "fn @h_dir_mk_is(i64, f64) -> agg 16 [auto] {\nbb0:\n"
               "  %%0:i64 = param 0\n  %%1:f64 = param 1\n"
               "  %%2:agg = agg.make2 %%0, %%1 size 16\n  ret %%2 abi 8\n}\n"
               "fn @h_dir_mix(agg 16) -> agg 16 [auto] {\nbb0:\n"
               "  %%0:agg = param 0 size 16 abi 5\n  %%1:i64 = agg.get %%0, 0\n  %%2:i64 = agg.get %%0, 8\n"
               "  %%3:i64 = iconst 3\n  %%4:i64 = mul %%1, %%3\n  %%5:i64 = sub %%4, %%2\n"
               "  %%6:i64 = xor %%1, %%2\n  %%7:agg = agg.make2 %%5, %%6 size 16\n  ret %%7 abi 5\n}\n");
    b2x_def(g, B2X_ANY, "agg_unpack_dead_dup_live", "i64, i64, f64", "i64",
            // Call 1: dead intervening rows between call and getters -> unpacks via slow loop.
            "  %3:agg = agg.make2 %0, %1 size 16\n"
            "  %4:agg = call @h_dir_swap(%3) abi 16:5, 16:5\n"
            "  %5:i64 = add %0, %1\n"
            "  %6:i64 = agg.get %4, 0\n"
            "  %7:i64 = xor %0, %1\n"
            "  %8:i64 = agg.get %4, 8\n"
            // Call 2: duplicate offset getters -> frame fallback (both input regs affect offset 0 non-commutatively).
            "  %9:agg = agg.make2 %6, %8 size 16\n"
            "  %10:agg = call @h_dir_mix(%9) abi 16:5, 16:5\n"
            "  %11:i64 = agg.get %10, 0\n"
            "  %12:i64 = agg.get %10, 0\n"
            // Call 3: live intervening op between call and getters -> frame fallback, then Call 4 unpacked INT_SSE!
            "  %13:agg = call @h_dir_swap(%9) abi 16:5, 16:5\n"
            "  %14:i64 = add %11, %12\n"
            "  %15:i64 = agg.get %13, 0\n"
            "  %16:i64 = agg.get %13, 8\n"
            "  %17:agg = call @h_dir_mk_is(%14, %2) abi 16:8\n"
            "  %18:i64 = agg.get %17, 0\n"
            "  %19:f64 = agg.get %17, 8\n"
            "  %20:i64 = bitcast %19\n"
            "  %21:i64 = sub %15, %16\n"
            "  %22:i64 = xor %21, %18\n"
            "  %23:i64 = add %22, %20\n"
            "  ret %23\n",
            BUSTER_B2X_ARGS(""));
    b2x_def(g, B2X_ANY, "agg_unpack_cross_block", "i64, i64, i1", "i64",
            "  %3:agg = agg.make2 %0, %1 size 16\n"
            "  %4:agg = call @h_dir_swap(%3) abi 16:5, 16:5\n"
            "  %5:i64 = agg.get %4, 0\n"
            "  cond_br %2, bb1, bb2\n"
            "bb1:\n"
            "  %6:i64 = agg.get %4, 8\n"
            "  %7:i64 = add %5, %6\n"
            "  ret %7\n"
            "bb2:\n"
            "  %8:i64 = xor %5, %0\n"
            "  ret %8\n",
            BUSTER_B2X_ARGS(""));
    // 64-param (unpacked) and 65-param (frame fallback) callees executed end-to-end against the IR interpreter.
    // All six GPR argument registers (param 0 parts in rdi/rsi plus scalar params 1..4 in rdx/rcx/r8/r9) fold
    // non-commutatively into the result so --every-fault observes every argument-register mutation.
    for (uint32_t nparams = 64u; nparams <= 65u; nparams += 1u)
    {
        const uint32_t last = nparams - 1u;
        b2x_put(g, "fn @h_dir_p%u(agg 16", nparams);
        for (uint32_t k = 1u; k + 1u < nparams; k += 1u)
        {
            b2x_put(g, ", i64");
        }
        b2x_put(g, ", agg 16) -> i64 [auto] {\nbb0:\n  %%0:agg = param 0 size 16 abi 5\n");
        for (uint32_t k = 1u; k + 1u < nparams; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = param %u\n", k, k);
        }
        b2x_put(g,
                "  %%%u:agg = param %u size 16 abi 5\n"
                "  %%%u:i64 = agg.get %%0, 0\n"
                "  %%%u:i64 = agg.get %%0, 8\n"
                "  %%%u:i64 = agg.get %%%u, 0\n"
                "  %%%u:i64 = agg.get %%%u, 8\n"
                "  %%%u:i64 = iconst 3\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = sub %%%u, %%%u\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = xor %%%u, %%%u\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = add %%%u, %%%u\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = xor %%%u, %%1\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = sub %%%u, %%2\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = xor %%%u, %%3\n"
                "  %%%u:i64 = mul %%%u, %%%u\n"
                "  %%%u:i64 = add %%%u, %%4\n"
                "  ret %%%u\n}\n",
                last, last, nparams, nparams + 1u, nparams + 2u, last, nparams + 3u, last, nparams + 4u,
                nparams + 5u, nparams, nparams + 4u, nparams + 6u, nparams + 5u, nparams + 1u,
                nparams + 7u, nparams + 6u, nparams + 4u, nparams + 8u, nparams + 7u, nparams + 2u,
                nparams + 9u, nparams + 8u, nparams + 4u, nparams + 10u, nparams + 9u, nparams + 3u,
                nparams + 11u, nparams + 10u, nparams + 4u, nparams + 12u, nparams + 11u,
                nparams + 13u, nparams + 12u, nparams + 4u, nparams + 14u, nparams + 13u,
                nparams + 15u, nparams + 14u, nparams + 4u, nparams + 16u, nparams + 15u,
                nparams + 17u, nparams + 16u, nparams + 4u, nparams + 18u, nparams + 17u,
                nparams + 18u);
    }
    b2x_def(g, B2X_FEW, "agg_unpack_param64_65", "i64, i64", "i64",
            "  %2:i64 = iconst 7\n  %3:i64 = add %0, %2\n  %4:i64 = xor %1, %2\n"
            "  %7:i64 = sub %0, %1\n  %8:i64 = add %3, %4\n"
            "  %5:agg = agg.make2 %0, %1 size 16\n  %6:agg = agg.make2 %3, %4 size 16\n",
            BUSTER_B2X_ARGS(""));
    g->used -= 2u;
    b2x_put(g, "  %%10:i64 = call @h_dir_p64(%%5, %%3, %%4, %%7, %%8");
    for (uint32_t k = 5u; k < 63u; k += 1u)
    {
        b2x_put(g, ", %%%u", k & 1u);
    }
    b2x_put(g, ", %%6) abi 16:5, 16:5\n  %%11:i64 = call @h_dir_p65(%%6, %%4, %%7, %%8, %%3");
    for (uint32_t k = 5u; k < 64u; k += 1u)
    {
        b2x_put(g, ", %%%u", (k + 1u) & 1u);
    }
    b2x_put(g, ", %%5) abi 16:5, 16:5\n  %%12:i64 = xor %%10, %%11\n  ret %%12\n}\n");
    // RA preference overflow (>32 aggregate prefs in one function) + same-source agg.make2 return executed natively.
    b2x_def(g, B2X_FEW, "agg_unpack_pref_overflow", "i64, i64", "i64",
            "  %2:agg = agg.make2 %0, %1 size 16\n", BUSTER_B2X_ARGS(""));
    g->used -= 2u;
    uint32_t oacc = 0u;
    uint32_t onxt = 10u;
    for (uint32_t c = 0u; c < 18u; c += 1u)
    {
        b2x_put(g,
                "  %%%u:agg = agg.make2 %%%u, %%1 size 16\n"
                "  %%%u:agg = call @h_dir_swap(%%%u) abi 16:5, 16:5\n"
                "  %%%u:i64 = agg.get %%%u, 0\n"
                "  %%%u:i64 = agg.get %%%u, 8\n"
                "  %%%u:i64 = add %%%u, %%%u\n"
                "  %%%u:i64 = xor %%%u, %%%u\n",
                onxt, oacc, onxt + 1u, onxt, onxt + 2u, onxt + 1u, onxt + 3u, onxt + 1u, onxt + 4u, oacc, onxt + 2u,
                onxt + 5u, onxt + 4u, onxt + 3u);
        oacc = onxt + 5u;
        onxt += 6u;
    }
    b2x_put(g, "  ret %%%u\n}\n", oacc);
}

static void b2x_generate(B2xGen* g)
{
    static const char hex[17] = "0123456789abcdef";
    b2x_put(g, "extern fn @printf(ptr, ...) -> i32\nextern fn @strlen(ptr) -> i64\nglobal @fmt rodata align 1 size 9 = hex \"2564202567205b0a00\"\n");
    // What functions write to isn't zero either, or a store of zeros to the wrong place wouldn't show.
    static const char* const bufs[7] = { "buf", "mid", "wide_in", "tls_own", "tls_outside", "out", "wide_out" };
    static const uint32_t sizes[7] = { 320u, 256u, 64u * BUSTER_B2X_WIDE_SLOTS, 256u, 256u, 64u, 64u * BUSTER_B2X_WIDE_SLOTS };
    for (uint32_t b = 0u; b < BUSTER_B2X_COUNT(bufs); b += 1u)
    {
        b2x_put(g, "global @%s data align 64 size %u%s = hex \"", bufs[b], sizes[b], b == 3u || b == 4u ? " tls" : "");
        for (uint32_t i = 0u; i < sizes[b]; i += 1u)
        {
            // A double NaN at 120 and a float NaN at 136, for the comparisons with memory that ask for one.
            const bool nan = (i >= 120u && i < 128u) || (i >= 136u && i < 140u);
            const uint8_t top = i < 128u ? (uint8_t)(i == 127u ? 0x7Fu : (i == 126u ? 0xF8u : 0u)) : (uint8_t)(i == 139u ? 0x7Fu : (i == 138u ? 0xC0u : 0u));
            // Vectors at any two places should carry and borrow from one lane to the next, which bytes that grow evenly don't.
            const uint32_t mixed = (i ^ (i >> 4)) * 0x9E3779B1u;
            const uint8_t byte = nan ? top : b == 2u ? (uint8_t)((mixed ^ (mixed >> 13)) >> 9) : (uint8_t)(i * 37u + 11u + (i >> 5) * 91u + (i >> 8) * 29u + b);
            b2x_char(g, hex[byte >> 4]);
            b2x_char(g, hex[byte & 15u]);
        }
        b2x_put(g, "\"\n");
    }
    b2x_put(g, "global @slot bss align 8 size 8\nglobal @big bss align 16 size 640\n");
    b2x_gen_arith(g);
    b2x_gen_x86(g);
    b2x_gen_syscalls(g);
    b2x_gen_compare(g);
    b2x_gen_convert(g);
    b2x_gen_float(g);
    b2x_gen_memory(g);
    b2x_gen_calls(g);
    b2x_gen_aggregates(g);
    b2x_gen_agg_direct(g);
    b2x_gen_crowded_calls(g);
    b2x_gen_control(g);
    b2x_gen_vectors(g);
    b2x_gen_borrowed_edges(g);
    b2x_gen_loops(g);
    b2x_gen_over_calls(g);
    const uint32_t first_wide = g->count;
    const size_t wide_text = g->used;
    b2x_gen_wide(g);
    const uint32_t end_wide = g->count;
    const size_t wide_end = g->used;
    b2x_gen_constants(g, first_wide, wide_text);
    b2x_gen_vec(g);
    b2x_gen_masks(g);
    b2x_gen_mask_twins(g, first_wide, wide_text, end_wide, wide_end);
    b2x_gen_mem(g);
    b2x_gen_lane_arith(g);
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_FUNCS; n += 1u)
    {
        b2x_gen_random(g, n);
    }
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_VECTORS; n += 1u)
    {
        b2x_gen_random_vectors(g, n);
    }
    b2x_char(g, '\0');
}
