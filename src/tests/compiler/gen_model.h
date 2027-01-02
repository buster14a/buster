// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The shared rows of wf_gen, wf_calls and wf_sema (#5715, G2). abi-v1 sends a scalar across a
// function boundary. scope-v1 sends a record of the bindings read inside and after a statement.
// pp-v1 exercises C17 macro rescanning, token pasting and stringification across the same forms.
// batch-v1 checks object-byte and value isolation after another unit with different macros,
// headers or flags in the same mode. num-v1 exercises integer endpoints/neighbors and IEEE-754
// floating-point midpoints across all 14 scalar types in constant and runtime evaluation.
// limit-v1 exercises each registered compiler limit just below, at and above its bound.
#pragma once

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../../buster/base.h"

// The order is abi-v1's. The numbers are independent: expr's type and id<N> function, calls' leaf,
// and sema's arith row must keep their original slots. Width includes x87 storage. Promotion and
// use are CallsLeaf's. The final column is convert.h's tag.
//   Name     expr  C spelling           bits signed promotion use call sema tag
#define BUSTER_GEN_ABI_TYPES(X)                                                            \
    X(INT,       0, "int",                32, true,  NULL,     'i',  0,  6, i)             \
    X(LONG,      1, "long",               64, true,  NULL,     'i',  2,  8, l)             \
    X(UNSIGNED,  2, "unsigned",           32, false, NULL,     'i', 10,  7, u)             \
    X(ULONG,     3, "unsigned long",      64, false, NULL,     'i', 11,  9, ul)            \
    X(CHAR,      4, "signed char",         8, true,  "int",    'i',  6,  2, sc)            \
    X(UCHAR,     5, "unsigned char",       8, false, "int",    'i',  7,  3, uc)            \
    X(SHORT,     6, "short",              16, true,  "int",    'i',  8,  4, s)             \
    X(USHORT,    7, "unsigned short",     16, false, "int",    'i',  9,  5, us)            \
    X(BOOL,      8, "_Bool",               1, false, "int",    'b',  4,  0, b)             \
    X(FLOAT,     9, "float",              32, true,  "double",  0,   3, 14, f)             \
    X(DOUBLE,   10, "double",             64, true,  NULL,      0,   1, 15, d)             \
    X(INT128,   13, "__int128",          128, true,  NULL,      0,  17, 12, x)             \
    X(UINT128,  14, "unsigned __int128", 128, false, NULL,      0,  18, 13, ux)            \
    X(LDOUBLE,  15, "long double",       128, true,  NULL,     'l', 16, 16, ld)

// The bit-fields occupy the two gaps in the expression tape. init has plain char (distinct from
// GEN_T_CHAR, which is signed char) and two pointer types of its own.
#define BUSTER_GEN_TYPE_ID(id, expr, ...) GEN_T_##id = expr,
typedef enum GenType GenType;
enum GenType
{
    BUSTER_GEN_ABI_TYPES(BUSTER_GEN_TYPE_ID)
    GEN_T_PLAIN_CHAR = GEN_T_LDOUBLE + 1,
    GEN_T_INT_POINTER,
    GEN_T_STRING,
    GEN_T_COUNT = GEN_T_DOUBLE + 1, // number of types drawn by expr
    GEN_T_BITS = GEN_T_COUNT,
    GEN_T_UBITS,
};
#undef BUSTER_GEN_TYPE_ID

// gen_make_variable's storage, calls_put_give's choice, the conversion operand and the read on block exit.
#define BUSTER_GEN_ABI_FORMS(X)          \
    X(OBJECT,   1, 0, "g_##s",  "x")    \
    X(INDIRECT, 2, 1, "*p_##s", "*outer")

// gen_in_place's context, the parameter slot in a one-value signature (0 is the result) and the convert column.
#define BUSTER_GEN_ABI_PLACES(X)  \
    X(ARGUMENT, 3, 1, "argument") \
    X(RETURNED, 2, 0, "returned")

typedef struct GenAbiType GenAbiType;
struct GenAbiType
{
    GenType type;
    uint8_t leaf;
    const char* spelling;
    const char* tag;
};

typedef struct GenAbiForm GenAbiForm;
struct GenAbiForm
{
    uint8_t storage;
    uint8_t give;
    const char* operand;
    const char* after;
};

typedef struct GenAbiPlace GenAbiPlace;
struct GenAbiPlace
{
    uint8_t context;
    uint8_t slot;
    const char* column;
};

#define BUSTER_GEN_ABI_TYPE(id, expr, spelling, width, sign, promotion, use, leaf, arith, tag) { GEN_T_##id, leaf, spelling, #tag },
#define BUSTER_GEN_ABI_FORM(id, storage, give, operand, after) { storage, give, operand, after },
#define BUSTER_GEN_ABI_PLACE(id, context, slot, column) { context, slot, column },
static const GenAbiType gen_abi_types[] = { BUSTER_GEN_ABI_TYPES(BUSTER_GEN_ABI_TYPE) };
static const GenAbiForm gen_abi_forms[] = { BUSTER_GEN_ABI_FORMS(BUSTER_GEN_ABI_FORM) };
static const GenAbiPlace gen_abi_places[] = { BUSTER_GEN_ABI_PLACES(BUSTER_GEN_ABI_PLACE) };
#undef BUSTER_GEN_ABI_TYPE
#undef BUSTER_GEN_ABI_FORM
#undef BUSTER_GEN_ABI_PLACE

enum
{
    GEN_ABI_TYPES = sizeof(gen_abi_types) / sizeof(gen_abi_types[0]),
    GEN_ABI_FORMS = sizeof(gen_abi_forms) / sizeof(gen_abi_forms[0]),
    GEN_ABI_PLACES = sizeof(gen_abi_places) / sizeof(gen_abi_places[0]),
    GEN_ABI_CASES = GEN_ABI_TYPES * GEN_ABI_FORMS * GEN_ABI_PLACES,
};
_Static_assert(GEN_ABI_TYPES == 14 && GEN_ABI_FORMS == 2 && GEN_ABI_PLACES == 2, "Changing the case numbering needs a new mode");

// Cases 1 through 56 visit every triple. The pattern repeats either way, so case 0 is the last
// triple of the preceding cycle. Only seeding uses the number. Replay and shrinking use the tape.
typedef struct GenAbiCase GenAbiCase;
struct GenAbiCase
{
    uint8_t type;
    uint8_t form;
    uint8_t place;
};

static inline GenAbiCase gen_abi_case(uint32_t number)
{
    const uint32_t index = number == 0 ? GEN_ABI_CASES - 1 : (number - 1) % GEN_ABI_CASES;
    return (GenAbiCase){
        .type = index % GEN_ABI_TYPES,
        .form = index / GEN_ABI_TYPES % GEN_ABI_FORMS,
        .place = index / (GEN_ABI_TYPES * GEN_ABI_FORMS),
    };
}

// scope-v1. The statement executes the same declarations once or twice. In the for statement
// the loop counter itself hides x until the loop ends (C17 6.8.5p5).
typedef struct GenStatement GenStatement;
struct GenStatement
{
    const char* enter;
    const char* leave;
    bool twice;
};

static const GenStatement gen_statements[] = {
    { "{ ", "} ", false },
    { "if (x == step) { ", "} else { trace = 99; } ", false },
    { "switch (x) { case step: { ", "} break; default: trace = 99; } ", false },
    { "for (int x = 0; x < 2; ++x) { ", "} ", true },
    { "int i = 0; do { ", "} while (++i < 2); ", true },
};

// Each read appends a digit at step 1. The last read is the outer object, directly or through
// the pointer saved before the statement. The two answers include that read. Scaling all values
// scales the whole trace, and even 9 * 13 fits in signed char.
typedef struct GenScope GenScope;
struct GenScope
{
    const char* body;
    uint32_t once;
    uint32_t twice;
};

static const GenScope gen_scopes[] = {
    // Both exits restore a different binding of x.
    { "T x = 2 * step; { T x = 3 * step; trace = trace * 10 + x; } trace = trace * 10 + x; ", 321, 32321 },
    // A write to the hidden object must leave the visible one alone.
    { "T x = 4 * step; *outer = 5 * step; trace = trace * 10 + x; trace = trace * 10 + *outer; ", 455, 45455 },
    // Re-entry initializes x anew. n survives both the block and the loop (C17 6.2.4).
    { "static T n; T x = 2 * step; n += 2 * step; x += 5 * step; trace = trace * 10 + x; trace = trace * 10 + n; reset = &n; ", 721, 72741 },
    // Two disjoint lifetimes with the same spelling.
    { "{ T x = 8 * step; trace = trace * 10 + x; } { T x = 9 * step; trace = trace * 10 + x; } ", 891, 89891 },
};

// Use the ABI table's positions, not expr's type numbers.
#define BUSTER_GEN_ABI_INDEX(id, ...) GEN_ABI_##id,
enum
{
    BUSTER_GEN_ABI_TYPES(BUSTER_GEN_ABI_INDEX)
};
#undef BUSTER_GEN_ABI_INDEX

static const uint8_t gen_scope_types[] = { GEN_ABI_INT, GEN_ABI_CHAR, GEN_ABI_USHORT, GEN_ABI_LONG };

// Both tapes take these choices in order, even during shrinking. Only the last one is random.
enum
{
    GEN_SCOPE_BODY,
    GEN_SCOPE_STATEMENT,
    GEN_SCOPE_TYPE,
    GEN_SCOPE_FORM,
    GEN_SCOPE_PLACE,
    GEN_SCOPE_SCALE,
    GEN_SCOPE_DRAWS,
    GEN_SCOPE_CASES = BUSTER_ARRAY_LENGTH(gen_scopes) * BUSTER_ARRAY_LENGTH(gen_statements) * BUSTER_ARRAY_LENGTH(gen_scope_types) * GEN_ABI_FORMS * GEN_ABI_PLACES,
};
static const uint8_t gen_scope_limits[GEN_SCOPE_DRAWS] = {
    [GEN_SCOPE_BODY] = BUSTER_ARRAY_LENGTH(gen_scopes),
    [GEN_SCOPE_STATEMENT] = BUSTER_ARRAY_LENGTH(gen_statements),
    [GEN_SCOPE_TYPE] = BUSTER_ARRAY_LENGTH(gen_scope_types),
    [GEN_SCOPE_FORM] = GEN_ABI_FORMS,
    [GEN_SCOPE_PLACE] = GEN_ABI_PLACES,
    [GEN_SCOPE_SCALE] = 13,
};
_Static_assert(GEN_SCOPE_CASES == 320, "Changing the case numbering needs a new mode");

static inline uint32_t gen_scope_prefix(uint8_t* draws, uint32_t number)
{
    uint32_t index = number == 0 ? GEN_SCOPE_CASES - 1 : (number - 1) % GEN_SCOPE_CASES;
    for (uint32_t i = 0; i < GEN_SCOPE_SCALE; i += 1)
    {
        draws[i] = index % gen_scope_limits[i];
        index /= gen_scope_limits[i];
    }
    return GEN_SCOPE_SCALE;
}

typedef struct GenScopeCase GenScopeCase;
struct GenScopeCase
{
    char text[768];
    uint32_t expected;
    uint8_t slot;
};

// One line per case for the two batched tools. wf_calls invokes each side four times. Only a
// static object's address escapes its block, to restore its initial value between invocations.
static inline bool gen_scope_case(GenScopeCase* out, const uint8_t* draws)
{
    const GenStatement* const statement = &gen_statements[draws[GEN_SCOPE_STATEMENT]];
    const GenScope* const scope = &gen_scopes[draws[GEN_SCOPE_BODY]];
    const char* const type = gen_abi_types[gen_scope_types[draws[GEN_SCOPE_TYPE]]].spelling;
    const char* const read = gen_abi_forms[draws[GEN_SCOPE_FORM]].after;
    const uint32_t step = 1 + draws[GEN_SCOPE_SCALE];
    out->slot = gen_abi_places[draws[GEN_SCOPE_PLACE]].slot;
    out->expected = step * (statement->twice ? scope->twice : scope->once);
    const int n = snprintf(out->text, sizeof(out->text),
                           "typedef %s T; enum { step = %u }; T x = step; T *outer = &x; T *reset = 0; unsigned long trace = 0; "
                           "%s%s%strace = trace * 10 + %s; if (reset) *reset = 0; ",
                           type, step, statement->enter, scope->body, statement->leave, read);
    return n > 0 && (size_t)n < sizeof(out->text);
}

// pp-v1. Nine C17 preprocessing rules across macro rescanning (6.10.3.4), token pasting
// (6.10.3.3) and stringification (6.10.3.2), crossed with four directive wrappers, four scalar
// types, direct vs indirect reads and both call positions.
typedef struct GenPpRule GenPpRule;
struct GenPpRule
{
    const char* setup[2];
    const char* defs[2];
    const char* splice_defs[2];
    const char* poison;
    const char* warmup;
    const char* use[2];
    const char* undefs;
    const char* literal;
};

