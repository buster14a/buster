// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for sse_shift_w.c and sse_shift_w_main.c (#6846).
#pragma once

#include <emmintrin.h>

typedef short SwV8hi __attribute__((vector_size(16)));
typedef unsigned short SwV8hu __attribute__((vector_size(16)));
typedef int SwV4si __attribute__((vector_size(16)));
typedef unsigned int SwV4su __attribute__((vector_size(16)));
typedef long long SwV2di __attribute__((vector_size(16)));
typedef char SwV16qi __attribute__((vector_size(16)));
typedef float SwV4sf __attribute__((vector_size(16)));
typedef double SwV2df __attribute__((vector_size(16)));

typedef struct SwFields SwFields;
struct SwFields
{
    unsigned u3 : 3;
    int s5 : 5;
    unsigned u9 : 9;
};

typedef struct SwTyped SwTyped;
struct SwTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long alignment;
};

extern const SwTyped sw_typed[];
extern const SwV8hi sw_init_sll_0;
extern const SwV8hi sw_init_sll_1;
extern const SwV8hi sw_init_sll_7;
extern const SwV8hi sw_init_sll_15;
extern const SwV8hi sw_init_sll_16;
extern const SwV8hi sw_init_sll_17;
extern const SwV8hi sw_init_sll_255;
extern const SwV8hi sw_init_sll_256;
extern const SwV8hi sw_init_sll_neg1;
extern const SwV8hi sw_init_sll_intmin;
extern const SwV8hi sw_init_sll_intmax;
extern const SwV8hi sw_init_srl_0;
extern const SwV8hi sw_init_srl_1;
extern const SwV8hi sw_init_srl_7;
extern const SwV8hi sw_init_srl_15;
extern const SwV8hi sw_init_srl_16;
extern const SwV8hi sw_init_srl_17;
extern const SwV8hi sw_init_srl_255;
extern const SwV8hi sw_init_srl_256;
extern const SwV8hi sw_init_srl_neg1;
extern const SwV8hi sw_init_srl_intmin;
extern const SwV8hi sw_init_srl_intmax;
extern const SwV8hi sw_init_sra_0;
extern const SwV8hi sw_init_sra_1;
extern const SwV8hi sw_init_sra_7;
extern const SwV8hi sw_init_sra_15;
extern const SwV8hi sw_init_sra_16;
extern const SwV8hi sw_init_sra_17;
extern const SwV8hi sw_init_sra_255;
extern const SwV8hi sw_init_sra_256;
extern const SwV8hi sw_init_sra_neg1;
extern const SwV8hi sw_init_sra_intmin;
extern const SwV8hi sw_init_sra_intmax;
extern const SwV8hi sw_init_nested;
extern const __m128i sw_init_m128i;
extern const SwV8hi sw_init_const_var;
extern const SwV8hi sw_init_trunc_cnt;
extern const SwV8hi sw_init_trunc_16;
extern const SwV8hi sw_init_trunc_neg1;
extern const SwV8hi sw_init_complex_cnt;
extern const SwV8hi sw_init_vec_arith;
extern const SwV8hi sw_init_vec_xor;
extern const SwV8hi sw_init_v4sf;
extern const SwV8hi sw_init_v4sf_arith;
extern const SwV8hi sw_init_v2df;
extern const SwV8hi sw_init_v16qi;
extern const SwV8hi sw_init_v8hu;
extern const SwV8hi sw_init_v4su;
extern const SwV8hi sw_init_i128;
extern const SwV8hi sw_init_post_arith;
extern const SwV8hi sw_init_const_field;
extern const SwV8hi sw_init_const_union;

extern SwV8hi sw_local_static(void);
extern __m128i sw_repro(__m128i x, int n);
extern SwV8hi sw_builtin_sll(SwV8hi a, int c);
extern SwV8hi sw_builtin_srl(SwV8hi a, int c);
extern SwV8hi sw_builtin_sra(SwV8hi a, int c);
extern __m128i sw_wrap_sll(__m128i a, int c);
extern __m128i sw_wrap_srl(__m128i a, int c);
extern __m128i sw_wrap_sra(__m128i a, int c);
extern __m128i sw_wrap_sll_imm7(__m128i a);
extern __m128i sw_wrap_srl_imm16(__m128i a);
extern __m128i sw_wrap_sra_imm256(__m128i a);
extern __m128i sw_wrap_sra_imm_neg1(__m128i a);
extern void sw_imm_builtin_all(SwV8hi a, SwV8hi* out);
extern void sw_imm_wrap_all(__m128i a, __m128i* out);
extern SwV8hi sw_vec_conv(SwV8hu u8, __m128i m, SwV4si i4, SwV16qi b16, SwV4sf f4, SwV2df d2, int c);
extern SwV8hi sw_count_conv(
    SwV8hi a, signed char sc, unsigned char uc, short ss, unsigned short us, unsigned u, long sl, long long sll, unsigned long long ull,
    _Bool b, unsigned seed, const SwFields* f);
extern void sw_eval_once(
    SwV8hi a, int c, SwV8hi* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SwV8hi* out);
extern unsigned long sw_uneval_once(SwV8hi* vec_state, unsigned* calls);
extern __m128i sw_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c);
extern SwV8hi sw_deep(SwV8hi a, SwV8hi b, int c0, int c1, int c2);
