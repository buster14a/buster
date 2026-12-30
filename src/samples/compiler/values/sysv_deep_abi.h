// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared deeply nested aggregate types for sysv_deep_abi.c and sysv_deep_abi_main.c (#6956).
#pragma once

#include <stdint.h>

typedef float SdV4f __attribute__((vector_size(16)));

#define SD_WRAP1(P, N, M) struct P##N { struct P##M a; };
#define SD_WRAP8(P, a0, a1, a2, a3, a4, a5, a6, a7, a8) \
    SD_WRAP1(P, a1, a0) SD_WRAP1(P, a2, a1) SD_WRAP1(P, a3, a2) SD_WRAP1(P, a4, a3) \
    SD_WRAP1(P, a5, a4) SD_WRAP1(P, a6, a5) SD_WRAP1(P, a7, a6) SD_WRAP1(P, a8, a7)
#define SD_WRAP32(P) \
    SD_WRAP8(P, 0, 1, 2, 3, 4, 5, 6, 7, 8) \
    SD_WRAP8(P, 8, 9, 10, 11, 12, 13, 14, 15, 16) \
    SD_WRAP8(P, 16, 17, 18, 19, 20, 21, 22, 23, 24) \
    SD_WRAP8(P, 24, 25, 26, 27, 28, 29, 30, 31, 32)
#define SD_WRAP66(P) \
    SD_WRAP32(P) \
    SD_WRAP8(P, 32, 33, 34, 35, 36, 37, 38, 39, 40) \
    SD_WRAP8(P, 40, 41, 42, 43, 44, 45, 46, 47, 48) \
    SD_WRAP8(P, 48, 49, 50, 51, 52, 53, 54, 55, 56) \
    SD_WRAP8(P, 56, 57, 58, 59, 60, 61, 62, 63, 64) \
    SD_WRAP1(P, 65, 64) SD_WRAP1(P, 66, 65)

#define SD_A8(X) X.a.a.a.a.a.a.a.a
#define SD_A32(X) SD_A8(SD_A8(SD_A8(SD_A8(X))))
#define SD_A66(X) SD_A32(SD_A32(X)).a.a

// 1. Deep int wrapper (depth 32 and 66: INT).
struct SdInt0
{
    int value;
};
SD_WRAP66(SdInt)

// 2. Deep float wrapper (depth 32: SSE).
struct SdFlt0
{
    float value;
};
SD_WRAP32(SdFlt)

// 3. Deep mixed { int; double; } wrapper (depth 32: INT_SSE).
struct SdMix0
{
    int a;
    double b;
};
SD_WRAP32(SdMix)

// 4. Deep float _Complex wrapper (depth 32: SSE).
struct SdFc0
{
    float _Complex z;
};
SD_WRAP32(SdFc)

// 5. Deep 16-byte vector wrapper (depth 32: VEC16).
struct SdVec0
{
    SdV4f v;
};
SD_WRAP32(SdVec)

// 6. Deep [1] array-wrapped struct (depth 32 -> 64 stack frames: INT).
struct SdArr0
{
    int value;
};
#define SD_AWRAP1(N, M) struct SdArr##N { struct SdArr##M a[1]; };
#define SD_AWRAP8(a0, a1, a2, a3, a4, a5, a6, a7, a8) \
    SD_AWRAP1(a1, a0) SD_AWRAP1(a2, a1) SD_AWRAP1(a3, a2) SD_AWRAP1(a4, a3) \
    SD_AWRAP1(a5, a4) SD_AWRAP1(a6, a5) SD_AWRAP1(a7, a6) SD_AWRAP1(a8, a7)
SD_AWRAP8(0, 1, 2, 3, 4, 5, 6, 7, 8)
SD_AWRAP8(8, 9, 10, 11, 12, 13, 14, 15, 16)
SD_AWRAP8(16, 17, 18, 19, 20, 21, 22, 23, 24)
SD_AWRAP8(24, 25, 26, 27, 28, 29, 30, 31, 32)
#define SD_AR8(X) X.a[0].a[0].a[0].a[0].a[0].a[0].a[0].a[0]
#define SD_AR32(X) SD_AR8(SD_AR8(SD_AR8(SD_AR8(X))))