static const GenPpRule gen_pp_rules[] = {
    // 0: argument prescan vs self-referential hideset (C17 6.10.3.1p1, 6.10.3.4p2).
    {
        {
            "T PP_H = (T)(4 * step); T base = (T)step;",
            "T PP_H = (T)(4 * step); T base = (T)step; T *pb = &base;",
        },
        {
            "#define PP_H(x) (PP_H + (x))",
            NULL,
        },
        {
            "#define PP_H(x) \\\n(PP_H + (x))",
            NULL,
        },
        "#define PP_H(x) (1 + (x))",
        "{ unsigned long pp_warm = sizeof(PP_H(base)); (void)pp_warm; }",
        {
            "T res = (T)PP_H(PP_H(base)); trace = (unsigned long)res;",
            "T res = (T)PP_H(PP_H(*pb)); trace = (unsigned long)res;",
        },
        "#undef PP_H",
        NULL,
    },
    // 1: deferred function-like invocation formed on rescan (C17 6.10.3.4p1).
    {
        {
            "T base = (T)(3 * step);",
            "T base = (T)(3 * step); T *pb = &base;",
        },
        {
            "#define PP_EMPTY()\n#define PP_DEFER(m) m PP_EMPTY()\n#define PP_EXPAND(x) x\n#define PP_VAL (2 * step)\n#define PP_COMB(a, b) ((a) * 3 + (b))",
            NULL,
        },
        {
            "#define PP_EMPTY()\n#define PP_DEFER(m) \\\nm PP_EMPTY()\n#define PP_EXPAND(x) \\\nx\n#define PP_VAL \\\n(2 * step)\n#define PP_COMB(a, b) \\\n((a) * 3 + (b))",
            NULL,
        },
        "#define PP_EMPTY()\n#define PP_DEFER(m) m PP_EMPTY()\n#define PP_EXPAND(x) x\n#define PP_VAL (1 * step)\n#define PP_COMB(a, b) ((a) + (b))",
        "{ unsigned long pp_warm = sizeof(PP_EXPAND(PP_DEFER(PP_COMB)(base, PP_VAL))); (void)pp_warm; }",
        {
            "T res = (T)PP_EXPAND(PP_DEFER(PP_COMB)(base, PP_VAL)); trace = (unsigned long)res;",
            "T res = (T)PP_EXPAND(PP_DEFER(PP_COMB)(*pb, PP_VAL)); trace = (unsigned long)res;",
        },
        "#undef PP_COMB\n#undef PP_VAL\n#undef PP_EXPAND\n#undef PP_DEFER\n#undef PP_EMPTY",
        NULL,
    },
    // 2: mutual object-like recursion and hideset propagation in both directions (C17 6.10.3.4p2).
    {
        {
            "T pp_a = (T)(2 * step); T pp_b = (T)(5 * step); T extra = (T)step;",
            "T pp_a = (T)(2 * step); T pp_b = (T)(5 * step); T extra = (T)step; T *pe = &extra;",
        },
        {
            "#define PP_E extra\n#define pp_a (pp_b + PP_E)\n#define pp_b (pp_a + 4 * step)",
            "#define PP_E (*pe)\n#define pp_a (pp_b + PP_E)\n#define pp_b (pp_a + 4 * step)",
        },
        {
            "#define PP_E \\\nextra\n#define pp_a \\\n(pp_b + PP_E)\n#define pp_b \\\n(pp_a + 4 * step)",
            "#define PP_E \\\n(*pe)\n#define pp_a \\\n(pp_b + PP_E)\n#define pp_b \\\n(pp_a + 4 * step)",
        },
        "#define PP_E 0\n#define pp_a (pp_b + PP_E)\n#define pp_b (pp_a + 1 * step)",
        "{ unsigned long pp_warm = sizeof(pp_a + pp_b); (void)pp_warm; }",
        {
            "T r1 = (T)pp_a; T r2 = (T)pp_b; trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
            "T r1 = (T)pp_a; T r2 = (T)pp_b; trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
        },
        "#undef pp_b\n#undef pp_a\n#undef PP_E",
        NULL,
    },
    // 3: direct ## suppresses operand prescan; indirect XCAT prescans first (C17 6.10.3.1p1, 6.10.3.3).
    {
        {
            "T v_PP_RAW = (T)(3 * step); T v_PP_EXP = (T)(7 * step);",
            "T v_PP_RAW = (T)(3 * step); T v_PP_EXP = (T)(7 * step); T *p_PP_RAW = &v_PP_RAW; T *p_PP_EXP = &v_PP_EXP;",
        },
        {
            "#define PP_CAT(a, b) a##b\n#define PP_XCAT(a, b) PP_CAT(a, b)\n#define PP_RAW PP_EXP",
            NULL,
        },
        {
            "#define PP_CAT(a, b) \\\na##b\n#define PP_XCAT(a, b) \\\nPP_CAT(a, b)\n#define PP_RAW \\\nPP_EXP",
            NULL,
        },
        "#define PP_CAT(a, b) a##PP_EXP\n#define PP_XCAT(a, b) a##PP_RAW\n#define PP_RAW PP_EXP",
        "{ unsigned long pp_warm = sizeof(PP_CAT(v_, PP_RAW) + PP_XCAT(v_, PP_RAW)); (void)pp_warm; }",
        {
            "T r1 = PP_CAT(v_, PP_RAW); T r2 = PP_XCAT(v_, PP_RAW); trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
            "T r1 = *PP_CAT(p_, PP_RAW); T r2 = *PP_XCAT(p_, PP_RAW); trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
        },
        "#undef PP_RAW\n#undef PP_XCAT\n#undef PP_CAT",
        NULL,
    },
    // 4: token pasting into a function-like macro name rescanned with following '(' (C17 6.10.3.3p3, 6.10.3.4p1).
    {
        {
            "T base = (T)step;",
            "T base = (T)step; T *pb = &base;",
        },
        {
            "#define PP_CAT(a, b) a##b\n#define PP_CAT3(a, b, c) a##b##c\n#define PP_M1(v) ((v) * 5)\n#define PP_N2K(v) ((v) * 8)",
            NULL,
        },
        {
            "#define PP_CAT(a, b) \\\na##b\n#define PP_CAT3(a, b, c) \\\na##b##c\n#define PP_M1(v) \\\n((v) * 5)\n#define PP_N2K(v) \\\n((v) * 8)",
            NULL,
        },
        "#define PP_CAT(a, b) a##b\n#define PP_CAT3(a, b, c) a##b##c\n#define PP_M1(v) ((v) * 2)\n#define PP_N2K(v) ((v) * 3)",
        "{ unsigned long pp_warm = sizeof(PP_CAT(PP_M, 1)(base) + PP_CAT3(PP_N, 2, K)(base)); (void)pp_warm; }",
        {
            "T r1 = (T)PP_CAT(PP_M, 1)(base); T r2 = (T)PP_CAT3(PP_N, 2, K)(base); trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
            "T r1 = (T)PP_CAT(PP_M, 1)(*pb); T r2 = (T)PP_CAT3(PP_N, 2, K)(*pb); trace = (unsigned long)r1 * 100 + (unsigned long)r2;",
        },
        "#undef PP_N2K\n#undef PP_M1\n#undef PP_CAT3\n#undef PP_CAT",
        NULL,
    },
    // 5: placemarker empty-argument paste, operator paste and pp-number paste (C17 6.10.3.3p2-p3).
    {
        {
            "T pp_l = (T)(4 * step); T pp_r = (T)(6 * step);",
            "T pp_l = (T)(4 * step); T pp_r = (T)(6 * step); T *pl = &pp_l; T *pr = &pp_r;",
        },
        {
            "#define PP_CAT(a, b) a##b\n#define PP_XCAT(a, b) PP_CAT(a, b)\n#define PP_EMPTY\n#define PP_SIGN +",
            NULL,
        },
        {
            "#define PP_CAT(a, b) \\\na##b\n#define PP_XCAT(a, b) \\\nPP_CAT(a, b)\n#define PP_EMPTY\n#define PP_SIGN \\\n+",
            NULL,
        },
        "#define PP_CAT(a, b) a##b\n#define PP_XCAT(a, b) PP_CAT(a, b)\n#define PP_EMPTY\n#define PP_SIGN -",
        "{ T pp_warm = pp_l; if (0) { pp_warm PP_XCAT(PP_SIGN, =) pp_r; } (void)pp_warm; }",
        {
            "T acc = PP_CAT(, pp_l); acc PP_XCAT(PP_SIGN, =) PP_CAT(pp_r, ); T dup = PP_CAT(, ) PP_XCAT(PP_EMPTY, pp_l); trace = (unsigned long)acc * 1000 + (unsigned long)dup * 100 + PP_CAT(1, 2);",
            "T acc = *PP_CAT(, pl); acc PP_XCAT(PP_SIGN, =) *PP_CAT(pr, ); T dup = PP_CAT(, ) *PP_XCAT(PP_EMPTY, pl); trace = (unsigned long)acc * 1000 + (unsigned long)dup * 100 + PP_CAT(1, 2);",
        },
        "#undef PP_SIGN\n#undef PP_EMPTY\n#undef PP_XCAT\n#undef PP_CAT",
        NULL,
    },
    // 6: direct # suppresses operand prescan; indirect XSTR prescans; empty # gives "" (C17 6.10.3.2).
    {
        {
            "T bias = (T)(3 * step);",
            "T bias = (T)(3 * step); T *pb = &bias;",
        },
        {
            "#define PP_STR(x) #x\n#define PP_XSTR(x) PP_STR(x)\n#define PP_TOK alpha\n#define PP_LIT PP_STR(PP_TOK) \"|\" PP_XSTR(PP_TOK) \"|\" PP_STR()",
            NULL,
        },
        {
            "#define PP_STR(x) \\\n#x\n#define PP_XSTR(x) \\\nPP_STR(x)\n#define PP_TOK \\\nalpha\n#define PP_LIT \\\nPP_STR(PP_TOK) \"|\" PP_XSTR(PP_TOK) \"|\" PP_STR()",
            NULL,
        },
        "#define PP_STR(x) \"bad\"\n#define PP_XSTR(x) PP_STR(x)\n#define PP_TOK wrong\n#define PP_LIT PP_STR(PP_TOK)",
        "{ unsigned long pp_warm = sizeof(PP_LIT); (void)pp_warm; }",
        {
            "const char *s = PP_LIT; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)s[k]) % 1000000007; trace = (h * 131 + (unsigned long)bias) % 1000000007;",
            "const char *s = PP_LIT; const char *const *ps = &s; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)(*ps)[k]) % 1000000007; trace = (h * 131 + (unsigned long)*pb) % 1000000007;",
        },
        "#undef PP_LIT\n#undef PP_TOK\n#undef PP_XSTR\n#undef PP_STR",
        "PP_TOK|alpha|",
    },
    // 7: comment-to-single-space and whitespace normalization in # (C17 5.1.1.2p1.3, 6.10.3.2p2).
    {
        {
            "T bias = (T)(3 * step);",
            "T bias = (T)(3 * step); T *pb = &bias;",
        },
        {
            "#define PP_STR(x) #x\n#define PP_LIT PP_STR(  left/**/right  ) \"|\" PP_STR( a   /* c */   b )",
            NULL,
        },
        {
            "#define PP_STR(x) \\\n#x\n#define PP_LIT \\\nPP_STR(  le\\\nft/**/ri\\\nght  ) \"|\" PP_STR( a   /* c */   b )",
            NULL,
        },
        "#define PP_STR(x) \"bad\"\n#define PP_LIT PP_STR(left)",
        "{ unsigned long pp_warm = sizeof(PP_LIT); (void)pp_warm; }",
        {
            "const char *s = PP_LIT; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)s[k]) % 1000000007; trace = (h * 131 + (unsigned long)bias) % 1000000007;",
            "const char *s = PP_LIT; const char *const *ps = &s; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)(*ps)[k]) % 1000000007; trace = (h * 131 + (unsigned long)*pb) % 1000000007;",
        },
        "#undef PP_LIT\n#undef PP_STR",
        "left right|a b",
    },
    // 8: quote and backslash escaping in string and character literal operands of # (C17 6.10.3.2p2).
    {
        {
            "T bias = (T)(3 * step);",
            "T bias = (T)(3 * step); T *pb = &bias;",
        },
        {
            "#define PP_STR(x) #x\n#define PP_LIT PP_STR(\"a\\\\b\" '\"' '\\\\' +)",
            NULL,
        },
        {
            "#define PP_STR(x) \\\n#x\n#define PP_LIT \\\nPP_STR(\"a\\\\b\" \\\n'\"' '\\\\' +)",
            NULL,
        },
        "#define PP_STR(x) \"bad\"\n#define PP_LIT PP_STR(\"a\")",
        "{ unsigned long pp_warm = sizeof(PP_LIT); (void)pp_warm; }",
        {
            "const char *s = PP_LIT; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)s[k]) % 1000000007; trace = (h * 131 + (unsigned long)bias) % 1000000007;",
            "const char *s = PP_LIT; const char *const *ps = &s; unsigned long h = 1; for (unsigned long k = 0; k + 1 < sizeof(PP_LIT); ++k) h = (h * 131 + (unsigned char)(*ps)[k]) % 1000000007; trace = (h * 131 + (unsigned long)*pb) % 1000000007;",
        },
        "#undef PP_LIT\n#undef PP_STR",
        "\"a\\\\b\" '\"' '\\\\' +",
    },
};

enum
{
    GEN_PP_RULE,
    GEN_PP_WRAP,
    GEN_PP_TYPE,
    GEN_PP_FORM,
    GEN_PP_PLACE,
    GEN_PP_SCALE,
    GEN_PP_DRAWS,
    GEN_PP_WRAPS = 4,
    GEN_PP_CASES = BUSTER_ARRAY_LENGTH(gen_pp_rules) * GEN_PP_WRAPS * BUSTER_ARRAY_LENGTH(gen_scope_types) * GEN_ABI_FORMS * GEN_ABI_PLACES,
};
static const uint8_t gen_pp_limits[GEN_PP_DRAWS] = {
    [GEN_PP_RULE] = BUSTER_ARRAY_LENGTH(gen_pp_rules),
    [GEN_PP_WRAP] = GEN_PP_WRAPS,
    [GEN_PP_TYPE] = BUSTER_ARRAY_LENGTH(gen_scope_types),
    [GEN_PP_FORM] = GEN_ABI_FORMS,
    [GEN_PP_PLACE] = GEN_ABI_PLACES,
    [GEN_PP_SCALE] = 9,
};
_Static_assert(GEN_PP_CASES == 576, "Changing the case numbering needs a new mode");

static inline uint32_t gen_pp_prefix(uint8_t* draws, uint32_t number)
{
    uint32_t index = number == 0 ? GEN_PP_CASES - 1 : (number - 1) % GEN_PP_CASES;
    for (uint32_t i = 0; i < GEN_PP_SCALE; i += 1)
    {
        draws[i] = index % gen_pp_limits[i];
        index /= gen_pp_limits[i];
    }
    return GEN_PP_SCALE;
}

static inline uint32_t gen_pp_hash(const char* text, uint32_t bias)
{
    uint64_t hash = 1;
    for (const char* p = text; *p != '\0'; p += 1)
    {
        hash = (hash * 131 + (uint8_t)*p) % 1000000007;
    }
    return (uint32_t)((hash * 131 + bias) % 1000000007);
}

static inline uint32_t gen_pp_expected(uint32_t rule, uint32_t step)
{
    uint32_t value = 0;
    if (rule == 0)
    {
        value = 9 * step;
    }
    else if (rule == 1)
    {
        value = 11 * step;
    }
    else if (rule == 2)
    {
        value = 710 * step;
    }
    else if (rule == 3)
    {
        value = 307 * step;
    }
    else if (rule == 4)
    {
        value = 508 * step;
    }
    else if (rule == 5)
    {
        value = 10400 * step + 12;
    }
    else
    {
        value = gen_pp_hash(gen_pp_rules[rule].literal, 3 * step);
    }
    return value;
}

typedef struct GenPpCase GenPpCase;
struct GenPpCase
{
    char text[2048];
    uint32_t expected;
    uint8_t slot;
};

// Every directive begins on its own line and every case undefines its macros so batched units
// never leak macro definitions across cases.
static inline bool gen_pp_case(GenPpCase* out, const uint8_t* draws)
{
    const uint32_t rule_id = draws[GEN_PP_RULE];
    const uint32_t wrap = draws[GEN_PP_WRAP];
    const uint32_t form = draws[GEN_PP_FORM];
    const GenPpRule* const rule = &gen_pp_rules[rule_id];
    const char* const type = gen_abi_types[gen_scope_types[draws[GEN_PP_TYPE]]].spelling;
    const char* const defs = rule->defs[form] != NULL ? rule->defs[form] : rule->defs[0];
    const char* const splice = rule->splice_defs[form] != NULL ? rule->splice_defs[form] : rule->splice_defs[0];
    const uint32_t step = 1 + draws[GEN_PP_SCALE];
    out->slot = gen_abi_places[draws[GEN_PP_PLACE]].slot;
    out->expected = gen_pp_expected(rule_id, step);
    int n = -1;
    if (wrap == 0)
    {
        n = snprintf(out->text, sizeof(out->text),
                     "typedef %s T; enum { step = %u }; unsigned long trace = 0; %s\n%s\n%s\n%s\n",
                     type, step, rule->setup[form], defs, rule->use[form], rule->undefs);
    }
    else if (wrap == 1)
    {
        n = snprintf(out->text, sizeof(out->text),
                     "typedef %s T; enum { step = %u }; unsigned long trace = 0; %s\n%s\n%s\n%s\n",
                     type, step, rule->setup[form], splice, rule->use[form], rule->undefs);
    }
    else if (wrap == 2)
    {
        n = snprintf(out->text, sizeof(out->text),
                     "typedef %s T; enum { step = %u }; unsigned long trace = 0; %s\n%s\n%s\n%s\n%s\n%s\n%s\n",
                     type, step, rule->setup[form], rule->poison, rule->warmup, rule->undefs, defs, rule->use[form], rule->undefs);
    }
    else
    {
        n = snprintf(out->text, sizeof(out->text),
                     "typedef %s T; enum { step = %u }; unsigned long trace = 0; %s\n"
                     "#define PP_ON 1\n#if 0\n%s\n#elif PP_ON\n%s\n#else\n%s\n#endif\n#undef PP_ON\n%s\n%s\n",
                     type, step, rule->setup[form], rule->poison, defs, rule->poison, rule->use[form], rule->undefs);
    }
    return n > 0 && (size_t)n < sizeof(out->text);
}

// batch-v1. Six predecessor-contamination scenarios covering macro leaks, macro-conditioned
// shared headers, directory-local header shadowing with #pragma once and guard reset, nested
// compositional and unguarded headers, #pragma pack state and pragma/section/FP-contract state,
// crossed with four CLI flag profiles (each paired with distinct predecessor CLI flags), four
// shared scalar types, direct vs indirect reads and both call positions.
typedef struct GenBatchFile GenBatchFile;
struct GenBatchFile
{
    const char* rel_path;
    const char* content;
};

