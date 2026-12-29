// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared SysV ABI aggregate types for sysv_packed_abi.c and sysv_packed_abi_main.c (#6955).
#pragma once

#include <stdint.h>

typedef signed char SpV2c __attribute__((vector_size(2)));
typedef int SpV2i __attribute__((vector_size(8)));
typedef float SpV2f __attribute__((vector_size(8)));
typedef float SpV4f __attribute__((vector_size(16)));

// Packed float _Complex at unaligned (1, 2, 3, 5, 6, 7) and aligned (0, 4, 8) offsets.
struct __attribute__((packed)) SpFc0
{
    float _Complex z;
    char end;
};
struct __attribute__((packed)) SpFc1
{
    char tag;
    float _Complex z;
};
struct __attribute__((packed)) SpFc2
{
    char pad[2];
    float _Complex z;
};
struct __attribute__((packed)) SpFc3
{
    char pad[3];
    float _Complex z;
};
struct __attribute__((packed)) SpFc4
{
    int tag;
    float _Complex z;
};
struct __attribute__((packed)) SpFc5
{
    char pad[5];
    float _Complex z;
};
struct __attribute__((packed)) SpFc6
{
    char pad[6];
    float _Complex z;
};
struct __attribute__((packed)) SpFc7
{
    char pad[7];
    float _Complex z;
};
struct __attribute__((packed)) SpFc8
{
    long tag;
    float _Complex z;
};

#pragma pack(push, 1)
struct SpPack1Fc
{
    char tag;
    float _Complex z;
};
#pragma pack(pop)

#pragma pack(push, 2)
struct SpPack2Fc
{
    char tag;
    float _Complex z;
};
#pragma pack(pop)

#pragma pack(push, 4)
struct SpPack4Fc
{
    char tag;
    float _Complex z;
};
#pragma pack(pop)

struct SpInFc
{
    float _Complex z;
};
struct __attribute__((packed)) SpNestedFc1
{
    char tag;
    struct SpInFc in;
};
struct __attribute__((packed)) SpArrFc1
{
    char tag;
    float _Complex z[1];
};
union SpUnionFcChar
{
    float _Complex z;
    char b;
};
struct __attribute__((packed)) SpUnionFc1
{
    char tag;
    union SpUnionFcChar u;
};
struct __attribute__((packed)) SpAnonFc1
{
    char tag;
    struct __attribute__((packed))
    {
        float _Complex z;
    };
};
struct __attribute__((packed)) SpDc0
{
    double _Complex z;
};
struct __attribute__((packed)) SpDc1
{
    char tag;
    double _Complex z;
};
struct __attribute__((packed)) SpLdc0
{
    long double _Complex z;
};

// Packed vectors, bit-fields, scalars, and zero-length arrays (non-complex: lowered through B1 -O2 too).
struct __attribute__((packed)) SpVec2f1
{
    char tag;
    SpV2f v;
};
struct __attribute__((packed)) SpVec2f4
{
    int tag;
    SpV2f v;
};
struct __attribute__((packed)) SpVec2f8
{
    long tag;
    SpV2f v;
};
struct __attribute__((packed)) SpVec2c1
{
    char tag;
    SpV2c v;
};
struct __attribute__((packed)) SpVec2c2
{
    char pad[2];
    SpV2c v;
};
struct __attribute__((packed)) SpVec4f0
{
    SpV4f v;
};
struct __attribute__((packed)) SpBf64
{
    char tag;
    unsigned long b : 64;
};
struct __attribute__((packed)) SpZarrInt1
{
    char tag;
    int a[0];
};
struct __attribute__((packed)) SpZarrInt4
{
    int tag;
    int a[0];
};
struct __attribute__((packed)) SpZarrFc1
{
    char tag;
    float _Complex a[0];
};
struct __attribute__((packed)) SpZarr2d1
{
    char tag;
    int a[2][0];
};
struct __attribute__((packed)) SpZInner
{
    int a[0];
};
struct __attribute__((packed)) SpZNested1
{
    char tag;
    struct SpZInner z;
};
struct __attribute__((packed)) SpZNestedArr1
{
    char tag;
    struct SpZInner z[1];
};
struct __attribute__((packed)) SpScal1
{
    char tag;
    double d;
};
struct __attribute__((packed)) SpPtr1
{
    char tag;
    const void* p;
};

