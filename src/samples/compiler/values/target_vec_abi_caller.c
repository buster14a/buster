// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Caller side of the per-function target(...) wide vector ABI fixture (#6793).

#include <stdio.h>
#include "target_vec_abi.h"

static long sum_i64_4_p(const TvaI64_4* vp)
{
    TvaI64_4 v = *vp;
    return (long)(v[0] * 3 + v[1] * 5 + v[2] * 7 + v[3] * 11);
}

static long sum_i64_8_p(const TvaI64_8* vp)
{
    TvaI64_8 v = *vp;
    long s = 0;
    for (int i = 0; i < 8; i += 1)
    {
        s += (long)(v[i] * (i + 3));
    }
    return s;
}

static long sum_i32_8_p(const TvaI32_8* vp)
{
    TvaI32_8 v = *vp;
    long s = 0;
    for (int i = 0; i < 8; i += 1)
    {
        s += (long)v[i] * (i + 1);
    }
    return s;
}

static long sum_u8_32_p(const TvaU8_32* vp)
{
    TvaU8_32 v = *vp;
    long s = 0;
    for (int i = 0; i < 32; i += 1)
    {
        s += (long)v[i] * (i + 1);
    }
    return s;
}

static long sum_u8_64_p(const TvaU8_64* vp)
{
    TvaU8_64 v = *vp;
    long s = 0;
    for (int i = 0; i < 64; i += 1)
    {
        s += (long)v[i] * (i + 1);
    }
    return s;
}

static long sum_i16_16_p(const TvaI16_16* vp)
{
    TvaI16_16 v = *vp;
    long s = 0;
    for (int i = 0; i < 16; i += 1)
    {
        s += (long)v[i] * (i + 1);
    }
    return s;
}

static long sum_f64_4_p(const TvaF64_4* vp)
{
    TvaF64_4 v = *vp;
    return (long)(v[0] * 10.0 + v[1] * 20.0 + v[2] * 30.0 + v[3] * 40.0);
}

static long sum_f32_8_p(const TvaF32_8* vp)
{
    TvaF32_8 v = *vp;
    double s = 0.0;
    for (int i = 0; i < 8; i += 1)
    {
        s += (double)v[i] * (double)(i + 1);
    }
    return (long)s;
}

static long sum_f64_8_p(const TvaF64_8* vp)
{
    TvaF64_8 v = *vp;
    double s = 0.0;
    for (int i = 0; i < 8; i += 1)
    {
        s += v[i] * (double)(i + 1);
    }
    return (long)s;
}

#define sum_i64_4(e) ({ TvaI64_4 _v = (e); sum_i64_4_p(&_v); })
#define sum_i64_8(e) ({ TvaI64_8 _v = (e); sum_i64_8_p(&_v); })
#define sum_i32_8(e) ({ TvaI32_8 _v = (e); sum_i32_8_p(&_v); })
#define sum_u8_32(e) ({ TvaU8_32 _v = (e); sum_u8_32_p(&_v); })
#define sum_u8_64(e) ({ TvaU8_64 _v = (e); sum_u8_64_p(&_v); })
#define sum_i16_16(e) ({ TvaI16_16 _v = (e); sum_i16_16_p(&_v); })
#define sum_f64_4(e) ({ TvaF64_4 _v = (e); sum_f64_4_p(&_v); })
#define sum_f32_8(e) ({ TvaF32_8 _v = (e); sum_f32_8_p(&_v); })
#define sum_f64_8(e) ({ TvaF64_8 _v = (e); sum_f64_8_p(&_v); })

static inline __attribute__((always_inline, target("avx2"))) TvaI64_4 tva_ai_early_4(long a, long b)
{
    if (a < 0)
    {
        return (TvaI64_4){ -a, -b, a + b, b - a };
    }
    return (TvaI64_4){ a + 9, b + 13, a * 2, b * 3 };
}

