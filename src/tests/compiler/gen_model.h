// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The shared rows of wf_gen, wf_calls and wf_sema (#5715, G2). abi-v1 sends a scalar across a
// function boundary. scope-v1 sends a record of the bindings read inside and after a statement.
// pp-v1 exercises C17 macro rescanning, token pasting and stringification across the same forms.
// batch-v1 checks object-byte and value isolation after another unit with different macros,
// headers or flags in the same mode.
#pragma once

#include <errno.h>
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
