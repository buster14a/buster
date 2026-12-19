// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled oracle harness and callees for two-way SysV AMD64 call ABI checks (#5274).

#include "call_abi.h"

#include <stdarg.h>
#include <stdio.h>

static uint64_t cl_hash_s8(String8 s)
{
    uint64_t h = s.size * UINT64_C(1315423911);
    for (uint64_t i = 0u; i < s.size; i += 1u)
    {
        h = (h * UINT64_C(33)) ^ (uint64_t)s.str[i];
    }
    return h;
}

uint64_t cl_take_s8(String8 s, int64_t k)
{
    return cl_hash_s8(s) + (uint64_t)k * UINT64_C(7);
}

String8 cl_make_s8(uint8_t* p, uint64_t n)
{
    String8 out;
    out.str = p;
    out.size = n;
    return out;
}

uint64_t cl_take_s8_pair(String8 a, String8 b, int64_t g)
{
    return cl_hash_s8(a) * UINT64_C(3) + cl_hash_s8(b) * UINT64_C(5) + (uint64_t)g;
}

uint64_t cl_take_u32x2(U32x2 v, int32_t k)
{
    return ((uint64_t)v.a << 32) ^ (uint64_t)v.b ^ (uint64_t)(uint32_t)k;
}

U32x2 cl_make_u32x2(uint32_t a, uint32_t b)
{
    U32x2 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t cl_take_u8u64(U8U64 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(1009) + v.b + k;
}

U8U64 cl_make_u8u64(uint8_t a, uint64_t b)
{
    U8U64 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f32x1(F32x1 v, float s)
{
    return (double)v.a * 2.0 + (double)s;
}

F32x1 cl_make_f32x1(float a)
{
    F32x1 out;
    out.a = a;
    return out;
}

double cl_take_f32x2(F32x2 v, float s)
{
    return (double)v.a * 3.0 + (double)v.b * 5.0 + (double)s;
}

F32x2 cl_make_f32x2(float a, float b)
{
    F32x2 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f32x3(F32x3 v, double s)
{
    return (double)v.a + (double)v.b * 2.0 + (double)v.c * 4.0 + s;
}

F32x3 cl_make_f32x3(float a, float b, float c)
{
    F32x3 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

double cl_take_f64x2(F64x2 v, double s)
{
    return v.a * 7.0 + v.b * 11.0 + s;
}

F64x2 cl_make_f64x2(double a, double b)
{
    F64x2 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_i64f64(I64F64 v, int64_t k, double s)
{
    return (double)(v.a + k) + v.b * 3.0 + s;
}

I64F64 cl_make_i64f64(int64_t a, double b)
{
    I64F64 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f64i64(F64I64 v, double s, int64_t k)
{
    return v.a * 5.0 + s + (double)(v.b - k);
}

F64I64 cl_make_f64i64(double a, int64_t b)
{
    F64I64 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f32i32(F32I32 v, int32_t k)
{
    return (double)v.a * 4.0 + (double)(v.b + k);
}

F32I32 cl_make_f32i32(float a, int32_t b)
{
    F32I32 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f32i32f32x2(F32I32F32x2 v)
{
    return (double)v.a + (double)v.b * 2.0 + (double)v.c * 4.0 + (double)v.d * 8.0;
}

F32I32F32x2 cl_make_f32i32f32x2(float a, int32_t b, float c, float d)
{
    F32I32F32x2 out;
    out.a = a;
    out.b = b;
    out.c = c;
    out.d = d;
    return out;
}

double cl_take_i64f32(I64F32 v, int64_t k, float s)
{
    return (double)(v.a + k) + (double)v.b * 2.0 + (double)s;
}

I64F32 cl_make_i64f32(int64_t a, float b)
{
    I64F32 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_f32x2i32(F32x2I32 v, int32_t k)
{
    return (double)v.a + (double)v.b * 3.0 + (double)(v.c + k);
}

F32x2I32 cl_make_f32x2i32(float a, float b, int32_t c)
{
    F32x2I32 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

uint64_t cl_take_packed9(Packed9 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(257) + v.b + k;
}

Packed9 cl_make_packed9(uint8_t a, uint64_t b)
{
    Packed9 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t cl_take_packed5(Packed5 v, uint32_t k)
{
    return ((uint64_t)v.a << 32) | (uint64_t)(v.b + k);
}

Packed5 cl_make_packed5(uint8_t a, uint32_t b)
{
    Packed5 out;
    out.a = a;
    out.b = b;
    return out;
}

double cl_take_packed_u16f32(PackedU16F32 v)
{
    return (double)v.a + (double)v.b * 4.0;
}

PackedU16F32 cl_make_packed_u16f32(uint16_t a, float b)
{
    PackedU16F32 out;
    out.a = a;
    out.b = b;
    return out;
}

uint32_t cl_take_packed3(Packed3 v, uint32_t k)
{
    return (uint32_t)v.a + ((uint32_t)v.b << 8) + ((uint32_t)v.c << 16) + k;
}

Packed3 cl_make_packed3(uint8_t a, uint8_t b, uint8_t c)
{
    Packed3 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

double cl_take_packed_af32(PackedAlignedF32 v)
{
    return (double)v.a + (double)v.b * 8.0;
}

PackedAlignedF32 cl_make_packed_af32(uint32_t a, float b)
{
    PackedAlignedF32 out;
    out.a = a;
    out.b = b;
    return out;
}

int64_t cl_take_bf4(Bf4 v, int32_t k)
{
    return (int64_t)v.a * 1000 + (int64_t)v.b * 10 + (int64_t)v.c + (int64_t)k;
}

Bf4 cl_make_bf4(int32_t a, uint32_t b, int32_t c)
{
    Bf4 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

uint64_t cl_take_bfspan16(BfSpan16 v, uint64_t k)
{
    return v.a * UINT64_C(3) + v.b * UINT64_C(5) + k;
}

BfSpan16 cl_make_bfspan16(uint64_t a, uint64_t b)
{
    BfSpan16 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t cl_take_bfpack5(BfPack5 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(17) + v.b + k;
}

BfPack5 cl_make_bfpack5(uint8_t a, uint64_t b)
{
    BfPack5 out;
    out.a = a;
    out.b = b;
    return out;
}

int64_t cl_take_align16(Align16One v, int64_t y)
{
    return v.a * 3 + y;
}

Align16One cl_make_align16(int64_t a)
{
    Align16One out;
    out.a = a;
    return out;
}

int32_t cl_take_pad_int(PadEb0Int v, int32_t y)
{
    return v.x * 5 + y;
}

PadEb0Int cl_make_pad_int(int32_t x)
{
    PadEb0Int out;
    out.x = x;
    return out;
}

double cl_take_pad_sse(PadEb0Sse v, double y)
{
    return v.d * 3.0 + y;
}

PadEb0Sse cl_make_pad_sse(double d)
{
    PadEb0Sse out;
    out.d = d;
    return out;
}

int32_t cl_take_empty(Empty e, int32_t x, Empty e2, double y)
{
    (void)e;
    (void)e2;
    return x * 11 + (int32_t)y;
}

Empty cl_make_empty(int32_t* counter)
{
    *counter += 1;
    Empty out;
    return out;
}

int64_t cl_take_big24(Big24 v, int64_t k)
{
    return v.a + v.b * 2 + v.c * 3 + k;
}

Big24 cl_make_big24(int64_t a, int64_t b, int64_t c)
{
    Big24 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

int64_t cl_sat_6gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f)
{
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11;
}

uint64_t cl_sat_3s8(String8 a, String8 b, String8 c)
{
    return cl_hash_s8(a) + cl_hash_s8(b) * UINT64_C(3) + cl_hash_s8(c) * UINT64_C(7);
}

double cl_sat_8xmm(double a, double b, double c, double d, double e, double f, double g, double h)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + h * 8.0;
}

double cl_sat_4f64x2(F64x2 a, F64x2 b, F64x2 c, F64x2 d)
{
    return a.a + a.b * 2.0 + b.a * 3.0 + b.b * 4.0 + c.a * 5.0 + c.b * 6.0 + d.a * 7.0 + d.b * 8.0;
}

double cl_sat_6gp_8xmm(
    String8 s,
    I64F64 m1,
    F64I64 m2,
    F32x3 f3,
    int64_t g4,
    int64_t g5,
    double d4,
    float f5,
    double d6,
    float f7)
{
    return (double)(cl_hash_s8(s) & UINT64_C(0xffff)) +
           (double)(m1.a + m2.b + g4 * 2 + g5 * 3) +
           m1.b + m2.a * 2.0 + (double)f3.a + (double)f3.b * 2.0 + (double)f3.c * 3.0 +
           d4 * 4.0 + (double)f5 * 5.0 + d6 * 6.0 + (double)f7 * 7.0;
}

double cl_sat_6gp_then_sse_agg(
    int64_t a,
    int64_t b,
    int64_t c,
    int64_t d,
    int64_t e,
    int64_t f,
    F64x2 p,
    F32x3 q,
    PadEb0Sse r,
    Empty emp)
{
    (void)emp;
    return (double)(a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6) +
           p.a * 7.0 + p.b * 8.0 + (double)q.a * 9.0 + (double)q.b * 10.0 + (double)q.c * 11.0 + r.d * 12.0;
}

int64_t cl_overflow_7gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g)
{
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11 + g * 13;
}

double cl_overflow_9xmm(double a, double b, double c, double d, double e, double f, double g, double h, double i)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + h * 8.0 + i * 9.0;
}

uint64_t cl_nonsplit_gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, String8 s, int64_t r9_val)
{
    return (uint64_t)(a + b * 2 + c * 3 + d * 4 + e * 5 + r9_val * 17) + cl_hash_s8(s);
}

double cl_nonsplit_xmm(double a, double b, double c, double d, double e, double f, double g, F64x2 p, double xmm7_val)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + p.a * 11.0 + p.b * 13.0 + xmm7_val * 19.0;
}

bool cl_bool_fn(bool a, bool b, int32_t x)
{
    return (a != b) || (x > 10);
}

double cl_variadic_fn(int32_t n, ...)
{
    va_list ap;
    va_start(ap, n);
    double sum = 0.0;
    for (int32_t i = 0; i < n; i += 1)
    {
        sum += va_arg(ap, double) * (double)(i + 1);
    }
    va_end(ap);
    return sum;
}

uint64_t cl_conv_fn(uint64_t u64, int64_t i64, uint8_t u8, int16_t i16, const char* s, double d)
{
    uint64_t sh = 0u;
    for (int32_t i = 0; s[i] != '\0'; i += 1)
    {
        sh = sh * UINT64_C(31) + (uint64_t)(unsigned char)s[i];
    }
    return u64 ^ (uint64_t)i64 ^ ((uint64_t)u8 << 40) ^ ((uint64_t)(uint16_t)i16 << 16) ^ sh ^ (uint64_t)(int64_t)(d * 8.0);
}

int main(void)
{
    uint8_t buf[16] = {
        'w',
        'a',
        'v',
        'e',
        'f',
        'r',
        'o',
        'n',
        't',
        '-',
        '5',
        '2',
        '7',
        '4',
        '!',
        0,
    };

    // Direction 1: clang caller -> Wavefront callee for every struct class & saturation/overflow boundary.
    printf("c2w_gp: %llu %llu %llu %llu %lld %d\n",
           (unsigned long long)wf_take_s8(wf_make_s8(buf, 7u), 19),
           (unsigned long long)wf_take_s8_pair(wf_make_s8(buf, 5u), wf_make_s8(buf + 3, 6u), -42),
           (unsigned long long)wf_take_u32x2(wf_make_u32x2(0xdeadbeefu, 0x12345678u), -9),
           (unsigned long long)wf_take_u8u64(wf_make_u8u64(201u, UINT64_C(0x1122334455667788)), UINT64_C(33)),
           (long long)wf_take_align16(wf_make_align16(-777), 123),
           wf_take_pad_int(wf_make_pad_int(-55), 14));

    printf("c2w_sse: %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n",
           wf_take_f32x1(wf_make_f32x1(1.5f), 0.25f),
           wf_take_f32x2(wf_make_f32x2(2.0f, -1.5f), 0.5f),
           wf_take_f32x3(wf_make_f32x3(1.0f, 2.5f, -3.5f), 4.25),
           wf_take_f64x2(wf_make_f64x2(3.5, -2.25), 1.75),
           wf_take_i64f64(wf_make_i64f64(-100, 4.5), 25, -0.5),
           wf_take_f64i64(wf_make_f64i64(6.25, 300), 1.5, 40),
           wf_take_f32i32(wf_make_f32i32(2.75f, -15), 7),
           wf_take_f32i32f32x2(wf_make_f32i32f32x2(1.25f, -8, 3.5f, -4.25f)),
           wf_take_i64f32(wf_make_i64f32(99, -2.5f), -11, 0.75f),
           wf_take_f32x2i32(wf_make_f32x2i32(0.5f, 1.5f, -20), 6),
           wf_take_pad_sse(wf_make_pad_sse(9.25), -2.5));

    int32_t c_empty = 0;
    printf("c2w_pk: %llu %llu %.4f %u %.4f %lld %llu %llu %d %d %lld\n",
           (unsigned long long)wf_take_packed9(wf_make_packed9(77u, UINT64_C(0xaabbccddeeff0011)), UINT64_C(9)),
           (unsigned long long)wf_take_packed5(wf_make_packed5(55u, 0x22334455u), 7u),
           wf_take_packed_u16f32(wf_make_packed_u16f32(1234u, 3.5f)),
           wf_take_packed3(wf_make_packed3(11u, 22u, 33u), 44u),
           wf_take_packed_af32(wf_make_packed_af32(500u, -1.25f)),
           (long long)wf_take_bf4(wf_make_bf4(-12, 900u, -4000), 15),
           (unsigned long long)wf_take_bfspan16(wf_make_bfspan16(UINT64_C(0x5544332211), UINT64_C(0x1122334455)), UINT64_C(8)),
           (unsigned long long)wf_take_bfpack5(wf_make_bfpack5(88u, UINT64_C(0x76543210)), UINT64_C(3)),
           wf_take_empty(wf_make_empty(&c_empty), 17, wf_make_empty(&c_empty), 5.0),
           c_empty,
           (long long)wf_take_big24(wf_make_big24(10, -20, 30), 40));

    printf("c2w_sat: %lld %llu %.4f %.4f %.4f %.4f %lld %.4f %llu %.4f %d %d\n",
           (long long)wf_sat_6gp(1, -2, 3, -4, 5, -6),
           (unsigned long long)wf_sat_3s8(wf_make_s8(buf, 3u), wf_make_s8(buf + 2, 4u), wf_make_s8(buf + 4, 5u)),
           wf_sat_8xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0),
           wf_sat_4f64x2(wf_make_f64x2(1.0, 2.0), wf_make_f64x2(3.0, 4.0), wf_make_f64x2(5.0, 6.0), wf_make_f64x2(7.0, 8.0)),
           wf_sat_6gp_8xmm(
               wf_make_s8(buf, 5u),
               wf_make_i64f64(10, 1.5),
               wf_make_f64i64(2.5, 20),
               wf_make_f32x3(0.5f, 1.0f, 1.5f),
               30,
               40,
               3.5,
               4.5f,
               5.5,
               6.5f),
           wf_sat_6gp_then_sse_agg(
               1,
               2,
               3,
               4,
               5,
               6,
               wf_make_f64x2(1.5, 2.5),
               wf_make_f32x3(0.5f, 1.0f, 1.5f),
               wf_make_pad_sse(3.5),
               wf_make_empty(&c_empty)),
           (long long)wf_overflow_7gp(1, 2, 3, 4, 5, 6, 7),
           wf_overflow_9xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0),
           (unsigned long long)wf_nonsplit_gp(1, 2, 3, 4, 5, wf_make_s8(buf, 6u), 77),
           wf_nonsplit_xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, wf_make_f64x2(8.5, 9.5), 10.5),
           (int)wf_bool_fn(true, false, 3),
           (int)wf_bool_fn(true, true, 5));

    // Direction 2: Wavefront caller -> clang callee AND Wavefront -> Wavefront nested calls.
    for (int32_t seed = -2; seed <= 5; seed += 3)
    {
        printf("w2c[%d]: %llu %llu %.4f %llu %.4f %llu %.4f\n",
               seed,
               (unsigned long long)wf_drive_structs_to_clang(buf, seed),
               (unsigned long long)wf_drive_nested_calls(buf, seed),
               wf_drive_sse_and_mixed(seed),
               (unsigned long long)wf_drive_packed_and_bf(seed),
               wf_drive_saturation_and_overflow(buf, seed),
               (unsigned long long)wf_drive_live_and_conversions(seed),
               wf_drive_excluded_fallbacks(buf, seed));
    }
    return 0;
}
