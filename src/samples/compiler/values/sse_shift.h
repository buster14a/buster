// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for sse_shift.c and sse_shift_main.c (#6787).
#pragma once

#include <emmintrin.h>

typedef int SsV4si __attribute__((vector_size(16)));
typedef unsigned int SsV4su __attribute__((vector_size(16)));
typedef long long SsV2di __attribute__((vector_size(16)));
typedef char SsV16qi __attribute__((vector_size(16)));
typedef float SsV4sf __attribute__((vector_size(16)));
typedef double SsV2df __attribute__((vector_size(16)));

typedef struct SsFields SsFields;
struct SsFields
{
    unsigned u3 : 3;
    int s5 : 5;
    unsigned u9 : 9;
};

typedef struct SsTyped SsTyped;
struct SsTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long alignment;
};

extern const SsTyped ss_typed[];
extern const SsV4si ss_init_sll_0;
extern const SsV4si ss_init_sll_2;
extern const SsV4si ss_init_sll_31;
extern const SsV4si ss_init_sll_32;
extern const SsV4si ss_init_sll_255;
extern const SsV4si ss_init_sll_256;
extern const SsV4si ss_init_sll_neg1;
extern const SsV4si ss_init_srl_1;
extern const SsV4si ss_init_srl_31;
extern const SsV4si ss_init_srl_32;
extern const SsV4si ss_init_srl_256;
extern const SsV4si ss_init_srl_neg1;
extern const SsV4si ss_init_sra_1;
extern const SsV4si ss_init_sra_31;
extern const SsV4si ss_init_sra_32;
extern const SsV4si ss_init_sra_255;
extern const SsV4si ss_init_sra_256;
extern const SsV4si ss_init_sra_neg1;
extern const SsV4si ss_init_nested;
extern const __m128i ss_init_m128i;
extern const SsV4si ss_init_const_var;
extern const SsV4si ss_init_vec_arith;
extern const SsV4si ss_init_vec_xor;
extern const SsV4si ss_init_v4sf;
extern const SsV4si ss_init_v4sf_arith;
extern const SsV4si ss_init_v2df;
extern const SsV4si ss_init_v16qi;
extern const SsV4si ss_init_v4su;
extern const SsV4si ss_init_i128;
extern const SsV4si ss_init_post_arith;
extern const SsV4si ss_init_const_field;
extern const SsV4si ss_init_const_union;

extern SsV4si ss_local_static(void);
extern SsV4si ss_builtin_sll(SsV4si a, int c);
extern SsV4si ss_builtin_srl(SsV4si a, int c);
extern SsV4si ss_builtin_sra(SsV4si a, int c);
extern __m128i ss_wrap_sll(__m128i a, int c);
extern __m128i ss_wrap_srl(__m128i a, int c);
extern __m128i ss_wrap_sra(__m128i a, int c);
extern __m128i ss_wrap_sll_imm2(__m128i a);
extern __m128i ss_wrap_srl_imm256(__m128i a);
extern __m128i ss_wrap_sra_imm_neg1(__m128i a);
extern void ss_imm_builtin_all(SsV4si a, SsV4si* out);
extern void ss_imm_wrap_all(__m128i a, __m128i* out);
extern SsV4si ss_vec_conv(SsV4su u4, __m128i m, SsV16qi b16, SsV4sf f4, SsV2df d2, int c);
extern SsV4si ss_count_conv(
    SsV4si a, signed char sc, short ss, unsigned u, long sl, long long sll, unsigned long long ull, _Bool b, unsigned seed, const SsFields* f);
extern void ss_eval_once(
    SsV4si a, int c, SsV4si* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SsV4si* out);
extern unsigned long ss_uneval_once(SsV4si* vec_state, unsigned* calls);
extern __m128i ss_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c);
extern SsV4si ss_deep(SsV4si a, SsV4si b, int c0, int c1, int c2);