static inline __attribute__((always_inline, target("avx2"))) TvaI64_4 tva_ai_call_fp4(TvaFn4 fp, long a, long b)
{
    return fp(a, b);
}

static inline __attribute__((always_inline, target("avx512f"))) TvaI64_8 tva_ai_early_8(long a, long b)
{
    if (a < 0)
    {
        return (TvaI64_8){ -a, -b, 1, 2, 3, 4, 5, 6 };
    }
    return (TvaI64_8){ a, b, a + 2, b + 3, a + 4, b + 5, a + 6, b + 7 };
}

static inline __attribute__((always_inline, target("avx512f"))) TvaI64_8 tva_ai_call_fp8(TvaFn8 fp, long a, long b)
{
    return fp(a, b);
}

// Redeclaration where target("avx2") is added only on the local definition.
static TvaI64_4 tva_def_only_avx2(long a, long b);
__attribute__((target("avx2"))) static TvaI64_4 tva_def_only_avx2(long a, long b)
{
    return (TvaI64_4){ a + 41, b + 43, a + 47, b + 53 };
}

__attribute__((target("avx2"))) static long run_avx2_direct(void)
{
    long acc = 0;
    acc += sum_i64_4(tva_avx_i64(7, 13));
    acc += sum_i32_8(tva_avx2_i32(3, 5));
    acc += sum_f64_4(tva_fma_f64(2.5, 4.5));
    acc += sum_f32_8(tva_v3_f32(1.5f, 3.5f));
    acc += sum_u8_32(tva_avx2_u8(11, 23));
    acc += sum_i16_16(tva_avx2_i16(17, -9));
    acc += sum_i64_4(tva_re_enable_avx(4, 9));
    acc += sum_i64_4(tva_fma_then_base_arch(5, 10));
    acc += sum_i64_4(tva_core_avx2_i64(6, 11));
    acc += sum_i64_4(tva_drop_512_keep_avx(6, 11));
    acc += sum_i64_4(tva_trailing_avx2(8, 15));
    acc += sum_i64_4(tva_proto_only_avx2(12, 19));
    acc += sum_i64_4(tva_comma_a(2, 3));
    acc += sum_i64_4(tva_comma_b(4, 5));
    acc += sum_i64_4(tva_trail_comma_a(6, 7));
    acc += sum_i64_4(tva_many_args_4(1, 2, 3, 4, 5, 6, 7, 8));
    acc += sum_i64_4(tva_varargs_4(5, 10L, 20L, 30L, 40L, 50L));
    TvaI64_2 v16 = tva_v16_ctrl(31, 37);
    acc += (long)(v16[0] + v16[1]);
    acc += sum_i64_4(tva_cleanup_4(5, 8)) + tva_cleanup_hits;
    acc += sum_i64_4(tva_ai_early_4(-4, 9));
    acc += sum_i64_4(tva_ai_early_4(4, 9));
    acc += sum_i64_4(tva_def_only_avx2(3, 7));
#ifdef TVA_WIDE_ARGS
    TvaI64_4 a4 = { 1, 2, 3, 4 };
    TvaI64_4 b4 = { 10, 20, 30, 40 };
    acc += sum_i64_4(tva_add4_wide(a4, b4));
    acc += sum_i64_4(tva_wrap4_wide(a4, 5).v);
    acc += sum_i64_4(tva_bogus_then_avx2(2, 3));
    acc += sum_i64_4(tva_spaces_avx2(4, 5));
    acc += sum_i64_4(tva_sha512_i64(6, 7));
    acc += sum_i64_4(tva_sm3_i64(8, 9));
    acc += sum_i64_4(tva_sm4_i64(10, 11));
    acc += sum_i64_4(tva_pantherlake_i64(12, 13));
#endif
    return acc;
}

__attribute__((target("avx2"))) static long run_avx2_indirect(void)
{
    long acc = 0;
    for (int i = 0; i < 3; i += 1)
    {
        TvaFn4 volatile fp = tva_get_fp4(i);
        TvaFn4 f = fp;
        acc += sum_i64_4(f(3 + i, 11 + i));
        acc += sum_i64_4(tva_ai_call_fp4(f, 5 + i, 17 + i));
    }
    return acc;
}

