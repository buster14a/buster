// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for sse_count_v.c and sse_count_v_main.c (#6847).
#pragma once

#include <emmintrin.h>

typedef short ScvV8hi __attribute__((vector_size(16)));
typedef unsigned short ScvV8hu __attribute__((vector_size(16)));
typedef int ScvV4si __attribute__((vector_size(16)));
typedef unsigned int ScvV4su __attribute__((vector_size(16)));
typedef long long ScvV2di __attribute__((vector_size(16)));
typedef long ScvV2l __attribute__((vector_size(16)));
typedef unsigned long long ScvV2du __attribute__((vector_size(16)));
typedef char ScvV16qi __attribute__((vector_size(16)));
typedef float ScvV4sf __attribute__((vector_size(16)));
typedef double ScvV2df __attribute__((vector_size(16)));

typedef struct ScvTyped ScvTyped;
struct ScvTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long alignment;
};

typedef struct ScvInitPack ScvInitPack;
struct ScvInitPack
{
    ScvV8hi w;
    ScvV4si d;
    ScvV2di q;
};

extern const ScvTyped scv_typed[];

extern const ScvV8hi scv_init_sllw_0;
extern const ScvV8hi scv_init_sllw_1;
extern const ScvV8hi scv_init_sllw_7;
extern const ScvV8hi scv_init_sllw_15;
extern const ScvV8hi scv_init_sllw_16;
extern const ScvV8hi scv_init_sllw_hi_ignored;
extern const ScvV8hi scv_init_sllw_word1_nz;
extern const ScvV8hi scv_init_sllw_over32;
extern const ScvV8hi scv_init_sllw_max;

extern const ScvV8hi scv_init_srlw_0;
extern const ScvV8hi scv_init_srlw_1;
extern const ScvV8hi scv_init_srlw_15;
extern const ScvV8hi scv_init_srlw_16;
extern const ScvV8hi scv_init_srlw_hi_ignored;
extern const ScvV8hi scv_init_srlw_over32;

extern const ScvV8hi scv_init_sraw_0;
extern const ScvV8hi scv_init_sraw_1;
extern const ScvV8hi scv_init_sraw_15;
extern const ScvV8hi scv_init_sraw_16;
extern const ScvV8hi scv_init_sraw_hi_ignored;
extern const ScvV8hi scv_init_sraw_word1_nz;
extern const ScvV8hi scv_init_sraw_over32;
extern const ScvV8hi scv_init_sraw_max;

extern const ScvV4si scv_init_slld_0;
extern const ScvV4si scv_init_slld_1;
extern const ScvV4si scv_init_slld_31;
extern const ScvV4si scv_init_slld_32;
extern const ScvV4si scv_init_slld_hi_ignored;
extern const ScvV4si scv_init_slld_over32;

extern const ScvV4si scv_init_srld_0;
extern const ScvV4si scv_init_srld_1;
extern const ScvV4si scv_init_srld_31;
extern const ScvV4si scv_init_srld_32;
extern const ScvV4si scv_init_srld_over32;

extern const ScvV4si scv_init_srad_0;
extern const ScvV4si scv_init_srad_1;
extern const ScvV4si scv_init_srad_31;
extern const ScvV4si scv_init_srad_32;
extern const ScvV4si scv_init_srad_hi_ignored;
extern const ScvV4si scv_init_srad_over32;
extern const ScvV4si scv_init_srad_sign64;

extern const ScvV2di scv_init_sllq_0;
extern const ScvV2di scv_init_sllq_1;
extern const ScvV2di scv_init_sllq_31;
extern const ScvV2di scv_init_sllq_32;
extern const ScvV2di scv_init_sllq_63;
extern const ScvV2di scv_init_sllq_64;
extern const ScvV2di scv_init_sllq_255;
extern const ScvV2di scv_init_sllq_256;
extern const ScvV2di scv_init_sllq_hi_ignored;
extern const ScvV2di scv_init_sllq_over32;
extern const ScvV2di scv_init_sllq_max;

extern const ScvV2di scv_init_srlq_0;
extern const ScvV2di scv_init_srlq_1;
extern const ScvV2di scv_init_srlq_32;
extern const ScvV2di scv_init_srlq_63;
extern const ScvV2di scv_init_srlq_64;
extern const ScvV2di scv_init_srlq_hi_ignored;
extern const ScvV2di scv_init_srlq_over32;
extern const ScvV2di scv_init_srlq_sign64;