static const GenBatchFile gen_batch_headers[] = {
    {
        "inc/batch_common.h",
        "#ifndef BATCH_COMMON_H\n"
        "#define BATCH_COMMON_H\n"
        "#include \"batch_pick.h\"\n"
        "static inline unsigned long batch_cli_sig(void)\n"
        "{\n"
        "    unsigned long sig = 0;\n"
        "#ifdef BATCH_CLI\n"
        "    sig += (unsigned long)(BATCH_CLI);\n"
        "#else\n"
        "    sig += 2;\n"
        "#endif\n"
        "#ifdef BATCH_DROP\n"
        "    sig += 500;\n"
        "#endif\n"
        "#ifdef BATCH_FORCED\n"
        "    sig += (unsigned long)(BATCH_FORCED) * 10;\n"
        "#else\n"
        "    sig += 10;\n"
        "#endif\n"
        "#ifdef __STRICT_ANSI__\n"
        "    sig += 200;\n"
        "#endif\n"
        "#if defined(__STDC_HOSTED__) && __STDC_HOSTED__ != 0\n"
        "    sig += 400;\n"
        "#endif\n"
        "#if __has_include(<batch_sys.h>)\n"
        "    sig += 1000;\n"
        "#endif\n"
        "#if __has_include(<batch_after.h>)\n"
        "    sig += 2000;\n"
        "#endif\n"
        "    sig += (unsigned long)(BATCH_Q_VAL) * 4000;\n"
        "    return sig;\n"
        "}\n"
        "#endif\n",
    },
    {
        "inc/batch_alt.h",
        "/* exists for __has_include(BATCH_PROBE) in predecessor */\n",
    },
    {
        "inc/batch_cond.h",
        "#ifndef BATCH_COND_H\n"
        "#define BATCH_COND_H\n"
        "#if 0 && BATCH_DEAD(1)\n"
        "#error dead branch\n"
        "#endif\n"
        "#if defined(BATCH_BRANCH) && BATCH_BRANCH == 1\n"
        "#define BATCH_HDR_NUM 67\n"
        "#define BATCH_HDR_MUL(v) ((v) * 7)\n"
        "#elif defined(BATCH_BRANCH) && BATCH_BRANCH == 2\n"
        "#define BATCH_HDR_NUM 13\n"
        "#define BATCH_HDR_MUL(v) ((v) * 3)\n"
        "#else\n"
        "#define BATCH_HDR_NUM 97\n"
        "#define BATCH_HDR_MUL(v) ((v) * 11)\n"
        "#endif\n"
        "#if __has_include(BATCH_PROBE)\n"
        "#define BATCH_PROBE_HIT 1\n"
        "#else\n"
        "#define BATCH_PROBE_HIT 0\n"
        "#endif\n"
        "static inline unsigned long batch_cond_val(unsigned long v)\n"
        "{\n"
        "    return (unsigned long)BATCH_HDR_MUL(v) + (unsigned long)BATCH_HDR_NUM + (unsigned long)BATCH_PROBE_HIT * 500;\n"
        "}\n"
        "#endif\n",
    },
    {
        "inc/batch_once.h",
        "#pragma once\n"
        "#define BATCH_ONCE_VAL 23\n"
        "static inline unsigned long batch_once_fn(unsigned long v)\n"
        "{\n"
        "    return v + 23;\n"
        "}\n",
    },
    {
        "inc/batch_guarded.h",
        "#ifndef BATCH_GUARDED_H\n"
        "#define BATCH_GUARDED_H\n"
        "#define BATCH_GUARDED_VAL 29\n"
        "#endif\n",
    },
    {
        "inc/batch_pre_only.h",
        "#pragma once\n"
        "static int batch_pre_only_tbl[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };\n"
        "static inline int batch_pre_only_unused(int x)\n"
        "{\n"
        "    return x + batch_pre_only_tbl[0];\n"
        "}\n"
        "static __attribute__((used)) int batch_pre_only_used(void)\n"
        "{\n"
        "    return batch_pre_only_tbl[15];\n"
        "}\n",
    },
    {
        "inc/batch_chain.h",
        "#ifndef BATCH_CHAIN_H\n"
        "#define BATCH_CHAIN_H\n"
        "#include \"batch_mid.h\"\n"
        "static inline unsigned long batch_chain_val(void)\n"
        "{\n"
        "    unsigned long v = batch_mid_val();\n"
        "#if defined(BATCH_CHAIN_ALT) && BATCH_CHAIN_ALT != 0\n"
        "    v += 53;\n"
        "#else\n"
        "    v += 11;\n"
        "#endif\n"
        "    return v;\n"
        "}\n"
        "#endif\n",
    },
    {
        "inc/batch_mid.h",
        "#ifndef BATCH_MID_H\n"
        "#define BATCH_MID_H\n"
        "#include \"batch_pick.h\"\n"
        "#if __has_include(<batch_sys.h>)\n"
        "#include <batch_sys.h>\n"
        "#endif\n"
        "#if __has_include(<batch_after.h>)\n"
        "#include <batch_after.h>\n"
        "#endif\n"
        "static inline unsigned long batch_mid_val(void)\n"
        "{\n"
        "    unsigned long v = (unsigned long)(BATCH_Q_VAL) * 7;\n"
        "#ifdef BATCH_SYS_VAL\n"
        "    v += (unsigned long)(BATCH_SYS_VAL);\n"
        "#endif\n"
        "#ifdef BATCH_AFTER_VAL\n"
        "    v += (unsigned long)(BATCH_AFTER_VAL);\n"
        "#endif\n"
        "    return v;\n"
        "}\n"
        "#endif\n",
    },
    {
        "inc/batch_step.h",
        "batch_acc += BATCH_STEP_ADD;\n",
    },
    {
        "inc/batch_pick.h",
        "#ifndef BATCH_PICK_H\n"
        "#define BATCH_PICK_H\n"
        "#define BATCH_Q_VAL 1\n"
        "#endif\n",
    },
    {
        "inc/batch_force.h",
        "#ifndef BATCH_FORCE_H\n"
        "#define BATCH_FORCE_H\n"
        "#define BATCH_FORCED 11\n"
        "#endif\n",
    },
    {
        "inc/batch_pack_hdr.h",
        "#ifndef BATCH_PACK_HDR_H\n"
        "#define BATCH_PACK_HDR_H\n"
        "#pragma pack(push, 2)\n"
        "struct BatchHdrAligned\n"
        "{\n"
        "    char a;\n"
        "    int b;\n"
        "};\n"
        "#pragma pack(pop)\n"
        "#endif\n",
    },
    {
        "inc/batch_diag_hdr.h",
        "#ifndef BATCH_DIAG_HDR_H\n"
        "#define BATCH_DIAG_HDR_H\n"
        "#pragma GCC diagnostic push\n"
        "#pragma GCC diagnostic ignored \"-Wint-conversion\"\n"
        "static inline unsigned long batch_diag_hdr_val(unsigned long v)\n"
        "{\n"
        "    return v + 17;\n"
        "}\n"
        "#pragma GCC diagnostic pop\n"
        "#endif\n",
    },
    {
        "pre_inc/batch_cond.h",
        "#ifndef BATCH_COND_H\n"
        "#define BATCH_COND_H\n"
        "static inline unsigned long batch_cond_val(unsigned long v)\n"
        "{\n"
        "    return v * 9 + 55;\n"
        "}\n"
        "#endif\n",
    },
    {
        "pre_inc/batch_pick.h",
        "#ifndef BATCH_PICK_H\n"
        "#define BATCH_PICK_H\n"
        "#define BATCH_Q_VAL 9\n"
        "#endif\n",
    },
    {
        "qdir/batch_pick.h",
        "#ifndef BATCH_PICK_H\n"
        "#define BATCH_PICK_H\n"
        "#define BATCH_Q_VAL 3\n"
        "#endif\n",
    },
    {
        "sdir/batch_sys.h",
        "#ifndef BATCH_SYS_H\n"
        "#define BATCH_SYS_H\n"
        "#define BATCH_SYS_VAL 5\n"
        "#endif\n",
    },
    {
        "adir/batch_after.h",
        "#ifndef BATCH_AFTER_H\n"
        "#define BATCH_AFTER_H\n"
        "#define BATCH_AFTER_VAL 7\n"
        "#endif\n",
    },
    {
        "pre/batch_local.h",
        "#pragma once\n"
        "#define BATCH_LOCAL_ID 83\n"
        "struct BatchLocalRec\n"
        "{\n"
        "    long a;\n"
        "    long b;\n"
        "};\n"
        "static inline unsigned long batch_local_fn(unsigned long v)\n"
        "{\n"
        "    return v + 83;\n"
        "}\n",
    },
    {
        "cur/batch_local.h",
        "#pragma once\n"
        "#define BATCH_LOCAL_ID 19\n"
        "struct BatchLocalRec\n"
        "{\n"
        "    int a;\n"
        "};\n"
        "static inline unsigned long batch_local_fn(unsigned long v)\n"
        "{\n"
        "    return v + 19;\n"
        "}\n",
    },
};

typedef struct GenBatchScenario GenBatchScenario;
struct GenBatchScenario
{
    const char* name;
    const char* pre_text;
    const char* target_prologue;
    const char* body[2];
};

static const GenBatchScenario gen_batch_scenarios[] = {
    // 0: predecessor leaves object-like, function-like, __LINE__-override and type-name macros defined at EOF.
    {
        "macro-leak",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 91\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#define BATCH_LEAK 73\n"
        "#define BATCH_FN(x) ((x) + 41)\n"
        "#define BATCH_DYN_LINE (__LINE__ + 19)\n"
        "#define batch_tok 91\n"
        "#define T double\n"
        "int batch_pre_0(void)\n"
        "{\n"
        "    T v = (T)(BATCH_LEAK + BATCH_FN(3) + BATCH_DYN_LINE + batch_tok);\n"
        "    return (int)v + (int)batch_cli_sig();\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "static inline unsigned long batch_sc0_probe(void)\n"
        "{\n"
        "    unsigned long leak = 0;\n"
        "#ifdef BATCH_LEAK\n"
        "    leak += 1000;\n"
        "#endif\n"
        "#ifdef BATCH_FN\n"
        "    leak += 2000;\n"
        "#endif\n"
        "#ifdef BATCH_DYN_LINE\n"
        "    leak += 4000;\n"
        "#endif\n"
        "    return leak;\n"
        "}\n",
        {
            "typedef %s T; enum { step = %u }; T batch_tok = (T)(3 * step); unsigned long trace = (unsigned long)batch_tok * 100000 + batch_cli_sig() + batch_sc0_probe(); ",
            "typedef %s T; enum { step = %u }; T batch_tok = (T)(3 * step); T *pt = &batch_tok; unsigned long trace = (unsigned long)(*pt) * 100000 + batch_cli_sig() + batch_sc0_probe(); ",
        },
    },
    // 1: shared guarded header recorded under different predecessor macros, short-circuit #if and __has_include.
    {
        "macro-hdr",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 92\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#define BATCH_BRANCH 1\n"
        "#define BATCH_DEAD(x) (x)\n"
        "#define BATCH_PROBE \"batch_alt.h\"\n"
        "#include \"batch_cond.h\"\n"
        "int batch_pre_1(void)\n"
        "{\n"
        "    return (int)batch_cond_val(4) + (int)batch_cli_sig();\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#define BATCH_BRANCH 2\n"
        "#define BATCH_DEAD(x) ((x) + 1)\n"
        "#define BATCH_PROBE \"batch_missing_999.h\"\n"
        "#include \"batch_cond.h\"\n",
        {
            "typedef %s T; enum { step = %u }; T v = (T)(5 * step); unsigned long trace = batch_cond_val((unsigned long)v) * 100000 + batch_cli_sig(); ",
            "typedef %s T; enum { step = %u }; T v = (T)(5 * step); T *pv = &v; unsigned long trace = batch_cond_val((unsigned long)(*pv)) * 100000 + batch_cli_sig(); ",
        },
    },
    // 2: directory-local header shadowing, #pragma once reset, guard macro reset and predecessor-only header.
    {
        "hdr-shadow",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 93\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#include \"batch_local.h\"\n"
        "#include \"batch_once.h\"\n"
        "#include \"batch_pre_only.h\"\n"
        "#define BATCH_GUARDED_H 1\n"
        "int batch_pre_2(void)\n"
        "{\n"
        "    struct BatchLocalRec r = { 1, 2 };\n"
        "    return (int)(batch_local_fn(1) + batch_once_fn(1) + (unsigned long)sizeof(r) + (unsigned long)r.a + batch_cli_sig());\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#include \"batch_local.h\"\n"
        "#include \"batch_once.h\"\n"
        "#include \"batch_guarded.h\"\n",
        {
            "typedef %s T; enum { step = %u }; T v = (T)(4 * step); struct BatchLocalRec rec = { (int)v }; "
            "unsigned long trace = (batch_local_fn((unsigned long)rec.a) + batch_once_fn(0) + (unsigned long)BATCH_GUARDED_VAL + (unsigned long)sizeof(rec)) * 100000 + batch_cli_sig(); ",
            "typedef %s T; enum { step = %u }; T v = (T)(4 * step); T *pv = &v; struct BatchLocalRec rec = { (int)(*pv) }; "
            "unsigned long trace = (batch_local_fn((unsigned long)rec.a) + batch_once_fn(0) + (unsigned long)BATCH_GUARDED_VAL + (unsigned long)sizeof(rec)) * 100000 + batch_cli_sig(); ",
        },
    },
    // 3: nested compositional header chain, search-path order and unguarded repeated header inclusion.
    {
        "hdr-chain",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 94\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#define BATCH_CHAIN_ALT 1\n"
        "#include <batch_chain.h>\n"
        "int batch_pre_3(void)\n"
        "{\n"
        "    unsigned long batch_acc = 0;\n"
        "#define BATCH_STEP_ADD 11\n"
        "#include \"batch_step.h\"\n"
        "#include \"batch_step.h\"\n"
        "#undef BATCH_STEP_ADD\n"
        "    return (int)(batch_acc + batch_chain_val() + batch_cli_sig());\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#define BATCH_CHAIN_ALT 0\n"
        "#include <batch_chain.h>\n",
        {
            "typedef %s T; enum { step = %u }; T v = (T)(6 * step); unsigned long batch_acc = (unsigned long)v;\n"
            "#define BATCH_STEP_ADD 4\n"
            "#include \"batch_step.h\"\n"
            "#undef BATCH_STEP_ADD\n"
            "unsigned long trace = (batch_acc + batch_chain_val()) * 100000 + batch_cli_sig();\n",
            "typedef %s T; enum { step = %u }; T v = (T)(6 * step); T *pv = &v; unsigned long batch_acc = (unsigned long)(*pv);\n"
            "#define BATCH_STEP_ADD 4\n"
            "#include \"batch_step.h\"\n"
            "#undef BATCH_STEP_ADD\n"
            "unsigned long trace = (batch_acc + batch_chain_val()) * 100000 + batch_cli_sig();\n",
        },
    },
    // 4: unbalanced #pragma pack(1) left active in predecessor around a push/pop header.
    {
        "flag-pack",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 95\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#pragma pack(1)\n"
        "#include \"batch_pack_hdr.h\"\n"
        "struct BatchPrePacked\n"
        "{\n"
        "    char a;\n"
        "    int b;\n"
        "    short c;\n"
        "};\n"
        "int batch_pre_4(void)\n"
        "{\n"
        "    struct BatchPrePacked p = { 1, 2, 3 };\n"
        "    struct BatchHdrAligned h = { 1, 2 };\n"
        "    return (int)((unsigned long)sizeof(p) + (unsigned long)sizeof(h) + (unsigned long)p.b + (unsigned long)h.b + batch_cli_sig());\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#include \"batch_pack_hdr.h\"\n"
        "struct BatchPackCheck\n"
        "{\n"
        "    char a;\n"
        "    int b;\n"
        "    short c;\n"
        "};\n",
        {
            "typedef %s T; enum { step = %u }; T v = (T)(7 * step); struct BatchPackCheck s = { 1, (int)v, 2 }; "
            "unsigned long off = (unsigned long)((const char *)&s.b - (const char *)&s); "
            "unsigned long trace = ((unsigned long)s.b + (unsigned long)sizeof(s) * 10 + off * 100 + (unsigned long)sizeof(struct BatchHdrAligned)) * 100000 + batch_cli_sig(); ",
            "typedef %s T; enum { step = %u }; T v = (T)(7 * step); T *pv = &v; struct BatchPackCheck s = { 1, (int)(*pv), 2 }; "
            "unsigned long off = (unsigned long)((const char *)&s.b - (const char *)&s); "
            "unsigned long trace = ((unsigned long)s.b + (unsigned long)sizeof(s) * 10 + off * 100 + (unsigned long)sizeof(struct BatchHdrAligned)) * 100000 + batch_cli_sig(); ",
        },
    },
    // 5: diagnostic pragma, FP_CONTRACT OFF, dense/non-plain .data, .bss, .rodata and used/inline state in predecessor.
    {
        "flag-state",
        "#undef BATCH_CLI\n"
        "#define BATCH_CLI 96\n"
        "#undef BATCH_DROP\n"
        "#define BATCH_DROP 1\n"
        "#undef BATCH_FORCED\n"
        "#define BATCH_FORCED 99\n"
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#pragma GCC diagnostic push\n"
        "#pragma GCC diagnostic ignored \"-Wunknown-pragmas\"\n"
        "#pragma STDC FP_CONTRACT OFF\n"
        "#pragma GCC diagnostic ignored \"-Wint-conversion\"\n"
        "#include \"batch_diag_hdr.h\"\n"
        "static int batch_pre_dense[] = { 5, 12, 4, 9 };\n"
        "static int batch_pre_expr[] = { 9 * 0, 3 + 4 };\n"
        "static int batch_pre_bss[8];\n"
        "static const char batch_pre_str[] = \"predecessor-rodata-payload\";\n"
        "static inline int batch_pre_inl(int x)\n"
        "{\n"
        "    return x + batch_pre_dense[1];\n"
        "}\n"
        "static __attribute__((used)) int batch_pre_keep(void)\n"
        "{\n"
        "    return batch_pre_inl(batch_pre_expr[1]) + batch_pre_bss[0] + (unsigned char)batch_pre_str[0];\n"
        "}\n"
        "int batch_pre_5(void)\n"
        "{\n"
        "    return (int)(batch_diag_hdr_val(2) + (unsigned long)batch_pre_keep() + batch_cli_sig());\n"
        "}\n",
        "#include \"batch_pick.h\"\n"
        "#include \"batch_common.h\"\n"
        "#include \"batch_diag_hdr.h\"\n"
        "static const int batch_tgt_a[] = { 5 };\n"
        "static const int batch_tgt_b[] = { 1 + 1, 2, 3, 4 };\n"
        "static const char batch_tgt_str[] = \"batch-ok\";\n"
        "static __attribute__((noinline)) double batch_fma_probe(double a, double b, double c)\n"
        "{\n"
        "    return a * b + c;\n"
        "}\n",
        {
            "typedef %s T; enum { step = %u }; T v = (T)(9 * step); unsigned long fpv = (unsigned long)batch_fma_probe((double)v, 2.0, 1.0); "
            "unsigned long acc = batch_diag_hdr_val((unsigned long)v) + fpv + (unsigned long)batch_tgt_a[0] + (unsigned long)batch_tgt_b[0] + (unsigned long)batch_tgt_b[3] + (unsigned long)(unsigned char)batch_tgt_str[0]; "
            "unsigned long trace = acc * 100000 + batch_cli_sig(); ",
            "typedef %s T; enum { step = %u }; T v = (T)(9 * step); T *pv = &v; unsigned long fpv = (unsigned long)batch_fma_probe((double)(*pv), 2.0, 1.0); "
            "unsigned long acc = batch_diag_hdr_val((unsigned long)(*pv)) + fpv + (unsigned long)batch_tgt_a[0] + (unsigned long)batch_tgt_b[0] + (unsigned long)batch_tgt_b[3] + (unsigned long)(unsigned char)batch_tgt_str[0]; "
            "unsigned long trace = acc * 100000 + batch_cli_sig(); ",
        },
    },
};

