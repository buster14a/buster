// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Callee side of the per-function target(...) wide vector ABI fixture (#6793).

#include <stdarg.h>
#include "target_vec_abi.h"

long tva_cleanup_hits;

static void tva_bump_cleanup(long* p)
{
    tva_cleanup_hits += *p;
}

__attribute__((target("avx"))) TvaI64_4 tva_avx_i64(long a, long b)
{
    return (TvaI64_4){ a, b, a + b, a - b };
}

__attribute__((target("avx2"))) TvaI32_8 tva_avx2_i32(int a, int b)
{
    return (TvaI32_8){ a, b, a + 1, b + 2, a + 3, b + 4, a + b, a - b };
}

__attribute__((__target__("fma"))) TvaF64_4 tva_fma_f64(double a, double b)
{
    return (TvaF64_4){ a, b, a + b, a * 2.0 - b };
}

__attribute__((target("arch=x86-64-v3"))) TvaF32_8 tva_v3_f32(float a, float b)
{
    return (TvaF32_8){ a, b, a + 1.0f, b + 2.0f, a + 3.0f, b + 4.0f, a + b, a - b };
}

__attribute__((target("avx2"))) TvaU8_32 tva_avx2_u8(unsigned char a, unsigned char b)
{
    TvaU8_32 v = { 0 };
    for (int i = 0; i < 32; i += 1)
    {
        v[i] = (unsigned char)((i & 1) != 0 ? (unsigned)(b + i) : (unsigned)(a + i));
    }
    return v;
}

__attribute__((target("avx2"))) TvaI16_16 tva_avx2_i16(short a, short b)
{
    TvaI16_16 v = { 0 };
    for (int i = 0; i < 16; i += 1)
    {
        v[i] = (short)((i & 1) != 0 ? b + i : a - i);
    }
    return v;
}

__attribute__((target("no-avx,avx2"))) TvaI64_4 tva_re_enable_avx(long a, long b)
{
    return (TvaI64_4){ a + 10, b + 20, a + 30, b + 40 };
}

__attribute__((target("arch=core-avx2"))) TvaI64_4 tva_core_avx2_i64(long a, long b)
{
    return (TvaI64_4){ a + 12, b + 22, a + 32, b + 42 };
}

__attribute__((target("avx512f,no-avx512f"))) TvaI64_4 tva_drop_512_keep_avx(long a, long b)
{
    return (TvaI64_4){ a * 3, b * 5, a + b + 7, a - b + 9 };
}

// Trailing target("avx2") was on the prototype in target_vec_abi.h (GCC forbids trailing attrs on definitions).
TvaI64_4 tva_trailing_avx2(long a, long b)
{
    return (TvaI64_4){ b, a, b - a, a + b };
}

// Target attribute was only on the prototype in target_vec_abi.h.
TvaI64_4 tva_proto_only_avx2(long a, long b)
{
    return (TvaI64_4){ a + 1, b + 2, a + 3, b + 4 };
}

__attribute__((target("avx2"))) TvaI64_4 tva_comma_a(long a, long b)
{
    return (TvaI64_4){ a + 100, b + 101, a + 102, b + 103 };
}

__attribute__((target("avx2"))) TvaI64_4 tva_comma_b(long a, long b)
{
    return (TvaI64_4){ a + 200, b + 201, a + 202, b + 203 };
}

TvaI64_4 tva_trail_comma_a(long a, long b)
{
    return (TvaI64_4){ a + 300, b + 301, a + 302, b + 303 };
}

__attribute__((target("avx2"))) TvaI64_4 tva_many_args_4(long a, long b, long c, long d, long e, long f, long g, long h)
{
    return (TvaI64_4){ a + b, c + d, e + f, g + h };
}