// avx512f caller calling avx2 callee directly.
__attribute__((target("avx512f"))) static long run_512f_calls_avx2(void)
{
    long acc = 0;
    acc += sum_i64_4(tva_avx_i64(21, 34));
    acc += sum_i64_4(tva_many_args_4(9, 8, 7, 6, 5, 4, 3, 2));
    return acc;
}

__attribute__((target("avx512f"))) static long run_512f_direct(void)
{
    long acc = 0;
    acc += sum_i64_8(tva_512f_i64(7, 13));
    acc += sum_u8_64(tva_512vbmi_u8(5, 19));
    acc += sum_f64_8(tva_512bw_f64(2.0, 3.0));
    acc += sum_i64_8(tva_v4_i64(4, 9));
    acc += sum_i64_8(tva_512_then_haswell(5, 10));
    acc += sum_i64_8(tva_trailing_512f(8, 15));
    acc += sum_i64_8(tva_proto_only_512f(12, 19));
    acc += sum_i64_8(tva_many_args_8(1, 2, 3, 4, 5, 6, 7, 8));
    acc += sum_i64_8(tva_varargs_8(6, 1L, 2L, 3L, 4L, 5L, 6L));
    acc += sum_i64_8(tva_ai_early_8(-3, 7));
    acc += sum_i64_8(tva_ai_early_8(3, 7));
    // avx512f caller also calling avx2 callee directly and inline.
    acc += sum_i64_4(tva_avx_i64(14, 22));
    acc += sum_i64_4(tva_ai_early_4(5, 6));
#ifdef TVA_WIDE_ARGS
    TvaI64_8 a8 = { 1, 2, 3, 4, 5, 6, 7, 8 };
    TvaI64_8 b8 = { 10, 20, 30, 40, 50, 60, 70, 80 };
    acc += sum_i64_8(tva_add8_wide(a8, b8));
    acc += sum_i64_8(tva_wrap8_wide(a8, 7).v);
    acc += sum_i64_8(tva_two_first_wins(3, 4));
    acc += sum_i64_8(tva_amx_avx512_i64(5, 6));
    acc += sum_i64_8(tva_znver6_i64(7, 8));
#endif
    return acc;
}

__attribute__((target("avx512f"))) static long run_512f_indirect(void)
{
    long acc = 0;
    for (int i = 0; i < 3; i += 1)
    {
        TvaFn8 volatile fp = tva_get_fp8(i);
        TvaFn8 f = fp;
        acc += sum_i64_8(f(3 + i, 11 + i));
        acc += sum_i64_8(tva_ai_call_fp8(f, 5 + i, 17 + i));
    }
    return acc;
}

// avx512f caller calling avx512f callee directly via prototype with trailing target.
__attribute__((target("avx512f"))) static long run_512f_extra(void)
{
    long acc = 0;
    acc += sum_i64_8(tva_512f_i64(17, 29));
    acc += sum_i64_8(tva_many_args_8(8, 7, 6, 5, 4, 3, 2, 1));
    return acc;
}

__attribute__((target("avx2"))) static long run_q2_ctrl(void)
{
    TvaQ2 q = tva_q2_mem(13, 29);
    return (long)q[0] + (long)q[1];
}

void tva_report(int has_avx, int has_avx512f)
{
    long avx_sum = 0;
    long avx512_sum = 0;
    if (has_avx != 0)
    {
        avx_sum = run_avx2_direct() + run_avx2_indirect() + run_q2_ctrl();
    }
    if (has_avx512f != 0)
    {
        avx512_sum = run_512f_direct() + run_512f_indirect() + run_512f_calls_avx2() + run_512f_extra();
    }
    printf("tva %ld %ld\n", avx_sum, avx512_sum);
}