// Buster-defined functions called by clang main (clang -> buster).
int sp_b_fc0_p(int g0, double x0, struct SpFc0 s, int g1, double x1);
struct SpFc0 sp_b_fc0_r(int g0, double x0, int g1);
int sp_b_fc1_p(int g0, double x0, struct SpFc1 s, int g1, double x1);
int sp_b_fc1_tag_o2(struct SpFc1 s, int tail);
int sp_b_fc1_tag_o2_to_c(struct SpFc1 s, int tail);
struct SpFc1 sp_b_fc1_r(int g0, double x0, int g1);
int sp_b_fc1_v(int g0, double x0, ...);
int sp_b_fc1_s(int a0, int a1, int a2, int a3, int a4, double d0, double d1, double d2, double d3, double d4, double d5, double d6, struct SpFc1 s, int tail, double dtail);
int sp_b_fc2_p(int g0, double x0, struct SpFc2 s, int g1, double x1);
int sp_b_fc3_p(int g0, double x0, struct SpFc3 s, int g1, double x1);
int sp_b_fc4_p(int g0, double x0, struct SpFc4 s, int g1, double x1);
struct SpFc4 sp_b_fc4_r(int g0, double x0, int g1);
int sp_b_fc4_v(int g0, double x0, ...);
int sp_b_fc5_p(int g0, double x0, struct SpFc5 s, int g1, double x1);
int sp_b_fc6_p(int g0, double x0, struct SpFc6 s, int g1, double x1);
int sp_b_fc7_p(int g0, double x0, struct SpFc7 s, int g1, double x1);
int sp_b_fc8_p(int g0, double x0, struct SpFc8 s, int g1, double x1);
int sp_b_pack_fc_p(struct SpPack1Fc s1, struct SpPack2Fc s2, struct SpPack4Fc s4, int tail);
int sp_b_wrap_fc_p(struct SpNestedFc1 a, struct SpArrFc1 b, struct SpUnionFc1 c, struct SpAnonFc1 d, int tail);
int sp_b_dc_p(struct SpDc0 d0, struct SpDc1 d1, struct SpLdc0 l0, int tail);
struct SpDc1 sp_b_dc1_r(int g0, int g1);

int sp_b_vec_p(int g0, double x0, struct SpVec2f1 a, struct SpVec2f4 b, struct SpVec2f8 c, struct SpVec2c1 d, struct SpVec2c2 e, struct SpVec4f0 f, int tail);
struct SpVec2f1 sp_b_vec2f1_r(int g0, int g1);
int sp_b_bf64_p(int g0, struct SpBf64 s, int g1);
struct SpBf64 sp_b_bf64_r(int g0, int g1);
int sp_b_bf64_v(int g0, ...);
int sp_b_zarr_p(int g0, struct SpZarrInt1 a, struct SpZarrInt4 b, struct SpZarrFc1 c, struct SpZarr2d1 d, struct SpZNested1 e, struct SpZNestedArr1 f, int tail);
struct SpZarrInt1 sp_b_zarr1_r(int g0, int g1);
int sp_b_zarr_v(int g0, ...);
int sp_b_scal_p(int g0, struct SpScal1 a, struct SpPtr1 b, int tail);
int sp_b_run_to_clang(const void* marker);

// Clang-defined functions called by Buster (buster -> clang).
int sp_c_fc1_p(int g0, double x0, struct SpFc1 s, int g1, double x1);
int sp_c_fc1_tag_o2(struct SpFc1 s, int tail);
struct SpFc1 sp_c_fc1_r(int g0, double x0, int g1);
int sp_c_fc1_v(int g0, double x0, ...);
int sp_c_fc4_p(int g0, double x0, struct SpFc4 s, int g1, double x1);
struct SpFc4 sp_c_fc4_r(int g0, double x0, int g1);
int sp_c_zarr_p(int g0, struct SpZarrInt1 a, struct SpZarrInt4 b, struct SpZarrFc1 c, struct SpZarr2d1 d, struct SpZNested1 e, struct SpZNestedArr1 f, int tail);
struct SpZarrInt1 sp_c_zarr1_r(int g0, int g1);
int sp_c_zarr_v(int g0, ...);
int sp_c_bf64_p(int g0, struct SpBf64 s, int g1);
int sp_c_vec2f1_p(int g0, double x0, struct SpVec2f1 a, int tail);
struct SpVec2f1 sp_c_vec2f1_r(int g0, int g1);
int sp_c_scal_p(int g0, struct SpScal1 a, struct SpPtr1 b, int tail);