extern const ScvV8hi scv_init_nested_w;
extern const ScvV4si scv_init_nested_d;
extern const ScvV2di scv_init_nested_q;
extern const __m128i scv_init_m128i_w;
extern const __m128i scv_init_m128i_d;
extern const __m128i scv_init_m128i_q;
extern const ScvV8hi scv_init_const_var;
extern const ScvV4si scv_init_vec_arith;
extern const ScvV2di scv_init_cnt_arith;
extern const ScvV8hi scv_init_v4sf;
extern const ScvV4si scv_init_v2df;
extern const ScvV2di scv_init_v16qi;
extern const ScvV8hi scv_init_i128;
extern const ScvV4si scv_init_post_arith;
extern const ScvV2di scv_init_const_field;
extern const ScvV8hi scv_init_const_union;
extern const ScvInitPack scv_init_pack;
extern const ScvV8hi scv_init_arr[2];

extern ScvV2di scv_local_static(void);

extern ScvV8hi scv_psllw(ScvV8hi a, ScvV8hi c);
extern ScvV8hi scv_psrlw(ScvV8hi a, ScvV8hi c);
extern ScvV8hi scv_psraw(ScvV8hi a, ScvV8hi c);
extern ScvV4si scv_pslld(ScvV4si a, ScvV4si c);
extern ScvV4si scv_psrld(ScvV4si a, ScvV4si c);
extern ScvV4si scv_psrad(ScvV4si a, ScvV4si c);
extern ScvV2di scv_psllq(ScvV2di a, ScvV2di c);
extern ScvV2di scv_psrlq(ScvV2di a, ScvV2di c);

extern __m128i scv_wrap_sllw(__m128i a, __m128i c);
extern __m128i scv_wrap_srlw(__m128i a, __m128i c);
extern __m128i scv_wrap_sraw(__m128i a, __m128i c);
extern __m128i scv_wrap_slld(__m128i a, __m128i c);
extern __m128i scv_wrap_srld(__m128i a, __m128i c);
extern __m128i scv_wrap_srad(__m128i a, __m128i c);
extern __m128i scv_wrap_sllq(__m128i a, __m128i c);
extern __m128i scv_wrap_srlq(__m128i a, __m128i c);

extern void scv_const_w(__m128i a, __m128i* out);
extern void scv_const_d(__m128i a, __m128i* out);
extern void scv_const_q(__m128i a, __m128i* out);

extern ScvV8hi scv_conv_w(ScvV8hu u8, __m128i m, ScvV16qi b16, ScvV4sf f4, ScvV2df d2, ScvV2du cnt);
extern ScvV4si scv_conv_d(ScvV4su u4, __m128i m, ScvV8hi w8, ScvV4sf f4, ScvV2df d2, ScvV16qi cnt);
extern ScvV2di scv_conv_q(ScvV2du u2, __m128i m, ScvV4si i4, ScvV4sf f4, ScvV2df d2, ScvV8hu cnt);
extern __m128i scv_self_shift(__m128i x);

extern void scv_eval_once_w(
    ScvV8hi a, ScvV8hi c, ScvV8hi* vec_state, ScvV8hi* cnt_state, volatile ScvV8hi* vval, volatile ScvV8hi* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV8hi* out);
extern void scv_eval_once_d(
    ScvV4si a, ScvV4si c, ScvV4si* vec_state, ScvV4si* cnt_state, volatile ScvV4si* vval, volatile ScvV4si* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV4si* out);
extern void scv_eval_once_q(
    ScvV2di a, ScvV2di c, ScvV2di* vec_state, ScvV2di* cnt_state, volatile ScvV2di* vval, volatile ScvV2di* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV2di* out);
extern unsigned scv_eval_once_both(__m128i a, __m128i c, __m128i* out);
extern unsigned long scv_uneval_once(ScvV2di* vec_state, unsigned* calls);

extern __m128i scv_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, __m128i c);
extern __m128i scv_deep(__m128i a, __m128i b, __m128i c0, __m128i c1, __m128i c2);
