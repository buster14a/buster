// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The shared rows of wf_gen, wf_calls and wf_sema (#5715, G2). abi-v1 sends a scalar across a
// function boundary. scope-v1 sends a record of the bindings read inside and after a statement.
#pragma once

#include <stdio.h>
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