enum
{
    GEN_BATCH_SCENARIO,
    GEN_BATCH_FLAGS,
    GEN_BATCH_TYPE,
    GEN_BATCH_FORM,
    GEN_BATCH_PLACE,
    GEN_BATCH_SCALE,
    GEN_BATCH_DRAWS,
    GEN_BATCH_SCENARIOS = BUSTER_ARRAY_LENGTH(gen_batch_scenarios),
    GEN_BATCH_FLAG_SETS = 4,
    GEN_BATCH_CASES = GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS * BUSTER_ARRAY_LENGTH(gen_scope_types) * GEN_ABI_FORMS * GEN_ABI_PLACES,
};
static const uint8_t gen_batch_limits[GEN_BATCH_DRAWS] = {
    [GEN_BATCH_SCENARIO] = GEN_BATCH_SCENARIOS,
    [GEN_BATCH_FLAGS] = GEN_BATCH_FLAG_SETS,
    [GEN_BATCH_TYPE] = BUSTER_ARRAY_LENGTH(gen_scope_types),
    [GEN_BATCH_FORM] = GEN_ABI_FORMS,
    [GEN_BATCH_PLACE] = GEN_ABI_PLACES,
    [GEN_BATCH_SCALE] = 7,
};
_Static_assert(GEN_BATCH_SCENARIOS == 6 && GEN_BATCH_CASES == 384, "Changing the case numbering needs a new mode");

static inline uint32_t gen_batch_prefix(uint8_t* draws, uint32_t number)
{
    uint32_t index = number == 0 ? GEN_BATCH_CASES - 1 : (number - 1) % GEN_BATCH_CASES;
    for (uint32_t i = 0; i < GEN_BATCH_SCALE; i += 1)
    {
        draws[i] = index % gen_batch_limits[i];
        index /= gen_batch_limits[i];
    }
    return GEN_BATCH_SCALE;
}

static inline uint32_t gen_batch_cli_sig(uint32_t flags)
{
    static const uint32_t sigs[GEN_BATCH_FLAG_SETS] = {
        4412,
        4615,
        15313,
        5417,
    };
    return sigs[flags % GEN_BATCH_FLAG_SETS];
}

static inline uint32_t gen_batch_expected(uint32_t scenario, uint32_t flags, uint32_t step)
{
    static const uint32_t chain_vals[GEN_BATCH_FLAG_SETS] = {
        18,
        18,
        44,
        23,
    };
    const uint32_t cli = gen_batch_cli_sig(flags);
    uint32_t hi = 0;
    if (scenario == 0)
    {
        hi = 3 * step;
    }
    else if (scenario == 1)
    {
        hi = 15 * step + 13;
    }
    else if (scenario == 2)
    {
        hi = 4 * step + 75;
    }
    else if (scenario == 3)
    {
        hi = 6 * step + 4 + chain_vals[flags % GEN_BATCH_FLAG_SETS];
    }
    else if (scenario == 4)
    {
        hi = 7 * step + 526;
    }
    else
    {
        hi = 27 * step + 127;
    }
    return hi * 100000 + cli;
}

typedef struct GenBatchCase GenBatchCase;
struct GenBatchCase
{
    char text[1024];
    uint32_t expected;
    uint8_t scenario;
    uint8_t flags;
    uint8_t slot;
};

static inline bool gen_batch_case(GenBatchCase* out, const uint8_t* draws)
{
    const uint32_t scenario = draws[GEN_BATCH_SCENARIO];
    const uint32_t flags = draws[GEN_BATCH_FLAGS];
    const uint32_t form = draws[GEN_BATCH_FORM];
    const char* const type = gen_abi_types[gen_scope_types[draws[GEN_BATCH_TYPE]]].spelling;
    const uint32_t step = 1 + draws[GEN_BATCH_SCALE];
    out->scenario = (uint8_t)scenario;
    out->flags = (uint8_t)flags;
    out->slot = gen_abi_places[draws[GEN_BATCH_PLACE]].slot;
    out->expected = gen_batch_expected(scenario, flags, step);
    const int n = snprintf(out->text, sizeof(out->text), gen_batch_scenarios[scenario].body[form], type, step);
    return n > 0 && (size_t)n < sizeof(out->text);
}

