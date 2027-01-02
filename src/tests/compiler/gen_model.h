// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_gen's first shared rows (#5715, G2). A scalar object or a read through a pointer crosses a function
// boundary. The three tools observe the same choices differently: predicted value, ABI and conversion.
#pragma once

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

#define BUSTER_GEN_ABI_TYPE(id, expr, spelling, width, sign, promotion, use, leaf, arith, tag) { GEN_T_##id, leaf, spelling, #tag },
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
