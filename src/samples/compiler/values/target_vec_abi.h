// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Types and declarations for the per-function target(...) wide vector ABI fixture (#6793).

#ifndef BUSTER_TEST_TARGET_VEC_ABI_H
#define BUSTER_TEST_TARGET_VEC_ABI_H

typedef unsigned char TvaU8_32 __attribute__((vector_size(32)));
typedef short TvaI16_16 __attribute__((vector_size(32)));
typedef int TvaI32_8 __attribute__((vector_size(32)));
typedef long long TvaI64_4 __attribute__((vector_size(32)));
typedef float TvaF32_8 __attribute__((vector_size(32)));
typedef double TvaF64_4 __attribute__((vector_size(32)));
typedef unsigned char TvaU8_64 __attribute__((vector_size(64)));
typedef long long TvaI64_8 __attribute__((vector_size(64)));
typedef double TvaF64_8 __attribute__((vector_size(64)));
typedef long long TvaI64_2 __attribute__((vector_size(16)));
typedef __int128 TvaQ2 __attribute__((vector_size(32)));

typedef struct TvaWrap4 TvaWrap4;
struct TvaWrap4
{
    TvaI64_4 v;
};

typedef struct TvaWrap8 TvaWrap8;
struct TvaWrap8
{
    TvaI64_8 v;
};

typedef TvaI64_4 (*TvaFn4)(long, long);
typedef TvaI64_8 (*TvaFn8)(long, long);

__attribute__((target("avx"))) TvaI64_4 tva_avx_i64(long a, long b);
__attribute__((target("avx2"))) TvaI32_8 tva_avx2_i32(int a, int b);
__attribute__((__target__("fma"))) TvaF64_4 tva_fma_f64(double a, double b);
__attribute__((target("arch=x86-64-v3"))) TvaF32_8 tva_v3_f32(float a, float b);
__attribute__((target("avx2"))) TvaU8_32 tva_avx2_u8(unsigned char a, unsigned char b);
__attribute__((target("avx2"))) TvaI16_16 tva_avx2_i16(short a, short b);
__attribute__((target("no-avx,avx2"))) TvaI64_4 tva_re_enable_avx(long a, long b);
__attribute__((target("arch=core-avx2"))) TvaI64_4 tva_core_avx2_i64(long a, long b);
__attribute__((target("avx512f,no-avx512f"))) TvaI64_4 tva_drop_512_keep_avx(long a, long b);
TvaI64_4 tva_trailing_avx2(long a, long b) __attribute__((target("avx2")));
__attribute__((target("avx2"))) TvaI64_4 tva_proto_only_avx2(long a, long b);
__attribute__((target("avx2"))) TvaI64_4 tva_comma_a(long a, long b), tva_comma_b(long a, long b);
TvaI64_4 tva_trail_comma_a(long a, long b) __attribute__((target("avx2"))), tva_trail_comma_b(long a, long b);
__attribute__((target("avx2"))) TvaI64_4 tva_many_args_4(long a, long b, long c, long d, long e, long f, long g, long h);
__attribute__((target("avx2"))) TvaI64_4 tva_varargs_4(int n, ...);
__attribute__((target("avx2"))) TvaQ2 tva_q2_mem(long a, long b);
__attribute__((target("avx2"))) TvaI64_2 tva_v16_ctrl(long a, long b);
__attribute__((target("avx2"))) TvaI64_4 tva_cleanup_4(long a, long b);

__attribute__((target("avx512f"))) TvaI64_8 tva_512f_i64(long a, long b);
__attribute__((target("avx512f,avx512bw,avx512vbmi"))) TvaU8_64 tva_512vbmi_u8(unsigned char a, unsigned char b);
__attribute__((target("avx512bw"))) TvaF64_8 tva_512bw_f64(double a, double b);
__attribute__((target("arch=x86-64-v4"))) TvaI64_8 tva_v4_i64(long a, long b);
TvaI64_8 tva_trailing_512f(long a, long b) __attribute__((target("avx512f")));
__attribute__((target("avx512f"))) TvaI64_8 tva_proto_only_512f(long a, long b);
__attribute__((target("avx512f"))) TvaI64_8 tva_many_args_8(long a, long b, long c, long d, long e, long f, long g, long h);
__attribute__((target("avx512f"))) TvaI64_8 tva_varargs_8(int n, ...);

TvaFn4 tva_get_fp4(int which);
TvaFn8 tva_get_fp8(int which);
extern long tva_cleanup_hits;

#ifdef TVA_WIDE_ARGS
__attribute__((target("avx2"))) TvaI64_4 tva_add4_wide(TvaI64_4 a, TvaI64_4 b);
__attribute__((target("avx512f"))) TvaI64_8 tva_add8_wide(TvaI64_8 a, TvaI64_8 b);
__attribute__((target("avx2"))) TvaWrap4 tva_wrap4_wide(TvaI64_4 a, long k);
__attribute__((target("avx512f"))) TvaWrap8 tva_wrap8_wide(TvaI64_8 a, long k);
__attribute__((target("fma,arch=x86-64"))) TvaI64_4 tva_fma_then_base_arch(long a, long b);
__attribute__((target("avx512f,avx2,arch=haswell"))) TvaI64_8 tva_512_then_haswell(long a, long b);
__attribute__((target("avx512f"))) __attribute__((target("no-avx"))) TvaI64_8 tva_two_first_wins(long a, long b);
__attribute__((target("avx512bogus"))) __attribute__((target("avx2"))) TvaI64_4 tva_bogus_then_avx2(long a, long b);
__attribute__((target(" avx2 "))) TvaI64_4 tva_spaces_avx2(long a, long b);
__attribute__((target("sha512"))) TvaI64_4 tva_sha512_i64(long a, long b);
__attribute__((target("sm3"))) TvaI64_4 tva_sm3_i64(long a, long b);
__attribute__((target("sm4"))) TvaI64_4 tva_sm4_i64(long a, long b);
__attribute__((target("amx-avx512"))) TvaI64_8 tva_amx_avx512_i64(long a, long b);
__attribute__((target("arch=znver6"))) TvaI64_8 tva_znver6_i64(long a, long b);
__attribute__((target("arch=pantherlake"))) TvaI64_4 tva_pantherlake_i64(long a, long b);
#endif

void tva_report(int has_avx, int has_avx512f);

#endif