static inline bool gen_batch_mkdir(const char* path)
{
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

static inline bool gen_batch_write_file(const char* path, const char* text)
{
    FILE* const file = fopen(path, "w");
    bool ok = file != NULL;
    if (ok)
    {
        const size_t len = strlen(text);
        ok = fwrite(text, 1, len, file) == len;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static inline bool gen_batch_write_tree(const char* src_root, uint32_t scenario)
{
    static const char* const subdirs[] = {
        "inc",
        "pre_inc",
        "qdir",
        "sdir",
        "adir",
        "pre",
        "cur",
    };
    char path[4096];
    bool ok = gen_batch_mkdir(src_root);
    for (uint32_t i = 0; ok && i < BUSTER_ARRAY_LENGTH(subdirs); i += 1)
    {
        const int n = snprintf(path, sizeof(path), "%s/%s", src_root, subdirs[i]);
        ok = n > 0 && (size_t)n < sizeof(path) && gen_batch_mkdir(path);
    }
    if (ok)
    {
        char ready[4096];
        const int rn = snprintf(ready, sizeof(ready), "%s/.headers_v1", src_root);
        struct stat st;
        if (rn <= 0 || (size_t)rn >= sizeof(ready))
        {
            ok = false;
        }
        else if (stat(ready, &st) != 0)
        {
            for (uint32_t i = 0; ok && i < BUSTER_ARRAY_LENGTH(gen_batch_headers); i += 1)
            {
                const int n = snprintf(path, sizeof(path), "%s/%s", src_root, gen_batch_headers[i].rel_path);
                ok = n > 0 && (size_t)n < sizeof(path) && gen_batch_write_file(path, gen_batch_headers[i].content);
            }
            ok = ok && gen_batch_write_file(ready, "ok\n");
        }
    }
    if (ok)
    {
        const int n = snprintf(path, sizeof(path), "%s/pre/pre.c", src_root);
        ok = n > 0 && (size_t)n < sizeof(path) && gen_batch_write_file(path, gen_batch_scenarios[scenario].pre_text);
    }
    return ok;
}

// Appends the target or predecessor CLI flags for FLAGS (paths relative to REL_SRC) into OUT.
static inline uint32_t gen_batch_flags_argv(uint32_t flags, bool pre, const char* rel_src, char paths[8][128], char* out[24])
{
    uint32_t n = 0;
    snprintf(paths[0], sizeof(paths[0]), "%s/inc", rel_src);
    snprintf(paths[1], sizeof(paths[1]), "%s/pre_inc", rel_src);
    snprintf(paths[2], sizeof(paths[2]), "%s/qdir", rel_src);
    snprintf(paths[3], sizeof(paths[3]), "%s/sdir", rel_src);
    snprintf(paths[4], sizeof(paths[4]), "%s/adir", rel_src);
    snprintf(paths[5], sizeof(paths[5]), "%s/inc/batch_force.h", rel_src);
    if (pre)
    {
        if (flags == 0)
        {
            out[n++] = "-std=c17";
            out[n++] = "-ffreestanding";
            out[n++] = "-I";
            out[n++] = paths[1];
            out[n++] = "-I";
            out[n++] = paths[0];
            out[n++] = "-DBATCH_CLI=91";
            out[n++] = "-DBATCH_DROP=88";
        }
        else if (flags == 1)
        {
            out[n++] = "-std=c99";
            out[n++] = "-I";
            out[n++] = paths[1];
            out[n++] = "-I";
            out[n++] = paths[0];
            out[n++] = "-DBATCH_CLI=87";
            out[n++] = "-DBATCH_DROP=77";
        }
        else if (flags == 2)
        {
            out[n++] = "-std=gnu17";
            out[n++] = "-fhosted";
            out[n++] = "-I";
            out[n++] = paths[1];
            out[n++] = "-I";
            out[n++] = paths[0];
            out[n++] = "-DBATCH_CLI=83";
        }
        else
        {
            out[n++] = "-std=c11";
            out[n++] = "-MD";
            out[n++] = "-I";
            out[n++] = paths[1];
            out[n++] = "-I";
            out[n++] = paths[0];
            out[n++] = "-DBATCH_CLI=89";
        }
    }
    else if (flags == 0)
    {
        out[n++] = "-std=gnu17";
        out[n++] = "-I";
        out[n++] = paths[0];
    }
    else if (flags == 1)
    {
        out[n++] = "-std=c17";
        out[n++] = "-I";
        out[n++] = paths[0];
        out[n++] = "-DBATCH_CLI=5";
        out[n++] = "-DBATCH_DROP=99";
        out[n++] = "-UBATCH_DROP";
    }
    else if (flags == 2)
    {
        out[n++] = "-std=c17";
        out[n++] = "-ffreestanding";
        out[n++] = "-I";
        out[n++] = paths[0];
        out[n++] = "-iquote";
        out[n++] = paths[2];
        out[n++] = "-isystem";
        out[n++] = paths[3];
        out[n++] = "-idirafter";
        out[n++] = paths[4];
        out[n++] = "-include";
        out[n++] = paths[5];
        out[n++] = "-DBATCH_CLI=3";
    }
    else
    {
        out[n++] = "-std=gnu17";
        out[n++] = "-MD";
        out[n++] = "-I";
        out[n++] = paths[0];
        out[n++] = "-isystem";
        out[n++] = paths[3];
        out[n++] = "-DBATCH_CLI=7";
    }
    return n;
}

static inline unsigned char* gen_batch_read_bytes(const char* path, size_t* out_len)
{
    unsigned char* data = NULL;
    *out_len = 0;
    FILE* const file = fopen(path, "rb");
    struct stat st;
    if (file != NULL && fstat(fileno(file), &st) == 0 && st.st_size >= 0)
    {
        const size_t size = (size_t)st.st_size;
        data = malloc(size + 1);
        if (data != NULL)
        {
            const size_t got = fread(data, 1, size, file);
            if (got == size)
            {
                data[size] = 0;
                *out_len = size;
            }
            else
            {
                free(data);
                data = NULL;
            }
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return data;
}

typedef enum GenBatchCheckKind
{
    GEN_BATCH_CHECK_NONE = 0,
    GEN_BATCH_CHECK_ALONE_COMPILE,
    GEN_BATCH_CHECK_PRE_COMPILE,
    GEN_BATCH_CHECK_BATCH_COMPILE,
    GEN_BATCH_CHECK_ALONE_OUT,
    GEN_BATCH_CHECK_STALE_OUT,
    GEN_BATCH_CHECK_PRE_OUT,
    GEN_BATCH_CHECK_TARGET_OBJ,
    GEN_BATCH_CHECK_TARGET_DEP,
} GenBatchCheckKind;

static inline bool gen_batch_check_object(const char* path, const char* what, char* reason, size_t cap)
{
    size_t len = 0;
    unsigned char* const data = gen_batch_read_bytes(path, &len);
    const bool ok = data != NULL && len >= 64 && data[0] == 0x7f && data[1] == 'E' && data[2] == 'L' && data[3] == 'F';
    if (!ok && reason != NULL && cap > 0)
    {
        snprintf(reason, cap, "missing or invalid %s (%zu bytes)", what, len);
    }
    free(data);
    return ok;
}

static inline bool gen_batch_check_depfile(const char* path, const char* what, char* reason, size_t cap)
{
    size_t len = 0;
    unsigned char* const data = gen_batch_read_bytes(path, &len);
    const bool ok = data != NULL && len > 0;
    if (!ok && reason != NULL && cap > 0)
    {
        snprintf(reason, cap, "missing or empty %s", what);
    }
    free(data);
    return ok;
}

static inline bool gen_batch_compare_files(const char* alone_path, const char* batch_path, const char* what, char* reason, size_t cap)
{
    size_t alone_len = 0;
    size_t batch_len = 0;
    unsigned char* const alone = gen_batch_read_bytes(alone_path, &alone_len);
    unsigned char* const batch = gen_batch_read_bytes(batch_path, &batch_len);
    bool equal = false;
    if (alone == NULL || batch == NULL || alone_len == 0 || batch_len == 0)
    {
        if (reason != NULL && cap > 0)
        {
            snprintf(reason, cap, "missing or unreadable %s (%zu vs %zu bytes)", what, batch_len, alone_len);
        }
    }
    else if (alone_len == batch_len && memcmp(alone, batch, alone_len) == 0)
    {
        equal = true;
    }
    else if (reason != NULL && cap > 0)
    {
        const size_t limit = alone_len < batch_len ? alone_len : batch_len;
        size_t at = 0;
        while (at < limit && alone[at] == batch[at])
        {
            at += 1;
        }
        if (at < limit)
        {
            snprintf(reason, cap, "batch %s differs from alone (%zu vs %zu bytes, first diff at %zu: %02x vs %02x)",
                     what, batch_len, alone_len, at, (unsigned)batch[at], (unsigned)alone[at]);
        }
        else
        {
            snprintf(reason, cap, "batch %s differs in length from alone (%zu vs %zu bytes)", what, batch_len, alone_len);
        }
    }
    free(alone);
    free(batch);
    return equal;
}

// Injects a planted batch state leak into TARGET_TEXT when compiling after PRE_TEXT in the same batch.
// Returns true iff a leak triggered and was written to OUT.
static inline bool gen_batch_inject_leak(const char* name, const char* pre_text, const char* target_text, char* out, size_t cap)
{
    bool leaked = false;
    if (strcmp(name, "batch-macro") == 0 && strstr(pre_text, "#define BATCH_LEAK 73") != NULL)
    {
        const char* const hit = strstr(target_text, "#include \"batch_common.h\"");
        if (hit != NULL)
        {
            const size_t prefix = (size_t)(hit - target_text);
            const char* const inject = "#define BATCH_LEAK 73\n";
            const size_t ilen = strlen(inject);
            const size_t tail = strlen(hit);
            if (prefix + ilen + tail + 1 <= cap)
            {
                memcpy(out, target_text, prefix);
                memcpy(out + prefix, inject, ilen);
                memcpy(out + prefix + ilen, hit, tail + 1);
                leaked = true;
            }
        }
    }
    else if (strcmp(name, "batch-hdr") == 0 && strstr(pre_text, "#define BATCH_BRANCH 1") != NULL)
    {
        const char* const h1 = strstr(target_text, "#define BATCH_BRANCH 2");
        const char* const h2 = h1 != NULL ? strstr(h1, "#define BATCH_PROBE \"batch_missing_999.h\"") : NULL;
        if (h2 != NULL)
        {
            const char* const r1 = "#define BATCH_BRANCH 1";
            const char* const r2 = "#define BATCH_PROBE \"batch_alt.h\"";
            const size_t p1 = (size_t)(h1 - target_text);
            const size_t f1 = strlen("#define BATCH_BRANCH 2");
            const size_t mid = (size_t)(h2 - (h1 + f1));
            const size_t f2 = strlen("#define BATCH_PROBE \"batch_missing_999.h\"");
            const size_t tail = strlen(h2 + f2);
            const size_t r1_len = strlen(r1);
            const size_t r2_len = strlen(r2);
            if (p1 + r1_len + mid + r2_len + tail + 1 <= cap)
            {
                size_t at = 0;
                memcpy(out + at, target_text, p1);
                at += p1;
                memcpy(out + at, r1, r1_len);
                at += r1_len;
                memcpy(out + at, h1 + f1, mid);
                at += mid;
                memcpy(out + at, r2, r2_len);
                at += r2_len;
                memcpy(out + at, h2 + f2, tail + 1);
                leaked = true;
            }
        }
    }
    else if (strcmp(name, "batch-pack") == 0 && strstr(pre_text, "#pragma pack(1)") != NULL)
    {
        const char* const hit = strstr(target_text, "struct BatchPackCheck");
        if (hit != NULL)
        {
            const size_t prefix = (size_t)(hit - target_text);
            const char* const inject = "#pragma pack(1)\n";
            const size_t ilen = strlen(inject);
            const size_t tail = strlen(hit);
            if (prefix + ilen + tail + 1 <= cap)
            {
                memcpy(out, target_text, prefix);
                memcpy(out + prefix, inject, ilen);
                memcpy(out + prefix + ilen, hit, tail + 1);
                leaked = true;
            }
        }
    }
    else if (strcmp(name, "batch-noop") == 0)
    {
        const size_t len = strlen(target_text);
        const char* const inject = "\n/* batch-noop */\n";
        const size_t ilen = strlen(inject);
        if (len + ilen + 1 <= cap)
        {
            memcpy(out, target_text, len);
            memcpy(out + len, inject, ilen + 1);
            leaked = true;
        }
    }
    else if (strcmp(name, "batch-obj") == 0 && strstr(pre_text, "batch_pre_dense") != NULL)
    {
        const size_t len = strlen(target_text);
        const char* const inject = "\nstatic const volatile unsigned int batch_leaked_pad[4] __attribute__((used)) = { 0x12345678, 1, 2, 3 };\n";
        const size_t ilen = strlen(inject);
        if (len + ilen + 1 <= cap)
        {
            memcpy(out, target_text, len);
            memcpy(out + len, inject, ilen + 1);
            leaked = true;
        }
    }
    else if ((strcmp(name, "batch-group-obj") == 0 || strcmp(name, "batch-group-mix") == 0 ||
              strcmp(name, "batch-group-dep") == 0 || strcmp(name, "batch-group-both-refuse") == 0) &&
             (strstr(target_text, " f1(") != NULL || strstr(target_text, " c1(") != NULL))
    {
        const size_t len = strlen(target_text);
        const char* const inject = "\nstatic const volatile unsigned int batch_leaked_pad[4] __attribute__((used)) = { 0x12345678, 1, 2, 3 };\n";
        const size_t ilen = strlen(inject);
        if (len + ilen + 1 <= cap)
        {
            memcpy(out, target_text, len);
            memcpy(out + len, inject, ilen + 1);
            leaked = true;
        }
    }
    return leaked;
}

// num-v1. All 14 shared scalar types crossed with 8 boundary points per type (zero, one, endpoints
// and neighbors for the 11 integer types; hex, decimal, subnormal and integer-conversion IEEE-754
// midpoints and neighbors for float, double and long double), compile-time constant vs runtime
// evaluation, direct vs pointer read and argument vs return call positions.
typedef struct GenNumPoint GenNumPoint;
struct GenNumPoint
{
    const char* const_expr;
    const char* rt_setup;
    const char* rt_expr;
    uint64_t lo;
    uint64_t hi;
};

enum
{
    GEN_NUM_POINTS = 8,
    GEN_NUM_EVALS = 2,
    GEN_NUM_TYPE = 0,
    GEN_NUM_POINT = 1,
    GEN_NUM_EVAL = 2,
    GEN_NUM_FORM = 3,
    GEN_NUM_PLACE = 4,
    GEN_NUM_SCALE = 5,
    GEN_NUM_DRAWS = 6,
    GEN_NUM_CASES = GEN_ABI_TYPES * GEN_NUM_POINTS * GEN_NUM_EVALS * GEN_ABI_FORMS * GEN_ABI_PLACES,
};

static const uint8_t gen_num_limits[GEN_NUM_DRAWS] = {
    [GEN_NUM_TYPE] = GEN_ABI_TYPES,
    [GEN_NUM_POINT] = GEN_NUM_POINTS,
    [GEN_NUM_EVAL] = GEN_NUM_EVALS,
    [GEN_NUM_FORM] = GEN_ABI_FORMS,
    [GEN_NUM_PLACE] = GEN_ABI_PLACES,
    [GEN_NUM_SCALE] = 7,
};
_Static_assert(GEN_NUM_CASES == 896, "Changing the case numbering needs a new mode");

static const uint8_t gen_num_nbytes[GEN_ABI_TYPES] = {
    [GEN_ABI_INT] = 4,
    [GEN_ABI_LONG] = 8,
    [GEN_ABI_UNSIGNED] = 4,
    [GEN_ABI_ULONG] = 8,
    [GEN_ABI_CHAR] = 1,
    [GEN_ABI_UCHAR] = 1,
    [GEN_ABI_SHORT] = 2,
    [GEN_ABI_USHORT] = 2,
    [GEN_ABI_BOOL] = 1,
    [GEN_ABI_FLOAT] = 4,
    [GEN_ABI_DOUBLE] = 8,
    [GEN_ABI_INT128] = 16,
    [GEN_ABI_UINT128] = 16,
    [GEN_ABI_LDOUBLE] = 10,
};

static const GenNumPoint gen_num_points[GEN_ABI_TYPES][GEN_NUM_POINTS] = {
    [GEN_ABI_INT] = {
        { "0", "volatile int nz = 0;", "nz", UINT64_C(0x00000000), 0 },
        { "1", "volatile int nz = 0;", "1 + nz", UINT64_C(0x00000001), 0 },
        { "-1", "volatile int nz = 0;", "-1 + nz", UINT64_C(0xffffffff), 0 },
        { "-2147483647 - 1", "volatile int nb = -2147483647;", "nb - 1", UINT64_C(0x80000000), 0 },
        { "-2147483647", "volatile int nb = -2147483646;", "nb - 1", UINT64_C(0x80000001), 0 },
        { "2147483646", "volatile int nb = 2147483645;", "nb + 1", UINT64_C(0x7ffffffe), 0 },
        { "2147483647", "volatile int nb = 2147483646;", "nb + 1", UINT64_C(0x7fffffff), 0 },
        { "-32769", "volatile int nb = -32768;", "nb - 1", UINT64_C(0xffff7fff), 0 },
    },
    [GEN_ABI_LONG] = {
        { "0L", "volatile long nz = 0L;", "nz", UINT64_C(0x0000000000000000), 0 },
        { "1L", "volatile long nz = 0L;", "1L + nz", UINT64_C(0x0000000000000001), 0 },
        { "-1L", "volatile long nz = 0L;", "-1L + nz", UINT64_C(0xffffffffffffffff), 0 },
        { "-9223372036854775807L - 1L", "volatile long nb = -9223372036854775807L;", "nb - 1L", UINT64_C(0x8000000000000000), 0 },
        { "-9223372036854775807L", "volatile long nb = -9223372036854775806L;", "nb - 1L", UINT64_C(0x8000000000000001), 0 },
        { "9223372036854775806L", "volatile long nb = 9223372036854775805L;", "nb + 1L", UINT64_C(0x7ffffffffffffffe), 0 },
        { "9223372036854775807L", "volatile long nb = 9223372036854775806L;", "nb + 1L", UINT64_C(0x7fffffffffffffff), 0 },
        { "2147483648L", "volatile long nb = 2147483647L;", "nb + 1L", UINT64_C(0x0000000080000000), 0 },
    },
    [GEN_ABI_UNSIGNED] = {
        { "0U", "volatile unsigned nz = 0U;", "nz", UINT64_C(0x00000000), 0 },
        { "1U", "volatile unsigned nz = 0U;", "1U + nz", UINT64_C(0x00000001), 0 },
        { "65536U", "volatile unsigned nb = 65535U;", "nb + 1U", UINT64_C(0x00010000), 0 },
        { "2147483647U", "volatile unsigned nb = 2147483648U;", "nb - 1U", UINT64_C(0x7fffffff), 0 },
        { "2147483648U", "volatile unsigned nb = 2147483647U;", "nb + 1U", UINT64_C(0x80000000), 0 },
        { "2147483649U", "volatile unsigned nb = 2147483648U;", "nb + 1U", UINT64_C(0x80000001), 0 },
        { "4294967294U", "volatile unsigned nb = 0U;", "nb - 2U", UINT64_C(0xfffffffe), 0 },
        { "4294967295U", "volatile unsigned nb = 0U;", "nb - 1U", UINT64_C(0xffffffff), 0 },
    },
    [GEN_ABI_ULONG] = {
        { "0UL", "volatile unsigned long nz = 0UL;", "nz", UINT64_C(0x0000000000000000), 0 },
        { "1UL", "volatile unsigned long nz = 0UL;", "1UL + nz", UINT64_C(0x0000000000000001), 0 },
        { "4294967296UL", "volatile unsigned long nb = 4294967295UL;", "nb + 1UL", UINT64_C(0x0000000100000000), 0 },
        { "9223372036854775807UL", "volatile unsigned long nb = 9223372036854775808UL;", "nb - 1UL", UINT64_C(0x7fffffffffffffff), 0 },
        { "9223372036854775808UL", "volatile unsigned long nb = 9223372036854775807UL;", "nb + 1UL", UINT64_C(0x8000000000000000), 0 },
        { "9223372036854775809UL", "volatile unsigned long nb = 9223372036854775808UL;", "nb + 1UL", UINT64_C(0x8000000000000001), 0 },
        { "18446744073709551614UL", "volatile unsigned long nb = 0UL;", "nb - 2UL", UINT64_C(0xfffffffffffffffe), 0 },
        { "18446744073709551615UL", "volatile unsigned long nb = 0UL;", "nb - 1UL", UINT64_C(0xffffffffffffffff), 0 },
    },
    [GEN_ABI_CHAR] = {
        { "(signed char)0", "volatile int nz = 0;", "(signed char)nz", UINT64_C(0x00), 0 },
        { "(signed char)1", "volatile int nz = 0;", "(signed char)(1 + nz)", UINT64_C(0x01), 0 },
        { "(signed char)-1", "volatile int nz = 0;", "(signed char)(-1 + nz)", UINT64_C(0xff), 0 },
        { "(signed char)-128", "volatile int nb = -127;", "(signed char)(nb - 1)", UINT64_C(0x80), 0 },
        { "(signed char)-127", "volatile int nb = -126;", "(signed char)(nb - 1)", UINT64_C(0x81), 0 },
        { "(signed char)126", "volatile int nb = 125;", "(signed char)(nb + 1)", UINT64_C(0x7e), 0 },
        { "(signed char)127", "volatile int nb = 126;", "(signed char)(nb + 1)", UINT64_C(0x7f), 0 },
        { "(signed char)-2", "volatile int nb = -1;", "(signed char)(nb - 1)", UINT64_C(0xfe), 0 },
    },
    [GEN_ABI_UCHAR] = {
        { "(unsigned char)0", "volatile unsigned nz = 0U;", "(unsigned char)nz", UINT64_C(0x00), 0 },
        { "(unsigned char)1", "volatile unsigned nz = 0U;", "(unsigned char)(1U + nz)", UINT64_C(0x01), 0 },
        { "(unsigned char)2", "volatile unsigned nb = 1U;", "(unsigned char)(nb + 1U)", UINT64_C(0x02), 0 },
        { "(unsigned char)127", "volatile unsigned nb = 128U;", "(unsigned char)(nb - 1U)", UINT64_C(0x7f), 0 },
        { "(unsigned char)128", "volatile unsigned nb = 127U;", "(unsigned char)(nb + 1U)", UINT64_C(0x80), 0 },
        { "(unsigned char)129", "volatile unsigned nb = 128U;", "(unsigned char)(nb + 1U)", UINT64_C(0x81), 0 },
        { "(unsigned char)254", "volatile unsigned nb = 256U;", "(unsigned char)(nb - 2U)", UINT64_C(0xfe), 0 },
        { "(unsigned char)255", "volatile unsigned nb = 0U;", "(unsigned char)(nb - 1U)", UINT64_C(0xff), 0 },
    },
    [GEN_ABI_SHORT] = {
        { "(short)0", "volatile int nz = 0;", "(short)nz", UINT64_C(0x0000), 0 },
        { "(short)1", "volatile int nz = 0;", "(short)(1 + nz)", UINT64_C(0x0001), 0 },
        { "(short)-1", "volatile int nz = 0;", "(short)(-1 + nz)", UINT64_C(0xffff), 0 },
        { "(short)-32768", "volatile int nb = -32767;", "(short)(nb - 1)", UINT64_C(0x8000), 0 },
        { "(short)-32767", "volatile int nb = -32766;", "(short)(nb - 1)", UINT64_C(0x8001), 0 },
        { "(short)32766", "volatile int nb = 32765;", "(short)(nb + 1)", UINT64_C(0x7ffe), 0 },
        { "(short)32767", "volatile int nb = 32766;", "(short)(nb + 1)", UINT64_C(0x7fff), 0 },
        { "(short)-129", "volatile int nb = -128;", "(short)(nb - 1)", UINT64_C(0xff7f), 0 },
    },
    [GEN_ABI_USHORT] = {
        { "(unsigned short)0", "volatile unsigned nz = 0U;", "(unsigned short)nz", UINT64_C(0x0000), 0 },
        { "(unsigned short)1", "volatile unsigned nz = 0U;", "(unsigned short)(1U + nz)", UINT64_C(0x0001), 0 },
        { "(unsigned short)256", "volatile unsigned nb = 255U;", "(unsigned short)(nb + 1U)", UINT64_C(0x0100), 0 },
        { "(unsigned short)32767", "volatile unsigned nb = 32768U;", "(unsigned short)(nb - 1U)", UINT64_C(0x7fff), 0 },
        { "(unsigned short)32768", "volatile unsigned nb = 32767U;", "(unsigned short)(nb + 1U)", UINT64_C(0x8000), 0 },
        { "(unsigned short)32769", "volatile unsigned nb = 32768U;", "(unsigned short)(nb + 1U)", UINT64_C(0x8001), 0 },
        { "(unsigned short)65534", "volatile unsigned nb = 65536U;", "(unsigned short)(nb - 2U)", UINT64_C(0xfffe), 0 },
        { "(unsigned short)65535", "volatile unsigned nb = 0U;", "(unsigned short)(nb - 1U)", UINT64_C(0xffff), 0 },
    },
    [GEN_ABI_BOOL] = {
        { "(_Bool)0", "volatile int nb = 0;", "(_Bool)nb", UINT64_C(0x00), 0 },
        { "(_Bool)1", "volatile int nb = 1;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)2", "volatile int nb = 2;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)-1", "volatile int nb = -1;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)256", "volatile int nb = 256;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)4294967296UL", "volatile unsigned long nb = 4294967296UL;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)0.5", "volatile double nb = 0.5;", "(_Bool)nb", UINT64_C(0x01), 0 },
        { "(_Bool)-0.0", "volatile double nb = -0.0;", "(_Bool)nb", UINT64_C(0x00), 0 },
    },
    [GEN_ABI_FLOAT] = {
        { "0x1.000001p0f", "volatile float na = 1.0f; volatile float nh = 0x1p-24f;", "na + nh", UINT64_C(0x3f800000), 0 },
        { "0x1.000003p0f", "volatile float na = 0x1.000002p0f; volatile float nh = 0x1p-24f;", "na + nh", UINT64_C(0x3f800002), 0 },
        { "0x1.000001000001p0f", "volatile double nx = 0x1.000001000001p0;", "(float)nx", UINT64_C(0x3f800001), 0 },
        { "1.000000059604644775390625f", "volatile float na = -1.0f; volatile float nh = 0x1p-24f;", "-(na - nh)", UINT64_C(0x3f800000), 0 },
        { "1.000000178813934326171875f", "volatile float na = -0x1.000002p0f; volatile float nh = 0x1p-24f;", "-(na - nh)", UINT64_C(0x3f800002), 0 },
        { "1.00000005960464477539062500001f", "volatile float na = 0.5f; volatile float nb = 0x1.000003p-1f;", "na + nb", UINT64_C(0x3f800001), 0 },
        { "0x1.000001p-150f", "volatile double nx = 0x1.000001p-150;", "(float)nx", UINT64_C(0x00000001), 0 },
        { "(float)((1U << 24) + 3U)", "volatile unsigned nu = (1U << 24) + 3U;", "(float)nu", UINT64_C(0x4b800002), 0 },
    },
    [GEN_ABI_DOUBLE] = {
        { "0x1.00000000000008p0", "volatile double na = 1.0; volatile double nh = 0x1p-53;", "na + nh", UINT64_C(0x3ff0000000000000), 0 },
        { "0x1.00000000000018p0", "volatile double na = 0x1.0000000000001p0; volatile double nh = 0x1p-53;", "na + nh", UINT64_C(0x3ff0000000000002), 0 },
        { "0x1.0000000000000802p0", "volatile long double nx = 0x1.0000000000000802p0L;", "(double)nx", UINT64_C(0x3ff0000000000001), 0 },
        { "1.00000000000000011102230246251565404236316680908203125", "volatile double na = -1.0; volatile double nh = 0x1p-53;", "-(na - nh)", UINT64_C(0x3ff0000000000000), 0 },
        { "1.00000000000000033306690738754696212708950042724609375", "volatile double na = -0x1.0000000000001p0; volatile double nh = 0x1p-53;", "-(na - nh)", UINT64_C(0x3ff0000000000002), 0 },
        { "1.000000000000000111022302462515654042363166809082031250001", "volatile double na = 0.5; volatile double nb = 0x1.00000000000018p-1;", "na + nb", UINT64_C(0x3ff0000000000001), 0 },
        { "0x1.000001p-1075", "volatile long double nx = 0x1.000001p-1075L;", "(double)nx", UINT64_C(0x0000000000000001), 0 },
        { "(double)((1UL << 53) + 3UL)", "volatile unsigned long nu = (1UL << 53) + 3UL;", "(double)nu", UINT64_C(0x4340000000000002), 0 },
    },
    [GEN_ABI_INT128] = {
        { "(T)0", "volatile T nz = 0;", "nz", UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000) },
        { "(T)1", "volatile T nz = 0;", "(T)1 + nz", UINT64_C(0x0000000000000001), UINT64_C(0x0000000000000000) },
        { "(T)-1", "volatile T nz = 0;", "(T)-1 + nz", UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff) },
        { "(-(((T)1 << 126) - 1) * 2 - 2)", "volatile T nb = (-(((T)1 << 126) - 1) * 2 - 1);", "nb - 1", UINT64_C(0x0000000000000000), UINT64_C(0x8000000000000000) },
        { "(-(((T)1 << 126) - 1) * 2 - 1)", "volatile T nb = (-(((T)1 << 126) - 1) * 2);", "nb - 1", UINT64_C(0x0000000000000001), UINT64_C(0x8000000000000000) },
        { "((((T)1 << 126) - 1) * 2)", "volatile T nb = ((((T)1 << 126) - 1) * 2 - 1);", "nb + 1", UINT64_C(0xfffffffffffffffe), UINT64_C(0x7fffffffffffffff) },
        { "((((T)1 << 126) - 1) * 2 + 1)", "volatile T nb = ((((T)1 << 126) - 1) * 2);", "nb + 1", UINT64_C(0xffffffffffffffff), UINT64_C(0x7fffffffffffffff) },
        { "((T)1 << 63)", "volatile T nb = (((T)1 << 63) - 1);", "nb + 1", UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000000) },
    },
    [GEN_ABI_UINT128] = {
        { "(T)0", "volatile T nz = 0;", "nz", UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000) },
        { "(T)1", "volatile T nz = 0;", "(T)1 + nz", UINT64_C(0x0000000000000001), UINT64_C(0x0000000000000000) },
        { "((T)1 << 64)", "volatile T nb = (((T)1 << 64) - 1);", "nb + 1", UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000001) },
        { "(((T)1 << 127) - 1)", "volatile T nb = ((T)1 << 127);", "nb - 1", UINT64_C(0xffffffffffffffff), UINT64_C(0x7fffffffffffffff) },
        { "((T)1 << 127)", "volatile T nb = (((T)1 << 127) - 1);", "nb + 1", UINT64_C(0x0000000000000000), UINT64_C(0x8000000000000000) },
        { "(((T)1 << 127) + 1)", "volatile T nb = ((T)1 << 127);", "nb + 1", UINT64_C(0x0000000000000001), UINT64_C(0x8000000000000000) },
        { "(~(T)0 - 1)", "volatile T nb = 0;", "nb - 2", UINT64_C(0xfffffffffffffffe), UINT64_C(0xffffffffffffffff) },
        { "(~(T)0)", "volatile T nb = 0;", "nb - 1", UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff) },
    },
    [GEN_ABI_LDOUBLE] = {
        { "0x1.0000000000000001p0L", "volatile long double na = 1.0L; volatile long double nh = 0x1p-64L;", "na + nh", UINT64_C(0x8000000000000000), UINT64_C(0x3fff) },
        { "0x1.0000000000000003p0L", "volatile long double na = 0x1.0000000000000002p0L; volatile long double nh = 0x1p-64L;", "na + nh", UINT64_C(0x8000000000000002), UINT64_C(0x3fff) },
        { "0x1.0000000000000001000001p0L", "volatile long double na = 1.0L; volatile long double nh = 0x1.0000000000000002p-64L;", "na + nh", UINT64_C(0x8000000000000001), UINT64_C(0x3fff) },
        { "1.0000000000000000000542101086242752217003726400434970855712890625L", "volatile long double na = -1.0L; volatile long double nh = 0x1p-64L;", "-(na - nh)", UINT64_C(0x8000000000000000), UINT64_C(0x3fff) },
        { "1.0000000000000000001626303258728256651011179201304912567138671875L", "volatile long double na = -0x1.0000000000000002p0L; volatile long double nh = 0x1p-64L;", "-(na - nh)", UINT64_C(0x8000000000000002), UINT64_C(0x3fff) },
        { "1.0000000000000000000542101086242752217003726400434970855712890625001L", "volatile long double na = 0.5L; volatile long double nb = 0x1.0000000000000003p-1L;", "na + nb", UINT64_C(0x8000000000000001), UINT64_C(0x3fff) },
        { "0x1.000001p-16446L", "volatile long double na = 0x1.000001p-16382L; volatile long double nb = 0x1p-64L;", "na * nb", UINT64_C(0x0000000000000001), UINT64_C(0x0000) },
        { "(long double)((__extension__(unsigned __int128)1 << 64) + 3)", "__extension__ volatile unsigned __int128 nu = (__extension__(unsigned __int128)1 << 64) + 3;", "(long double)nu", UINT64_C(0x8000000000000002), UINT64_C(0x403f) },
    },
};