__attribute__((target("avx2"))) TvaI64_4 tva_varargs_4(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long s0 = 0;
    long s1 = 0;
    for (int i = 0; i < n; i += 1)
    {
        long v = va_arg(ap, long);
        if ((i & 1) == 0)
        {
            s0 += v;
        }
        else
        {
            s1 += v;
        }
    }
    va_end(ap);
    return (TvaI64_4){ s0, s1, s0 + s1, s0 - s1 };
}

__attribute__((target("avx2"))) TvaQ2 tva_q2_mem(long a, long b)
{
    return (TvaQ2){ (__int128)a * 1000 + b, (__int128)b * 1000 - a };
}

__attribute__((target("avx2"))) TvaI64_2 tva_v16_ctrl(long a, long b)
{
    return (TvaI64_2){ a ^ 0x55, b ^ 0xaa };
}

__attribute__((target("avx2"))) TvaI64_4 tva_cleanup_4(long a, long b)
{
    long guard __attribute__((cleanup(tva_bump_cleanup))) = a + b;
    return (TvaI64_4){ a + 7, b + 11, a + b, a - b };
}

__attribute__((target("avx512f"))) TvaI64_8 tva_512f_i64(long a, long b)
{
    return (TvaI64_8){ a, b, a + 1, b + 2, a + 3, b + 4, a + b, a - b };
}

__attribute__((target("avx512f,avx512bw,avx512vbmi"))) TvaU8_64 tva_512vbmi_u8(unsigned char a, unsigned char b)
{
    TvaU8_64 v = { 0 };
    for (int i = 0; i < 64; i += 1)
    {
        v[i] = (unsigned char)((i & 1) != 0 ? (unsigned)(b + i) : (unsigned)(a + i));
    }
    return v;
}

__attribute__((target("avx512bw"))) TvaF64_8 tva_512bw_f64(double a, double b)
{
    return (TvaF64_8){ a, b, a + 1.0, b + 2.0, a + 3.0, b + 4.0, a + b, a - b };
}

__attribute__((target("arch=x86-64-v4"))) TvaI64_8 tva_v4_i64(long a, long b)
{
    return (TvaI64_8){ a + 10, b + 20, a + 30, b + 40, a + 50, b + 60, a + 70, b + 80 };
}

TvaI64_8 tva_trailing_512f(long a, long b)
{
    return (TvaI64_8){ b, a, b + 1, a + 2, b + 3, a + 4, b + a, b - a };
}

// Target attribute was only on the prototype in target_vec_abi.h.
TvaI64_8 tva_proto_only_512f(long a, long b)
{
    return (TvaI64_8){ a + 5, b + 6, a + 7, b + 8, a + 9, b + 10, a + 11, b + 12 };
}

__attribute__((target("avx512f"))) TvaI64_8 tva_many_args_8(long a, long b, long c, long d, long e, long f, long g, long h)
{
    return (TvaI64_8){ a, b, c, d, e, f, g, h };
}

__attribute__((target("avx512f"))) TvaI64_8 tva_varargs_8(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long s[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < n; i += 1)
    {
        s[i & 3] += va_arg(ap, long);
    }
    va_end(ap);
    return (TvaI64_8){ s[0], s[1], s[2], s[3], s[0] + s[1], s[2] + s[3], s[0] - s[2], s[1] - s[3] };
}

static inline __attribute__((always_inline, target("avx2"))) TvaI64_4 tva_ai_out_of_line_4(long a, long b)
{
    return (TvaI64_4){ a * 2 + 1, b * 2 + 3, a + b + 5, a - b + 7 };
}

static inline __attribute__((always_inline, target("avx512f"))) TvaI64_8 tva_ai_out_of_line_8(long a, long b)
{
    return (TvaI64_8){ a + 1, b + 2, a + 3, b + 4, a + 5, b + 6, a + 7, b + 8 };
}

TvaFn4 tva_get_fp4(int which)
{
    TvaFn4 fn = tva_avx_i64;
    if (which == 1)
    {
        fn = tva_ai_out_of_line_4;
    }
    else if (which == 2)
    {
        fn = tva_trailing_avx2;
    }
    return fn;
}

