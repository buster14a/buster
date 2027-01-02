// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_gen's first shared rows (#5715, G2). A scalar object or a read through a pointer crosses a function
// boundary. The three tools observe the same choices differently: predicted value, ABI and conversion.
#pragma once

#include "../../buster/base.h"

// These numbers are on expr's tape and in the id<N> functions in gen_prelude. The bit-fields are never
// parameter types. Plain char (in init, calls and sema) is distinct from GEN_T_CHAR, which is signed char.
typedef enum GenType GenType;
enum GenType
{
    GEN_T_INT,
    GEN_T_LONG,
    GEN_T_UNSIGNED,
    GEN_T_ULONG,
    GEN_T_CHAR,
    GEN_T_UCHAR,
    GEN_T_SHORT,
    GEN_T_USHORT,
    GEN_T_BOOL,
    GEN_T_FLOAT,
    GEN_T_DOUBLE,
    GEN_T_COUNT,
    GEN_T_BITS = GEN_T_COUNT,
    GEN_T_UBITS,
    GEN_T_INT128,
    GEN_T_UINT128,
    GEN_T_LDOUBLE,
};

// The rows are in abi-v1 tape order. Expand them into each tool's existing tables, preserving their
// different orders. Width is the expression model's, including x87 storage. Promotion and use are
// CallsLeaf's. The last three columns identify the G1 leaf, the arith row and convert.h's type.
#define BUSTER_GEN_ABI_TYPES(X)                                                        \
    X(INT,      "int",                32, true,  NULL,     'i',  0,  6, i)             \
    X(LONG,     "long",               64, true,  NULL,     'i',  2,  8, l)             \
    X(UNSIGNED, "unsigned",           32, false, NULL,     'i', 10,  7, u)             \
    X(ULONG,    "unsigned long",      64, false, NULL,     'i', 11,  9, ul)            \
    X(CHAR,     "signed char",         8, true,  "int",    'i',  6,  2, sc)            \
    X(UCHAR,    "unsigned char",       8, false, "int",    'i',  7,  3, uc)            \
    X(SHORT,    "short",              16, true,  "int",    'i',  8,  4, s)             \
    X(USHORT,   "unsigned short",     16, false, "int",    'i',  9,  5, us)            \
    X(BOOL,     "_Bool",               1, false, "int",    'b',  4,  0, b)             \
    X(FLOAT,    "float",              32, true,  "double",  0,   3, 14, f)             \
    X(DOUBLE,   "double",             64, true,  NULL,      0,   1, 15, d)             \
    X(INT128,   "__int128",          128, true,  NULL,      0,  17, 12, x)             \
    X(UINT128,  "unsigned __int128", 128, false, NULL,      0,  18, 13, ux)            \
    X(LDOUBLE,  "long double",       128, true,  NULL,     'l', 16, 16, ld)

// gen_make_variable's storage, calls_put_give's choice and the convert and into matrices' operand.
#define BUSTER_GEN_ABI_FORMS(X)   \
    X(OBJECT,   1, 0, "g_##s")    \
    X(INDIRECT, 2, 1, "*p_##s")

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
};

typedef struct GenAbiPlace GenAbiPlace;
struct GenAbiPlace
{
    uint8_t context;
    uint8_t slot;
    const char* column;
};

#define BUSTER_GEN_ABI_TYPE(id, spelling, width, sign, promotion, use, leaf, arith, tag) { GEN_T_##id, leaf, spelling, #tag },
#define BUSTER_GEN_ABI_FORM(id, storage, give, operand) { storage, give, operand },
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

// A cycle visits every triple. Only seeding uses the case number. Replay and shrinking use the tape.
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