static inline uint32_t gen_num_prefix(uint8_t* draws, uint32_t number)
{
    uint32_t index = number == 0 ? GEN_NUM_CASES - 1 : (number - 1) % GEN_NUM_CASES;
    for (uint32_t i = 0; i < GEN_NUM_SCALE; i += 1)
    {
        draws[i] = index % gen_num_limits[i];
        index /= gen_num_limits[i];
    }
    return GEN_NUM_SCALE;
}

static inline uint32_t gen_num_expected(uint32_t type, uint32_t point, uint32_t step)
{
    const GenNumPoint* const pt = &gen_num_points[type % GEN_ABI_TYPES][point % GEN_NUM_POINTS];
    const uint32_t nb = gen_num_nbytes[type % GEN_ABI_TYPES];
    uint64_t hash = 1;
    for (uint32_t k = 0; k < nb; k += 1)
    {
        const uint64_t word = k < 8 ? pt->lo : pt->hi;
        const uint8_t byte = (uint8_t)((word >> (8 * (k & 7))) & 0xff);
        hash = (hash * 131 + byte) % 1000000007;
    }
    return (uint32_t)((hash * 131 + step) % 1000000007);
}

typedef struct GenNumCase GenNumCase;
struct GenNumCase
{
    char text[1024];
    uint32_t expected;
    uint8_t type;
    uint8_t point;
    uint8_t eval;
    uint8_t slot;
};

static inline bool gen_num_case(GenNumCase* out, const uint8_t* draws)
{
    const uint32_t type = draws[GEN_NUM_TYPE];
    const uint32_t point = draws[GEN_NUM_POINT];
    const uint32_t eval = draws[GEN_NUM_EVAL];
    const uint32_t form = draws[GEN_NUM_FORM];
    const uint32_t step = 1 + draws[GEN_NUM_SCALE];
    const GenNumPoint* const pt = &gen_num_points[type][point];
    const char* const spelling = gen_abi_types[type].spelling;
    const char* const ext = (type == GEN_ABI_INT128 || type == GEN_ABI_UINT128) ? "__extension__ " : "";
    const uint32_t nb = gen_num_nbytes[type];
    const char* const read = form == 0 ? "T nr = nv;" : "T *npv = &nv; T nr = *npv;";
    char exp_bytes[128];
    size_t eb_len = 0;
    bool eb_ok = true;
    for (uint32_t k = 0; eb_ok && k < nb; k += 1)
    {
        const uint64_t word = k < 8 ? pt->lo : pt->hi;
        const uint32_t byte = (uint32_t)((word >> (8 * (k & 7))) & 0xff);
        const int bn = snprintf(exp_bytes + eb_len, sizeof(exp_bytes) - eb_len, "%s%u", k == 0 ? "" : ",", byte);
        eb_ok = bn > 0 && (size_t)bn < sizeof(exp_bytes) - eb_len;
        if (eb_ok)
        {
            eb_len += (size_t)bn;
        }
    }
    out->type = (uint8_t)type;
    out->point = (uint8_t)point;
    out->eval = (uint8_t)eval;
    out->slot = gen_abi_places[draws[GEN_NUM_PLACE]].slot;
    out->expected = gen_num_expected(type, point, step);
    int n = -1;
    if (eb_ok && eval == 0)
    {
        n = snprintf(out->text, sizeof(out->text),
                     "%stypedef %s T; static const T nc = %s; T nv = nc; %s "
                     "static const unsigned char nb_exp[%u] = {%s}; unsigned char nb_arr[%u]; memcpy(nb_arr, &nr, %u); "
                     "unsigned long h = 1; unsigned long nb_diff = 0; "
                     "for (unsigned long k = 0; k < %u; k += 1) { h = (h * 131 + nb_arr[k]) %% 1000000007; "
                     "if (nb_arr[k] != nb_exp[k] && nb_diff == 0) { nb_diff = ((k + 1UL) << 8) | nb_arr[k]; } } "
                     "unsigned long trace = nb_diff != 0 ? 1000000007UL + nb_diff : (h * 131 + %uUL) %% 1000000007; ",
                     ext, spelling, pt->const_expr, read, nb, exp_bytes, nb, nb, nb, step);
    }
    else if (eb_ok)
    {
        n = snprintf(out->text, sizeof(out->text),
                     "%stypedef %s T; %s T nv = %s; %s "
                     "static const unsigned char nb_exp[%u] = {%s}; unsigned char nb_arr[%u]; memcpy(nb_arr, &nr, %u); "
                     "unsigned long h = 1; unsigned long nb_diff = 0; "
                     "for (unsigned long k = 0; k < %u; k += 1) { h = (h * 131 + nb_arr[k]) %% 1000000007; "
                     "if (nb_arr[k] != nb_exp[k] && nb_diff == 0) { nb_diff = ((k + 1UL) << 8) | nb_arr[k]; } } "
                     "unsigned long trace = nb_diff != 0 ? 1000000007UL + nb_diff : (h * 131 + %uUL) %% 1000000007; ",
                     ext, spelling, pt->rt_setup, pt->rt_expr, read, nb, exp_bytes, nb, nb, nb, step);
    }
    return eb_ok && n > 0 && (size_t)n < sizeof(out->text);
}

// limit-v1. Shared registry of 32 Wavefront compiler limits, each exercised just below, at and
// above its bound across direct vs pointer reads and argument vs return call positions.
typedef struct GenLimitEntry GenLimitEntry;
struct GenLimitEntry
{
    const char* name;
    const char* macro;
    uint32_t below;
    uint32_t at;
    uint32_t above;
    const char* diag;
    bool uses_cli;
    bool uses_headers;
};

static const GenLimitEntry gen_limit_registry[] = {
    { "fn-params", "BUSTER_WF_MAX_PARAMS", 127, 128, 129, "function parameter count exceeds BUSTER_WF_MAX_PARAMS", false, false },
    { "call-args", "BUSTER_WF_MAX_PARAMS", 127, 128, 129, "call argument count exceeds BUSTER_WF_MAX_PARAMS", false, false },
    { "pp-params", "BUSTER_WF_PP_MAX_PARAMS", 127, 128, 129, "a macro has more than 128 parameters", false, false },
    { "array-dims-row", "BUSTER_WF_MAX_DIMS", 15, 16, 17, "a declarator with more than sixteen array dimensions in a row is not supported", false, false },
    { "array-dims-total", "BUSTER_WF_DECL_DIMS", 63, 64, 65, "a declarator with more than 64 array dimensions is not supported", false, false },
    { "qualified-stars", "BUSTER_WF_QUALIFIED_STARS", 15, 16, 17, "a qualifier behind more than sixteen pointers in a row is not supported", false, false },
    { "decl-parens", "BUSTER_WF_DECL_LEVELS - 1", 62, 63, 64, "a declarator with more than 63 parentheses inside one another is not supported", false, false },
    { "struct-nest", "BUSTER_WF_STRUCT_NEST_MAX", 63, 64, 65, "struct nesting depth exceeded", false, false },
    { "paren-depth", "BUSTER_WF_PLACE_DEPTHS - 1", 254, 255, 256, "parentheses nested 256 or more levels deep", false, false },
    { "brace-depth", "BUSTER_WF_PLACE_DEPTHS - 2", 252, 253, 254, "braces nested 255 or more levels deep", false, false },
    { "expr-stack", "BUSTER_WF_EXPR_OSP_LIMIT + 1", 62, 63, 64, "expression stack capacity exceeded", false, false },
    { "pp-if-depth", "pp_if_stack", 63, 64, 65, "preprocessor #if nesting depth exceeded", false, false },
    { "include-depth", "BUSTER_WF_MAX_INC_DEPTH - 1", 62, 63, 64, "include nesting depth exceeded", false, true },
    { "pragma-pack-stack", "pragma_pack_stk", 15, 16, 17, "pragma pack stack overflow", false, false },
    { "pragma-vis-stack", "pragma_visibility_stk", 15, 16, 17, "#pragma GCC visibility push stack overflow", false, false },
    { "push-macro-stack", "BUSTER_WF_MAX_PUSH_MACROS", 127, 128, 129, "pragma push_macro stack overflow", false, false },
    { "pragma-weak", "BUSTER_WF_MAX_PRAGMA_WEAK", 63, 64, 65, "more than 64 names made weak by #pragma weak", false, false },
    { "init-fns", "BUSTER_WF_MAX_INIT_FNS", 63, 64, 65, "more than 64 constructor and destructor functions in one unit", false, false },
    { "extra-sections", "BUSTER_WF_MAX_EXTRA_SECS", 31, 32, 33, "more than 32 sections added by attributes in one unit", false, false },
    { "section-objs", "BUSTER_WF_MAX_SEC_OBJS", 255, 256, 257, "more than 256 objects placed by the section attribute in one unit", false, false },
    { "align-bytes", "wf_req_align_check_cold", 2048, 4096, 8192, "requested alignment above 4096 is not supported", false, false },
    { "vector-bytes", "BUSTER_WF_MAX_VECTOR", 2048, 4096, 8192, "a vector of more than 4096 bytes is not supported", false, false },
    { "offsetof-dyn", "wf_offsetof_dyn_subscripts", 7, 8, 9, "an offsetof with more than eight subscripts that are not constant is not supported", false, false },
    { "desig-ranges", "BUSTER_WF_INIT_RANGES", 2, 3, 4, "more than three ranges in one designator are not supported", false, false },
    { "cleanups", "BUSTER_WF_MAX_CLEANUPS", 511, 512, 513, "more than 512 cleanup variables and arrays of variable length in scope at once", false, false },
    { "sym-aliases", "BUSTER_WF_MAX_SYM_ALIASES", 255, 256, 257, "symbol alias table capacity exceeded", false, false },
    { "fn-aligns", "BUSTER_WF_MAX_FN_ALIGNS", 1023, 1024, 1025, "more than 1024 functions with the aligned attribute in one unit", false, false },
    { "cli-inc-dirs", "BUSTER_WF_MAX_INC_DIRS", 63, 64, 65, "too many include directories (64 at most)", true, false },
    { "cli-undefs", "BUSTER_WF_CLI_MAX_UNDEFS", 63, 64, 65, "too many -U names (64 at most)", true, false },
    { "cli-includes", "BUSTER_WF_CLI_MAX_INCLUDES", 15, 16, 17, "too many -include files (16 at most)", true, true },
    { "cli-dep-targets", "BUSTER_WF_CLI_MAX_TARGETS", 15, 16, 17, "too many depfile targets (16 at most)", true, false },
    { "cli-defines", "BUSTER_WF_MAX_CLI_DEFS", 253, 254, 255, "too many -D definitions (254 at most)", true, false },
};

enum
{
    GEN_LIMIT_ENTRY = 0,
    GEN_LIMIT_POS = 1,
    GEN_LIMIT_FORM = 2,
    GEN_LIMIT_PLACE = 3,
    GEN_LIMIT_SCALE = 4,
    GEN_LIMIT_DRAWS = 5,
    GEN_LIMIT_COUNT = BUSTER_ARRAY_LENGTH(gen_limit_registry),
    GEN_LIMIT_POSITIONS = 3,
    GEN_LIMIT_CASES = GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS * GEN_ABI_FORMS * GEN_ABI_PLACES,
};

static const uint8_t gen_limit_limits[GEN_LIMIT_DRAWS] = {
    [GEN_LIMIT_ENTRY] = GEN_LIMIT_COUNT,
    [GEN_LIMIT_POS] = GEN_LIMIT_POSITIONS,
    [GEN_LIMIT_FORM] = GEN_ABI_FORMS,
    [GEN_LIMIT_PLACE] = GEN_ABI_PLACES,
    [GEN_LIMIT_SCALE] = 7,
};
_Static_assert(GEN_LIMIT_COUNT == 32 && GEN_LIMIT_CASES == 384, "Changing the case numbering needs a new mode");

static inline uint32_t gen_limit_prefix(uint8_t* draws, uint32_t number)
{
    uint32_t index = number == 0 ? GEN_LIMIT_CASES - 1 : (number - 1) % GEN_LIMIT_CASES;
    for (uint32_t i = 0; i < GEN_LIMIT_SCALE; i += 1)
    {
        draws[i] = index % gen_limit_limits[i];
        index /= gen_limit_limits[i];
    }
    return GEN_LIMIT_SCALE;
}

static inline uint32_t gen_limit_count_for(uint32_t entry, uint32_t pos)
{
    const GenLimitEntry* const e = &gen_limit_registry[entry % GEN_LIMIT_COUNT];
    return pos == 0 ? e->below : pos == 1 ? e->at : e->above;
}