TvaFn8 tva_get_fp8(int which)
{
    TvaFn8 fn = tva_512f_i64;
    if (which == 1)
    {
        fn = tva_ai_out_of_line_8;
    }
    else if (which == 2)
    {
        fn = tva_trailing_512f;
    }
    return fn;
}

#ifdef TVA_WIDE_ARGS
__attribute__((target("avx2"))) TvaI64_4 tva_add4_wide(TvaI64_4 a, TvaI64_4 b)
{
    return a + b;
}

__attribute__((target("avx512f"))) TvaI64_8 tva_add8_wide(TvaI64_8 a, TvaI64_8 b)
{
    return a + b;
}

__attribute__((target("avx2"))) TvaWrap4 tva_wrap4_wide(TvaI64_4 a, long k)
{
    TvaWrap4 w;
    w.v = a + (TvaI64_4){ k, k + 1, k + 2, k + 3 };
    return w;
}

__attribute__((target("avx512f"))) TvaWrap8 tva_wrap8_wide(TvaI64_8 a, long k)
{
    TvaWrap8 w;
    w.v = a + (TvaI64_8){ k, k + 1, k + 2, k + 3, k + 4, k + 5, k + 6, k + 7 };
    return w;
}

__attribute__((target("fma,arch=x86-64"))) TvaI64_4 tva_fma_then_base_arch(long a, long b)
{
    return (TvaI64_4){ a + 11, b + 21, a + 31, b + 41 };
}

__attribute__((target("avx512f,avx2,arch=haswell"))) TvaI64_8 tva_512_then_haswell(long a, long b)
{
    return (TvaI64_8){ a + 11, b + 21, a + 31, b + 41, a + 51, b + 61, a + 71, b + 81 };
}

__attribute__((target("avx512f"))) __attribute__((target("no-avx"))) TvaI64_8 tva_two_first_wins(long a, long b)
{
    return (TvaI64_8){ a, b, a + 2, b + 4, a + 6, b + 8, a + 10, b + 12 };
}

__attribute__((target("avx512bogus"))) __attribute__((target("avx2"))) TvaI64_4 tva_bogus_then_avx2(long a, long b)
{
    return (TvaI64_4){ a + 5, b + 6, a + 7, b + 8 };
}

__attribute__((target(" avx2 "))) TvaI64_4 tva_spaces_avx2(long a, long b)
{
    return (TvaI64_4){ a + 9, b + 10, a + 11, b + 12 };
}

__attribute__((target("sha512"))) TvaI64_4 tva_sha512_i64(long a, long b)
{
    return (TvaI64_4){ a + 13, b + 14, a + 15, b + 16 };
}

__attribute__((target("sm3"))) TvaI64_4 tva_sm3_i64(long a, long b)
{
    return (TvaI64_4){ a + 17, b + 18, a + 19, b + 20 };
}

__attribute__((target("sm4"))) TvaI64_4 tva_sm4_i64(long a, long b)
{
    return (TvaI64_4){ a + 21, b + 22, a + 23, b + 24 };
}

__attribute__((target("amx-avx512"))) TvaI64_8 tva_amx_avx512_i64(long a, long b)
{
    return (TvaI64_8){ a + 1, b + 3, a + 5, b + 7, a + 9, b + 11, a + 13, b + 15 };
}

__attribute__((target("arch=znver6"))) TvaI64_8 tva_znver6_i64(long a, long b)
{
    return (TvaI64_8){ a + 2, b + 4, a + 6, b + 8, a + 10, b + 12, a + 14, b + 16 };
}

__attribute__((target("arch=pantherlake"))) TvaI64_4 tva_pantherlake_i64(long a, long b)
{
    return (TvaI64_4){ a + 25, b + 26, a + 27, b + 28 };
}
#endif