// 7. Deep union wrapper (depth 32: SSE).
struct SdUn0
{
    double value;
};
union SdUn1
{
    struct SdUn0 a;
};
#define SD_UWRAP1(N, M) union SdUn##N { union SdUn##M a; };
#define SD_UWRAP8(a0, a1, a2, a3, a4, a5, a6, a7, a8) \
    SD_UWRAP1(a1, a0) SD_UWRAP1(a2, a1) SD_UWRAP1(a3, a2) SD_UWRAP1(a4, a3) \
    SD_UWRAP1(a5, a4) SD_UWRAP1(a6, a5) SD_UWRAP1(a7, a6) SD_UWRAP1(a8, a7)
SD_UWRAP1(2, 1) SD_UWRAP1(3, 2) SD_UWRAP1(4, 3) SD_UWRAP1(5, 4)
SD_UWRAP1(6, 5) SD_UWRAP1(7, 6) SD_UWRAP1(8, 7)
SD_UWRAP8(8, 9, 10, 11, 12, 13, 14, 15, 16)
SD_UWRAP8(16, 17, 18, 19, 20, 21, 22, 23, 24)
SD_UWRAP8(24, 25, 26, 27, 28, 29, 30, 31, 32)

// 8. Deep packed unaligned struct (depth 32: must stay MEMORY even past depth 32).
struct __attribute__((packed)) SdUnal0
{
    char c;
    int value;
};
SD_WRAP32(SdUnal)

// Buster-defined functions (clang -> buster).
int sd_b_int32_p(int g0, double x0, struct SdInt32 s, int g1, double x1);
struct SdInt32 sd_b_int32_r(int g0, double x0, int g1);
int sd_b_int32_v(int g0, double x0, ...);
int sd_b_int32_s(int a0, int a1, int a2, int a3, int a4, int a5, double d0, double d1, double d2, double d3, double d4, double d5, double d6, double d7, struct SdInt32 s, int tail, double dtail);
int sd_b_int66_p(int g0, struct SdInt66 s, int g1);
struct SdInt66 sd_b_int66_r(int g0, int g1);
int sd_b_flt32_p(int g0, double x0, struct SdFlt32 s, int g1, double x1);
struct SdFlt32 sd_b_flt32_r(int g0, double x0, int g1);
int sd_b_mix32_p(int g0, double x0, struct SdMix32 s, int g1, double x1);
struct SdMix32 sd_b_mix32_r(int g0, double x0, int g1);
int sd_b_mix32_v(int g0, double x0, ...);
int sd_b_fc32_p(int g0, double x0, struct SdFc32 s, int g1, double x1);
struct SdFc32 sd_b_fc32_r(int g0, double x0, int g1);
int sd_b_vec32_p(int g0, double x0, struct SdVec32 s, int g1, double x1);
struct SdVec32 sd_b_vec32_r(int g0, double x0, int g1);
int sd_b_arr32_p(int g0, struct SdArr32 s, int g1);
struct SdArr32 sd_b_arr32_r(int g0, int g1);
int sd_b_un32_p(int g0, double x0, union SdUn32 s, int g1, double x1);
union SdUn32 sd_b_un32_r(int g0, double x0, int g1);
int sd_b_unal32_p(int g0, struct SdUnal32 s, int g1);
struct SdUnal32 sd_b_unal32_r(int g0, int g1);
int sd_b_run_to_clang(void);
int sd_b_deep_const_and_zero(void);

// Clang-defined functions (buster -> clang).
int sd_c_int32_p(int g0, double x0, struct SdInt32 s, int g1, double x1);
struct SdInt32 sd_c_int32_r(int g0, double x0, int g1);
int sd_c_int32_v(int g0, double x0, ...);
int sd_c_int66_p(int g0, struct SdInt66 s, int g1);
int sd_c_mix32_p(int g0, double x0, struct SdMix32 s, int g1, double x1);
struct SdMix32 sd_c_mix32_r(int g0, double x0, int g1);
int sd_c_fc32_p(int g0, double x0, struct SdFc32 s, int g1, double x1);
int sd_c_vec32_p(int g0, double x0, struct SdVec32 s, int g1, double x1);
int sd_c_arr32_p(int g0, struct SdArr32 s, int g1);
int sd_c_un32_p(int g0, double x0, union SdUn32 s, int g1, double x1);
int sd_c_unal32_p(int g0, struct SdUnal32 s, int g1);