static inline uint32_t gen_limit_expected(uint32_t entry, uint32_t pos, uint32_t step)
{
    const uint32_t n = gen_limit_count_for(entry, pos);
    uint32_t base = 0;
    if (entry == 0)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            base += (i % 7) + 1;
        }
    }
    else if (entry == 1)
    {
        base = n - 1;
        for (uint32_t i = 0; i + 1 < n; i += 1)
        {
            base += (i % 7) + 1;
        }
    }
    else if (entry == 2)
    {
        base = 1 + ((n - 1) % 5) + 1 + n;
    }
    else if (entry == 3)
    {
        base = 7 + n;
    }
    else if (entry == 4 || entry == 5)
    {
        base = 8 + n;
    }
    else if (entry == 6)
    {
        base = 11 + n;
    }
    else if (entry == 7)
    {
        base = 13 + n;
    }
    else if (entry == 8)
    {
        base = 17 + n;
    }
    else if (entry == 9)
    {
        base = 19 + n;
    }
    else if (entry == 10)
    {
        base = 23 + n;
    }
    else if (entry == 11)
    {
        base = 29 + n;
    }
    else if (entry == 12)
    {
        base = 59 + n;
    }
    else if (entry == 13)
    {
        base = 5 + n;
    }
    else if (entry == 14)
    {
        base = 31 + n;
    }
    else if (entry == 15)
    {
        base = 37 + n;
    }
    else if (entry == 16)
    {
        base = 2 + n;
    }
    else if (entry == 17)
    {
        base = n;
    }
    else if (entry == 18)
    {
        base = 1 + n;
    }
    else if (entry == 19)
    {
        base = 3 + n;
    }
    else if (entry == 20)
    {
        base = 141 + n;
    }
    else if (entry == 21)
    {
        base = n;
    }
    else if (entry == 22)
    {
        base = ((uint32_t)1 << n) - 1;
    }
    else if (entry == 23)
    {
        base = 43 + n;
    }
    else if (entry == 24)
    {
        base = n;
    }
    else if (entry == 25)
    {
        base = 106 + n;
    }
    else if (entry == 26)
    {
        base = 3 + n;
    }
    else if (entry == 27)
    {
        base = 61 + n;
    }
    else if (entry == 28)
    {
        base = 62 + n;
    }
    else if (entry == 29)
    {
        base = 64 + n;
    }
    else if (entry == 30)
    {
        base = 64 + n;
    }
    else
    {
        base = 67 + n;
    }
    return base * 10 + step;
}

typedef struct GenLimitBuf GenLimitBuf;
struct GenLimitBuf
{
    char* data;
    size_t len;
    size_t cap;
    bool ok;
};

static inline void __attribute__((format(printf, 2, 3))) gen_limit_put(GenLimitBuf* b, const char* fmt, ...)
{
    if (b->ok)
    {
        va_list args;
        va_start(args, fmt);
        const int n = vsnprintf(b->data + b->len, b->cap - b->len, fmt, args);
        va_end(args);
        if (n < 0 || (size_t)n >= b->cap - b->len)
        {
            b->ok = false;
        }
        else
        {
            b->len += (size_t)n;
        }
    }
}

static inline void gen_limit_repeat_str(GenLimitBuf* b, const char* s, uint32_t count)
{
    for (uint32_t i = 0; b->ok && i < count; i += 1)
    {
        gen_limit_put(b, "%s", s);
    }
}

// Expands MNAME COUNT times using a binary/octal macro ladder so high-count limits stay compact.
static inline void gen_limit_repeat_macro(GenLimitBuf* b, const char* mname, uint32_t count)
{
    static const uint32_t sizes[6] = { 64, 16, 8, 4, 2, 1 };
    static const char* const names[6] = { "LIM_R64", "LIM_R16", "LIM_R8", "LIM_R4", "LIM_R2", NULL };
    gen_limit_put(b,
                  "#define LIM_R2(p) %s(p##a) %s(p##b)\n"
                  "#define LIM_R4(p) LIM_R2(p##a) LIM_R2(p##b)\n"
                  "#define LIM_R8(p) LIM_R4(p##a) LIM_R4(p##b)\n"
                  "#define LIM_R16(p) LIM_R8(p##a) LIM_R8(p##b)\n"
                  "#define LIM_R64(p) LIM_R16(p##a) LIM_R16(p##b) LIM_R16(p##c) LIM_R16(p##d)\n",
                  mname, mname);
    uint32_t rem = count;
    uint32_t idx = 0;
    for (uint32_t s = 0; b->ok && s < 6; s += 1)
    {
        const char* const call = names[s] != NULL ? names[s] : mname;
        while (b->ok && rem >= sizes[s])
        {
            gen_limit_put(b, "%s(k%u_)\n", call, idx);
            idx += 1;
            rem -= sizes[s];
        }
    }
    gen_limit_put(b, "#undef LIM_R64\n#undef LIM_R16\n#undef LIM_R8\n#undef LIM_R4\n#undef LIM_R2\n");
}

typedef struct GenLimitCase GenLimitCase;
struct GenLimitCase
{
    char prologue[12288];
    char body[512];
    uint32_t expected;
    uint32_t count;
    uint8_t entry;
    uint8_t pos;
    uint8_t slot;
};

static inline bool gen_limit_case(GenLimitCase* out, const uint8_t* draws)
{
    const uint32_t entry = draws[GEN_LIMIT_ENTRY];
    const uint32_t pos = draws[GEN_LIMIT_POS];
    const uint32_t form = draws[GEN_LIMIT_FORM];
    const uint32_t step = 1 + draws[GEN_LIMIT_SCALE];
    const uint32_t n = gen_limit_count_for(entry, pos);
    out->entry = (uint8_t)entry;
    out->pos = (uint8_t)pos;
    out->count = n;
    out->slot = gen_abi_places[draws[GEN_LIMIT_PLACE]].slot;
    out->expected = gen_limit_expected(entry, pos, step);
    out->prologue[0] = '\0';
    GenLimitBuf b = {
        .data = out->prologue,
        .len = 0,
        .cap = sizeof(out->prologue),
        .ok = true,
    };
    if (entry == 0)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) int lim_fn(");
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "%sint p%u", i > 0 ? ", " : "", i);
        }
        gen_limit_put(&b, ") { return ");
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "%sp%u", i > 0 ? " + " : "", i);
        }
        gen_limit_put(&b, "; }\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_fn(");
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "%s%u", i > 0 ? ", " : "", (i % 7) + 1);
        }
        gen_limit_put(&b, "); }\n");
    }
    else if (entry == 1)
    {
        gen_limit_put(&b,
                      "static __attribute__((noinline)) int lim_vfn(int c, ...) { __builtin_va_list ap; __builtin_va_start(ap, c); "
                      "int s = c; for (int i = 0; i < c; i += 1) s += __builtin_va_arg(ap, int); __builtin_va_end(ap); return s; }\n"
                      "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_vfn(%u",
                      n - 1);
        for (uint32_t i = 0; i + 1 < n; i += 1)
        {
            gen_limit_put(&b, ", %u", (i % 7) + 1);
        }
        gen_limit_put(&b, "); }\n");
    }
    else if (entry == 2)
    {
        gen_limit_put(&b, "#define LIM_M(");
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "%sp%u", i > 0 ? ", " : "", i);
        }
        gen_limit_put(&b, ") ((p0) + (p%u) + %u)\n"
                          "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)LIM_M(",
                      n - 1, n);
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "%s%u", i > 0 ? ", " : "", (i % 5) + 1);
        }
        gen_limit_put(&b, "); }\n#undef LIM_M\n");
    }
    else if (entry == 3)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { int lim_da");
        gen_limit_repeat_str(&b, "[1]", n);
        gen_limit_put(&b, "; lim_da");
        gen_limit_repeat_str(&b, "[0]", n);
        gen_limit_put(&b, " = %u; return (unsigned long)lim_da", 7 + n);
        gen_limit_repeat_str(&b, "[0]", n);
        gen_limit_put(&b, "; }\n");
    }
    else if (entry == 4)
    {
        char cur[512] = "lim_dt";
        char nxt[512];
        uint32_t rem = n;
        while (b.ok && rem > 0)
        {
            const uint32_t k = rem > 16 ? 16 : rem;
            size_t pos_n = (size_t)snprintf(nxt, sizeof(nxt), "(*%s)", cur);
            for (uint32_t j = 0; j < k && pos_n + 4 < sizeof(nxt); j += 1)
            {
                memcpy(nxt + pos_n, "[1]", 4);
                pos_n += 3;
            }
            if (pos_n + 1 >= sizeof(nxt))
            {
                b.ok = false;
            }
            else
            {
                memcpy(cur, nxt, pos_n + 1);
            }
            rem -= k;
        }
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { int %s = 0; return (unsigned long)sizeof(lim_dt) + %uUL; }\n", cur, n);
    }
    else if (entry == 5)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)sizeof(int");
        gen_limit_repeat_str(&b, " *", n);
        gen_limit_put(&b, " const) + %uUL; }\n", n);
    }
    else if (entry == 6)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { int ");
        gen_limit_repeat_str(&b, "(", n);
        gen_limit_put(&b, "lim_dp");
        gen_limit_repeat_str(&b, ")", n);
        gen_limit_put(&b, " = %u; return (unsigned long)lim_dp; }\n", 11 + n);
    }
    else if (entry == 7)
    {
        gen_limit_put(&b, "struct lim_s0 { ");
        gen_limit_repeat_str(&b, "struct { ", n - 1);
        gen_limit_put(&b, "int v; ");
        gen_limit_repeat_str(&b, "} m; ", n - 1);
        gen_limit_put(&b, "};\nstatic __attribute__((noinline)) unsigned long lim_run(void) { struct lim_s0 s = { 0 }; s.");
        gen_limit_repeat_str(&b, "m.", n - 1);
        gen_limit_put(&b, "v = %u; return (unsigned long)s.", 13 + n);
        gen_limit_repeat_str(&b, "m.", n - 1);
        gen_limit_put(&b, "v; }\n");
    }
    else if (entry == 8)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) int lim_pf(int a) { return ");
        gen_limit_repeat_str(&b, "(", n);
        gen_limit_put(&b, "a");
        gen_limit_repeat_str(&b, ")", n);
        gen_limit_put(&b, "; }\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_pf(%u); }\n", 17 + n);
    }
    else if (entry == 9)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) int lim_bf(int a) { ");
        gen_limit_repeat_str(&b, "{ ", n);
        gen_limit_put(&b, "a += 1; ");
        gen_limit_repeat_str(&b, "} ", n);
        gen_limit_put(&b, "return a; }\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_bf(%u); }\n", 18 + n);
    }
    else if (entry == 10)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) int lim_ef(int a) { return ");
        gen_limit_repeat_str(&b, "a ? 1 : (", n);
        gen_limit_put(&b, "%u", n);
        gen_limit_repeat_str(&b, ")", n);
        gen_limit_put(&b, "; }\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_ef(0) + 23UL; }\n");
    }
    else if (entry == 11)
    {
        gen_limit_repeat_str(&b, "#if 0\n#elif 1\n", n);
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return %uUL; }\n", 29 + n);
        gen_limit_repeat_str(&b, "#endif\n", n);
    }
    else if (entry == 12)
    {
        gen_limit_put(&b, "#include \"h1.h\"\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)LIM_INC_VAL + %uUL; }\n", n);
    }
    else if (entry == 13)
    {
        gen_limit_repeat_str(&b, "#pragma pack(push, 1)\n", n);
        gen_limit_put(&b, "struct lim_pk { char a; int b; };\n");
        gen_limit_repeat_str(&b, "#pragma pack(pop)\n", n);
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)sizeof(struct lim_pk) + %uUL; }\n", n);
    }
    else if (entry == 14)
    {
        gen_limit_repeat_str(&b, "#pragma GCC visibility push(default)\n", n);
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return %uUL; }\n", 31 + n);
        gen_limit_repeat_str(&b, "#pragma GCC visibility pop\n", n);
    }
    else if (entry == 15)
    {
        gen_limit_put(&b, "#define LIM_PM 37\n");
        gen_limit_repeat_str(&b, "#pragma push_macro(\"LIM_PM\")\n", n);
        gen_limit_repeat_str(&b, "#pragma pop_macro(\"LIM_PM\")\n", n);
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)LIM_PM + %uUL; }\n#undef LIM_PM\n", n);
    }
    else if (entry == 16)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "#pragma weak lim_w%u\nint lim_w%u(void) { return 1; }\n", i, i);
        }
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(lim_w0() + lim_w%u() + %u); }\n", n - 1, n);
    }
    else if (entry == 17)
    {
        gen_limit_put(&b, "static int lim_cval;\n#define LIM_CI(k) static __attribute__((constructor)) void lim_ci_##k(void) { lim_cval += 1; }\n");
        gen_limit_repeat_macro(&b, "LIM_CI", n);
        gen_limit_put(&b, "#undef LIM_CI\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_cval; }\n");
    }
    else if (entry == 18)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            gen_limit_put(&b, "static int lim_es%u __attribute__((section(\"lim_s%u\"))) = %u;\n", i, i, i + 1);
        }
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(lim_es0 + lim_es%u); }\n", n - 1);
    }
    else if (entry == 19)
    {
        gen_limit_put(&b,
                      "#define LIM_SO(k) static int lim_so_##k __attribute__((section(\"lim_one\"))) = 1;\n"
                      "static int lim_so_first __attribute__((section(\"lim_one\"))) = 1;\n");
        gen_limit_repeat_macro(&b, "LIM_SO", n - 2);
        gen_limit_put(&b,
                      "static int lim_so_last __attribute__((section(\"lim_one\"))) = 2;\n#undef LIM_SO\n"
                      "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(lim_so_first + lim_so_last + %u); }\n",
                      n);
    }
    else if (entry == 20)
    {
        gen_limit_put(&b,
                      "static __attribute__((noinline)) unsigned long lim_run(void) { static _Alignas(%u) char buf[8] = { 41 }; "
                      "return (unsigned long)buf[0] + (((unsigned long)&buf & %uUL) == 0 ? 100UL : 0UL) + %uUL; }\n",
                      n, n - 1, n);
    }
    else if (entry == 21)
    {
        gen_limit_put(&b, "typedef int lim_v __attribute__((vector_size(%u)));\n"
                          "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)sizeof(lim_v); }\n",
                      n);
    }
    else if (entry == 22)
    {
        gen_limit_put(&b, "struct lim_od { char a");
        gen_limit_repeat_str(&b, "[2]", n);
        gen_limit_put(&b, "; };\nstatic __attribute__((noinline)) unsigned long lim_run(void) { volatile int i = 1; return (unsigned long)__builtin_offsetof(struct lim_od, a");
        gen_limit_repeat_str(&b, "[i]", n);
        gen_limit_put(&b, "); }\n");
    }
    else if (entry == 23)
    {
        gen_limit_put(&b, "static int lim_dr");
        gen_limit_repeat_str(&b, "[3]", n);
        gen_limit_put(&b, " = { ");
        gen_limit_repeat_str(&b, "[0 ... 1]", n);
        gen_limit_put(&b, " = 43 };\nstatic __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)lim_dr");
        gen_limit_repeat_str(&b, "[1]", n);
        gen_limit_put(&b, " + %uUL; }\n", n);
    }
    else if (entry == 24)
    {
        gen_limit_put(&b,
                      "static int lim_cu_sum;\nstatic void lim_cu(int *p) { lim_cu_sum += *p; }\n"
                      "#define LIM_CU(k) int lim_c_##k __attribute__((cleanup(lim_cu))) = 1;\n"
                      "static __attribute__((noinline)) unsigned long lim_run(void) { lim_cu_sum = 0; {\n");
        gen_limit_repeat_macro(&b, "LIM_CU", n);
        gen_limit_put(&b, "} return (unsigned long)lim_cu_sum; }\n#undef LIM_CU\n");
    }
    else if (entry == 25)
    {
        gen_limit_put(&b,
                      "static int lim_target(void) { return 53; }\n"
                      "#define LIM_SA(k) static int lim_al_##k(void) __attribute__((alias(\"lim_target\")));\n"
                      "static int lim_al_first(void) __attribute__((alias(\"lim_target\")));\n");
        gen_limit_repeat_macro(&b, "LIM_SA", n - 2);
        gen_limit_put(&b,
                      "static int lim_al_last(void) __attribute__((alias(\"lim_target\")));\n#undef LIM_SA\n"
                      "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(lim_al_first() + lim_al_last() + %u); }\n",
                      n);
    }
    else if (entry == 26)
    {
        gen_limit_put(&b,
                      "#define LIM_FA(k) static __attribute__((aligned(16))) int lim_fa_##k(void) { return 1; }\n"
                      "static __attribute__((aligned(16))) int lim_fa_first(void) { return 1; }\n");
        gen_limit_repeat_macro(&b, "LIM_FA", n - 2);
        gen_limit_put(&b,
                      "static __attribute__((aligned(16))) int lim_fa_last(void) { return 2; }\n#undef LIM_FA\n"
                      "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(lim_fa_first() + lim_fa_last() + %u); }\n",
                      n);
    }
    else if (entry == 27)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return %uUL; }\n", 61 + n);
    }
    else if (entry == 28)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return %uUL; }\n", 62 + n);
    }
    else if (entry == 29)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)LIM_CLI_INC_OK + %uUL; }\n", 63 + n);
    }
    else if (entry == 30)
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return %uUL; }\n", 64 + n);
    }
    else
    {
        gen_limit_put(&b, "static __attribute__((noinline)) unsigned long lim_run(void) { return (unsigned long)(65 + LIM_D0 + LIM_D%u + %u); }\n", n - 1, n);
    }
    int bn = -1;
    if (form == 0)
    {
        bn = snprintf(out->body, sizeof(out->body),
                      "unsigned long lim_v = lim_run(); unsigned long trace = lim_v * 10UL + %uUL; ", step);
    }
    else
    {
        bn = snprintf(out->body, sizeof(out->body),
                      "unsigned long lim_v = lim_run(); unsigned long *lim_p = &lim_v; unsigned long trace = (*lim_p) * 10UL + %uUL; ", step);
    }
    return b.ok && bn > 0 && (size_t)bn < sizeof(out->body);
}

