// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_gen's first shared rows (#5715, G2). A scalar object or a read through a pointer crosses a function
// boundary. The three tools observe the same choices differently: predicted value, ABI and conversion.
#pragma once

#include "../../buster/base.h"

// Keep the order of abi-v1's tape separate from the existing choice numbers. The last two columns are the
// scalar slot in wf_calls and the row in wf_sema's arith matrix. Holes belong to types outside this slice,
// e.g. plain char is neither signed char nor unsigned char. Width is the model's, including x87 storage.
//                         type       spelling               bits signed promotion use  leaf arith
#define BUSTER_GEN_ABI_TYPES(X)                                                                     \
    X(INT,     "int",                 32, true,  NULL,     'i',  0,  6)                              \
    X(LONG,    "long",                64, true,  NULL,     'i',  2,  8)                              \
    X(UNSIGNED,"unsigned",            32, false, NULL,     'i', 10,  7)                              \
    X(ULONG,   "unsigned long",       64, false, NULL,     'i', 11,  9)                              \
    X(CHAR,    "signed char",          8, true,  "int",    'i',  6,  2)                              \
    X(UCHAR,   "unsigned char",        8, false, "int",    'i',  7,  3)                              \
    X(SHORT,   "short",               16, true,  "int",    'i',  8,  4)                              \
    X(USHORT,  "unsigned short",      16, false, "int",    'i',  9,  5)                              \
    X(BOOL,    "_Bool",                1, false, "int",    'b',  4,  0)                              \
    X(FLOAT,   "float",               32, true,  "double",  0,   3, 14)                              \
    X(DOUBLE,  "double",              64, true,  NULL,      0,   1, 15)                              \
    X(INT128,  "__int128",           128, true,  NULL,      0,  17, 12)                              \
    X(UINT128, "unsigned __int128",  128, false, NULL,      0,  18, 13)                              \
    X(LDOUBLE, "long double",        128, true,  NULL,     'l', 16, 16)

// Columns after the key: gen_variable's storage, calls_put_give's choice, sema_convert_rows' operand.
#define BUSTER_GEN_ABI_FORMS(X)                \
    X(OBJECT,   1, 0, "g_##s")                 \
    X(INDIRECT, 2, 1, "*p_##s")

// gen_expression's context, the parameter slot in a one-value signature (0 is the result), and the
// column of the convert matrix. The order here is also the order of these two columns in that matrix.
#define BUSTER_GEN_ABI_PLACES(X)              \
    X(ARGUMENT, 3, 1, "argument")             \
    X(RETURNED, 2, 0, "returned")

// One cycle visits the entire product. Give the three choices to the tape, so replay and shrinking
// need neither the case number nor the seed used to draw the rest of the context.
#define BUSTER_GEN_ABI_COUNT(...) + 1
enum
{
    GEN_ABI_TYPES = 0 BUSTER_GEN_ABI_TYPES(BUSTER_GEN_ABI_COUNT),
    GEN_ABI_FORMS = 0 BUSTER_GEN_ABI_FORMS(BUSTER_GEN_ABI_COUNT),
    GEN_ABI_PLACES = 0 BUSTER_GEN_ABI_PLACES(BUSTER_GEN_ABI_COUNT),
    GEN_ABI_CASES = GEN_ABI_TYPES * GEN_ABI_FORMS * GEN_ABI_PLACES,
};
#undef BUSTER_GEN_ABI_COUNT

typedef struct GenAbiCase GenAbiCase;
struct GenAbiCase
{
    uint8_t type;
    uint8_t form;
    uint8_t place;
};

static inline GenAbiCase gen_abi_case(uint32_t number)
{
    const uint32_t index = (number - 1) % GEN_ABI_CASES;
    return (GenAbiCase){
        .type = index % GEN_ABI_TYPES,
        .form = index / GEN_ABI_TYPES % GEN_ABI_FORMS,
        .place = index / (GEN_ABI_TYPES * GEN_ABI_FORMS),
    };
}
