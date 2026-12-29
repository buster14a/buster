// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for sse2_madd.c and sse2_madd_main.c (#6864).
#pragma once

#include <emmintrin.h>
#include <stdint.h>

typedef short SmH8 __attribute__((vector_size(16)));
typedef int SmI4 __attribute__((vector_size(16)));
typedef char SmB16 __attribute__((vector_size(16)));

typedef struct SmPair SmPair;
struct SmPair
{
    uint32_t tag;
    __m128i lhs;
    uint32_t mid;
    __m128i rhs;
};

extern const SmI4 sm_const_basic;
extern const SmI4 sm_const_min_wrap;
extern const SmI4 sm_const_from_vars;
extern const __m128i sm_const_m128i;

extern __m128i sm_reg_header(__m128i a, __m128i b);
extern SmI4 sm_reg_builtin(SmH8 a, SmH8 b);
extern SmI4 sm_reg_lax(__m128i a, SmB16 b);
extern __m128i sm_reg_same(__m128i a);
extern __m128i sm_reg_live(__m128i a, __m128i b, __m128i* out_a, __m128i* out_b);
extern __m128i sm_reg_right_dies(__m128i a, __m128i b);
extern void sm_mem_ptr(const __m128i* a, const __m128i* b, __m128i* out);
extern void sm_mem_unaligned(const void* a, const void* b, void* out);
extern void sm_mem_volatile(const volatile SmH8* a, const volatile SmH8* b, volatile SmI4* out);
extern __m128i sm_mem_struct(const SmPair* p);
extern __m128i sm_ordinary_wrapper(__m128i a, __m128i b);
extern __m128i sm_call_ordinary(__m128i a, __m128i b, __m128i c);
extern __m128i sm_single_eval_header(const __m128i* pa, const __m128i* pb, int* counts);
extern SmI4 sm_single_eval_builtin(const SmH8* pa, const SmH8* pb, int* counts);
extern __m128i sm_single_eval_ptr(const __m128i** pa, const __m128i** pb);
extern __m128i sm_loop_accum(const __m128i* a, const __m128i* b, int n);
extern SmI4 sm_static_local(void);
extern int sm_feature_queries(void);