static inline bool gen_limit_write_files(const char* src_dir, uint32_t entry, uint32_t pos)
{
    bool ok = gen_batch_mkdir(src_dir);
    const uint32_t n = gen_limit_count_for(entry, pos);
    char path[4096];
    char text[128];
    if (ok && entry == 12)
    {
        for (uint32_t k = 1; ok && k <= n; k += 1)
        {
            const int pn = snprintf(path, sizeof(path), "%s/h%u.h", src_dir, k);
            const int tn = k < n ? snprintf(text, sizeof(text), "#include \"h%u.h\"\n", k + 1)
                                 : snprintf(text, sizeof(text), "enum { LIM_INC_VAL = 59 };\n");
            ok = pn > 0 && (size_t)pn < sizeof(path) && tn > 0 && (size_t)tn < sizeof(text) && gen_batch_write_file(path, text);
        }
    }
    else if (ok && entry == 29)
    {
        const int pn = snprintf(path, sizeof(path), "%s/lim_cli_inc.h", src_dir);
        ok = pn > 0 && (size_t)pn < sizeof(path) && gen_batch_write_file(path, "#ifndef LIM_CLI_INC_OK\n#define LIM_CLI_INC_OK 1\n#endif\n");
    }
    return ok;
}

static inline uint32_t gen_limit_flags_argv(uint32_t entry, uint32_t pos, const char* src_dir, char buf[260][64], char* out[320])
{
    const uint32_t n = gen_limit_count_for(entry, pos);
    uint32_t ac = 0;
    if (entry == 12)
    {
        out[ac++] = "-I";
        out[ac++] = (char*)src_dir;
    }
    else if (entry == 27)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            out[ac++] = "-I";
            out[ac++] = (char*)src_dir;
        }
    }
    else if (entry == 28)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            snprintf(buf[i], sizeof(buf[i]), "-ULIM_U%u", i);
            out[ac++] = buf[i];
        }
    }
    else if (entry == 29)
    {
        snprintf(buf[0], sizeof(buf[0]), "%s/lim_cli_inc.h", src_dir);
        for (uint32_t i = 0; i < n; i += 1)
        {
            out[ac++] = "-include";
            out[ac++] = buf[0];
        }
    }
    else if (entry == 30)
    {
        out[ac++] = "-MD";
        for (uint32_t i = 0; i < n; i += 1)
        {
            snprintf(buf[i], sizeof(buf[i]), "lim_t%u.o", i);
            out[ac++] = "-MT";
            out[ac++] = buf[i];
        }
    }
    else if (entry == 31)
    {
        for (uint32_t i = 0; i < n; i += 1)
        {
            snprintf(buf[i], sizeof(buf[i]), "-DLIM_D%u=1", i);
            out[ac++] = buf[i];
        }
    }
    return ac;
}

static inline uint32_t gen_limit_count_substr(const char* text, const char* needle)
{
    uint32_t count = 0;
    const size_t nlen = strlen(needle);
    for (const char* p = nlen > 0 ? strstr(text, needle) : NULL; p != NULL; p = strstr(p + nlen, needle))
    {
        count += 1;
    }
    return count;
}

static inline uint32_t gen_limit_count_macro_repeats(const char* text, const char* mname)
{
    uint32_t count = 0;
    char direct[32];
    snprintf(direct, sizeof(direct), "\n%s(k", mname);
    count += 64 * gen_limit_count_substr(text, "\nLIM_R64(k");
    count += 16 * gen_limit_count_substr(text, "\nLIM_R16(k");
    count += 8 * gen_limit_count_substr(text, "\nLIM_R8(k");
    count += 4 * gen_limit_count_substr(text, "\nLIM_R4(k");
    count += 2 * gen_limit_count_substr(text, "\nLIM_R2(k");
    count += gen_limit_count_substr(text, direct);
    return count;
}

static inline uint32_t gen_limit_measure_include_depth(const char* src_path, const char* inc_dir)
{
    uint32_t depth = 0;
    char cur_dir[4096] = ".";
    if (inc_dir != NULL && inc_dir[0] != '\0')
    {
        snprintf(cur_dir, sizeof(cur_dir), "%s", inc_dir);
    }
    else if (src_path != NULL)
    {
        const char* const slash = strrchr(src_path, '/');
        if (slash != NULL && (size_t)(slash - src_path) < sizeof(cur_dir))
        {
            memcpy(cur_dir, src_path, (size_t)(slash - src_path));
            cur_dir[slash - src_path] = '\0';
        }
    }
    char next_name[64] = "h1.h";
    bool more = true;
    while (more && depth < 256)
    {
        char hpath[4096];
        const int n = snprintf(hpath, sizeof(hpath), "%s/%s", cur_dir, next_name);
        size_t len = 0;
        unsigned char* const data = n > 0 && (size_t)n < sizeof(hpath) ? gen_batch_read_bytes(hpath, &len) : NULL;
        if (data == NULL)
        {
            more = false;
        }
        else
        {
            depth += 1;
            const char* const inc = strstr((const char*)data, "#include \"");
            const char* const q1 = inc != NULL ? inc + 10 : NULL;
            const char* const q2 = q1 != NULL ? strchr(q1, '"') : NULL;
            if (q2 != NULL && (size_t)(q2 - q1) < sizeof(next_name))
            {
                memcpy(next_name, q1, (size_t)(q2 - q1));
                next_name[q2 - q1] = '\0';
            }
            else
            {
                more = false;
            }
            free(data);
        }
    }
    return depth;
}

// Structural limit checker for self-test stand-in compilers. Counts real CLI flags, real header
// chains on disk, and real C constructs in SRC_PATH (never magic comments). Returns true iff the
// stand-in refuses compilation (writing the diagnostic to OUT_DIAG). Sets *OUT_WRAP_BRACE when
// limit-obo-wrap triggers a planted wrap at the exact brace-depth bound (253).
static inline bool gen_limit_standin_check(const char* fault_name, int argc, char* const* argv, const char* src_path, char* out_diag, size_t diag_cap, bool* out_wrap_brace)
{
    uint32_t cli_i = 0;
    uint32_t cli_u = 0;
    uint32_t cli_inc = 0;
    uint32_t cli_mt = 0;
    uint32_t cli_d = 0;
    const char* inc_dir = NULL;
    for (int i = 0; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-I") == 0 && i + 1 < argc)
        {
            cli_i += 1;
            if (inc_dir == NULL)
            {
                inc_dir = argv[i + 1];
            }
            i += 1;
        }
        else if (strncmp(a, "-I", 2) == 0 && a[2] != '\0')
        {
            cli_i += 1;
            if (inc_dir == NULL)
            {
                inc_dir = a + 2;
            }
        }
        else if (strcmp(a, "-U") == 0 && i + 1 < argc)
        {
            cli_u += 1;
            i += 1;
        }
        else if (strncmp(a, "-U", 2) == 0 && a[2] != '\0')
        {
            cli_u += 1;
        }
        else if (strcmp(a, "-include") == 0 && i + 1 < argc)
        {
            cli_inc += 1;
            i += 1;
        }
        else if (strcmp(a, "-MT") == 0 && i + 1 < argc)
        {
            cli_mt += 1;
            i += 1;
        }
        else if (strcmp(a, "-D") == 0 && i + 1 < argc)
        {
            if (strncmp(argv[i + 1], "HOW=", 4) != 0)
            {
                cli_d += 1;
            }
            i += 1;
        }
        else if (strncmp(a, "-D", 2) == 0 && a[2] != '\0' && strncmp(a, "-DHOW=", 6) != 0)
        {
            cli_d += 1;
        }
    }
    uint32_t hit_entry = GEN_LIMIT_COUNT;
    uint32_t hit_count = 0;
    if (cli_i > 1)
    {
        hit_entry = 27;
        hit_count = cli_i;
    }
    else if (cli_u > 0)
    {
        hit_entry = 28;
        hit_count = cli_u;
    }
    else if (cli_inc > 0)
    {
        hit_entry = 29;
        hit_count = cli_inc;
    }
    else if (cli_mt > 0)
    {
        hit_entry = 30;
        hit_count = cli_mt;
    }
    else if (cli_d > 0)
    {
        hit_entry = 31;
        hit_count = cli_d;
    }
    size_t src_len = 0;
    unsigned char* const raw = hit_entry == GEN_LIMIT_COUNT && src_path != NULL ? gen_batch_read_bytes(src_path, &src_len) : NULL;
    const char* const text = (const char*)raw;
    if (text != NULL)
    {
        const char* p = NULL;
        if ((p = strstr(text, "int lim_fn(")) != NULL)
        {
            hit_entry = 0;
            const char* const end = strchr(p, ')');
            for (const char* q = p; end != NULL && q < end; q += 1)
            {
                hit_count += *q == ',' ? 1 : 0;
            }
            hit_count += end != NULL ? 1 : 0;
        }
        else if ((p = strstr(text, "lim_vfn(")) != NULL && (p = strstr(p + 8, "lim_vfn(")) != NULL)
        {
            hit_entry = 1;
            const char* const end = strchr(p, ')');
            for (const char* q = p; end != NULL && q < end; q += 1)
            {
                hit_count += *q == ',' ? 1 : 0;
            }
            hit_count += end != NULL ? 1 : 0;
        }
        else if ((p = strstr(text, "#define LIM_M(")) != NULL)
        {
            hit_entry = 2;
            const char* const end = strchr(p, ')');
            for (const char* q = p; end != NULL && q < end; q += 1)
            {
                hit_count += *q == ',' ? 1 : 0;
            }
            hit_count += end != NULL ? 1 : 0;
        }
        else if ((p = strstr(text, "int lim_da[1]")) != NULL)
        {
            hit_entry = 3;
            const char* const end = strchr(p, ';');
            for (const char* q = p; end != NULL && q + 3 <= end; q += 1)
            {
                if (memcmp(q, "[1]", 3) == 0)
                {
                    hit_count += 1;
                }
            }
        }
        else if (strstr(text, "lim_dt") != NULL)
        {
            hit_entry = 4;
            hit_count = gen_limit_count_substr(text, "[1]");
        }
        else if ((p = strstr(text, "sizeof(int *")) != NULL)
        {
            hit_entry = 5;
            const char* const end = strstr(p, "const)");
            for (const char* q = p; end != NULL && q < end; q += 1)
            {
                hit_count += *q == '*' ? 1 : 0;
            }
        }
        else if ((p = strstr(text, "lim_dp")) != NULL)
        {
            hit_entry = 6;
            const char* q = p;
            while (q > text && q[-1] == '(')
            {
                hit_count += 1;
                q -= 1;
            }
        }
        else if (strstr(text, "struct lim_s0") != NULL)
        {
            hit_entry = 7;
            hit_count = 1 + gen_limit_count_substr(text, "struct { ");
        }
        else if ((p = strstr(text, "lim_pf(int a) { return ")) != NULL)
        {
            hit_entry = 8;
            const char* q = p + 23;
            while (*q == '(')
            {
                hit_count += 1;
                q += 1;
            }
        }
        else if ((p = strstr(text, "lim_bf(int a) { ")) != NULL)
        {
            hit_entry = 9;
            const char* const end = strstr(p, "a += 1;");
            for (const char* q = p + 16; end != NULL && q < end; q += 1)
            {
                hit_count += *q == '{' ? 1 : 0;
            }
        }
        else if (strstr(text, "lim_ef(int a)") != NULL)
        {
            hit_entry = 10;
            hit_count = gen_limit_count_substr(text, "a ? 1 : (");
        }
        else if (strstr(text, "#if 0\n#elif 1\n") != NULL)
        {
            hit_entry = 11;
            hit_count = gen_limit_count_substr(text, "#elif 1\n");
        }
        else if (strstr(text, "#include \"h1.h\"") != NULL)
        {
            hit_entry = 12;
            hit_count = gen_limit_measure_include_depth(src_path, inc_dir);
        }
        else if (strstr(text, "#pragma pack(push, 1)") != NULL)
        {
            hit_entry = 13;
            hit_count = gen_limit_count_substr(text, "#pragma pack(push, 1)");
        }
        else if (strstr(text, "#pragma GCC visibility push(default)") != NULL)
        {
            hit_entry = 14;
            hit_count = gen_limit_count_substr(text, "#pragma GCC visibility push(default)");
        }
        else if (strstr(text, "#pragma push_macro(\"LIM_PM\")") != NULL)
        {
            hit_entry = 15;
            hit_count = gen_limit_count_substr(text, "#pragma push_macro(\"LIM_PM\")");
        }
        else if (strstr(text, "#pragma weak lim_w") != NULL)
        {
            hit_entry = 16;
            hit_count = gen_limit_count_substr(text, "#pragma weak lim_w");
        }
        else if (strstr(text, "#define LIM_CI(") != NULL)
        {
            hit_entry = 17;
            hit_count = gen_limit_count_macro_repeats(text, "LIM_CI");
        }
        else if (strstr(text, "static int lim_es") != NULL)
        {
            hit_entry = 18;
            hit_count = gen_limit_count_substr(text, "static int lim_es");
        }
        else if (strstr(text, "#define LIM_SO(") != NULL)
        {
            hit_entry = 19;
            hit_count = 2 + gen_limit_count_macro_repeats(text, "LIM_SO");
        }
        else if ((p = strstr(text, "static _Alignas(")) != NULL)
        {
            hit_entry = 20;
            hit_count = (uint32_t)strtoul(p + sizeof("static _Alignas(") - 1, NULL, 10);
        }
        else if ((p = strstr(text, "lim_v __attribute__((vector_size(")) != NULL)
        {
            hit_entry = 21;
            hit_count = (uint32_t)strtoul(p + sizeof("lim_v __attribute__((vector_size(") - 1, NULL, 10);
        }
        else if (strstr(text, "struct lim_od") != NULL)
        {
            hit_entry = 22;
            hit_count = gen_limit_count_substr(text, "[i]");
        }
        else if (strstr(text, "lim_dr[3]") != NULL)
        {
            hit_entry = 23;
            hit_count = gen_limit_count_substr(text, "[0 ... 1]");
        }
        else if (strstr(text, "#define LIM_CU(") != NULL)
        {
            hit_entry = 24;
            hit_count = gen_limit_count_macro_repeats(text, "LIM_CU");
        }
        else if (strstr(text, "#define LIM_SA(") != NULL)
        {
            hit_entry = 25;
            hit_count = 2 + gen_limit_count_macro_repeats(text, "LIM_SA");
        }
        else if (strstr(text, "#define LIM_FA(") != NULL)
        {
            hit_entry = 26;
            hit_count = 2 + gen_limit_count_macro_repeats(text, "LIM_FA");
        }
    }
    free(raw);
    bool refused = false;
    if (out_wrap_brace != NULL)
    {
        *out_wrap_brace = false;
    }
    if (out_diag != NULL && diag_cap > 0)
    {
        out_diag[0] = '\0';
    }
    if (hit_entry < GEN_LIMIT_COUNT)
    {
        const GenLimitEntry* const e = &gen_limit_registry[hit_entry];
        uint32_t max_ok = e->at;
        const char* diag = e->diag;
        if (strcmp(fault_name, "limit-obo-tight") == 0 && hit_entry == 3)
        {
            max_ok = e->at - 1;
        }
        else if (strcmp(fault_name, "limit-obo-loose") == 0 && hit_entry == 0)
        {
            max_ok = e->at + 1;
        }
        else if (strcmp(fault_name, "limit-obo-cli") == 0 && hit_entry == 27)
        {
            max_ok = e->at + 1;
        }
        else if (strcmp(fault_name, "limit-obo-diag") == 0 && hit_entry == 11)
        {
            diag = "#endif without #if";
        }
        else if (strcmp(fault_name, "limit-obo-wrap") == 0 && hit_entry == 9 && hit_count == e->at && out_wrap_brace != NULL)
        {
            *out_wrap_brace = true;
        }
        if (hit_count > max_ok)
        {
            refused = true;
            if (out_diag != NULL && diag_cap > 0)
            {
                snprintf(out_diag, diag_cap, "error: %s", diag);
            }
        }
    }
    return refused;
}

// FNV-1a, including the terminating zero. The token and the text together pin both directions:
// a consistent reordering can pass a round trip while giving an old token a different program.
static inline uint64_t gen_replay_digest(uint64_t hash, const char* text)
{
    const uint64_t prime = UINT64_C(0x100000001b3);
    for (const char* p = text; *p != '\0'; p += 1)
    {
        hash = (hash ^ (uint8_t)*p) * prime;
    }
    return hash * prime;
}
