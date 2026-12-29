// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for sse_shift_q.c and sse_shift_q_main.c (#6832).
#pragma once

#include <emmintrin.h>

typedef long long SqV2di __attribute__((vector_size(16)));
typedef long SqV2l __attribute__((vector_size(16)));
typedef unsigned long long SqV2du __attribute__((vector_size(16)));
typedef int SqV4si __attribute__((vector_size(16)));
typedef unsigned int SqV4su __attribute__((vector_size(16)));
typedef char SqV16qi __attribute__((vector_size(16)));
typedef float SqV4sf __attribute__((vector_size(16)));
typedef double SqV2df __attribute__((vector_size(16)));

typedef struct SqFields SqFields;
struct SqFields
{
    unsigned u3 : 3;
    int s5 : 5;
    unsigned u9 : 9;
};

typedef struct SqTyped SqTyped;
struct SqTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long alignment;
};

extern const SqTyped sq_typed[];
extern const SqV2di sq_init_sll_0;
extern const SqV2di sq_init_sll_1;
extern const SqV2di sq_init_sll_4;
extern const SqV2di sq_init_sll_31;
extern const SqV2di sq_init_sll_32;
extern const SqV2di sq_init_sll_33;
extern const SqV2di sq_init_sll_63;
extern const SqV2di sq_init_sll_64;
extern const SqV2di sq_init_sll_65;
extern const SqV2di sq_init_sll_255;
extern const SqV2di sq_init_sll_256;
extern const SqV2di sq_init_sll_neg1;
extern const SqV2di sq_init_sll_intmin;
extern const SqV2di sq_init_sll_intmax;
extern const SqV2di sq_init_srl_0;
extern const SqV2di sq_init_srl_1;
extern const SqV2di sq_init_srl_4;
extern const SqV2di sq_init_srl_31;
extern const SqV2di sq_init_srl_32;
extern const SqV2di sq_init_srl_33;
extern const SqV2di sq_init_srl_63;
extern const SqV2di sq_init_srl_64;
extern const SqV2di sq_init_srl_65;
extern const SqV2di sq_init_srl_255;
extern const SqV2di sq_init_srl_256;
extern const SqV2di sq_init_srl_neg1;
extern const SqV2di sq_init_srl_intmin;
extern const SqV2di sq_init_srl_intmax;
extern const SqV2di sq_init_nested;
extern const __m128i sq_init_m128i;
extern const SqV2di sq_init_const_var;
extern const SqV2di sq_init_trunc_cnt;
extern const SqV2di sq_init_trunc_32;
extern const SqV2di sq_init_trunc_64;
extern const SqV2di sq_init_complex_cnt;
extern const SqV2di sq_init_vec_arith;
extern const SqV2di sq_init_vec_xor;
extern const SqV2di sq_init_v4sf;
extern const SqV2di sq_init_v4sf_arith;
extern const SqV2di sq_init_v2df;
extern const SqV2di sq_init_v16qi;
extern const SqV2di sq_init_v4su;
extern const SqV2di sq_init_v2du;
extern const SqV2di sq_init_i128;
extern const SqV2di sq_init_post_arith;
extern const SqV2di sq_init_const_field;
extern const SqV2di sq_init_const_union;

extern SqV2di sq_local_static(void);
extern SqV2di sq_repro(SqV2di x, int n);
extern SqV2di sq_builtin_sll(SqV2di a, int c);
extern SqV2di sq_builtin_srl(SqV2di a, int c);
extern __m128i sq_wrap_sll(__m128i a, int c);
extern __m128i sq_wrap_srl(__m128i a, int c);
extern __m128i sq_wrap_sll_imm4(__m128i a);
extern __m128i sq_wrap_srl_imm32(__m128i a);
extern __m128i sq_wrap_sll_imm64(__m128i a);
extern __m128i sq_wrap_srl_imm256(__m128i a);
extern __m128i sq_wrap_sll_imm_neg1(__m128i a);
extern void sq_imm_builtin_all(SqV2di a, SqV2di* out);
extern void sq_imm_wrap_all(__m128i a, __m128i* out);
extern SqV2di sq_vec_conv(SqV2du u2, __m128i m, SqV4si i4, SqV16qi b16, SqV4sf f4, SqV2df d2, int c);
extern SqV2di sq_count_conv(
    SqV2di a, signed char sc, short ss, unsigned u, long sl, long long sll, unsigned long long ull, _Bool b, unsigned seed, const SqFields* f);
extern void sq_eval_once(
    SqV2di a, int c, SqV2di* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SqV2di* out);
extern unsigned long sq_uneval_once(SqV2di* vec_state, unsigned* calls);
extern __m128i sq_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c);
extern SqV2di sq_deep(SqV2di a, SqV2di b, int c0, int c1, int c2);
