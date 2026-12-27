// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Two-way Wavefront <-> clang SysV AMD64 direct-call ABI tests (#5274).

#include "call_abi.h"

static uint64_t wf_hash_s8(String8 s)
{
    uint64_t h = s.size * UINT64_C(1315423911);
    for (uint64_t i = 0u; i < s.size; i += 1u)
    {
        h = (h * UINT64_C(33)) ^ (uint64_t)s.str[i];
    }
    return h;
}

uint64_t wf_take_s8(String8 s, int64_t k)
{
    return wf_hash_s8(s) + (uint64_t)k * UINT64_C(7);
}

String8 wf_make_s8(uint8_t* p, uint64_t n)
{
    String8 out;
    out.str = p;
    out.size = n;
    return out;
}

uint64_t wf_take_s8_pair(String8 a, String8 b, int64_t g)
{
    return wf_hash_s8(a) * UINT64_C(3) + wf_hash_s8(b) * UINT64_C(5) + (uint64_t)g;
}

uint64_t wf_take_u32x2(U32x2 v, int32_t k)
{
    return ((uint64_t)v.a << 32) ^ (uint64_t)v.b ^ (uint64_t)(uint32_t)k;
}

U32x2 wf_make_u32x2(uint32_t a, uint32_t b)
{
    U32x2 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t wf_take_u8u64(U8U64 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(1009) + v.b + k;
}

U8U64 wf_make_u8u64(uint8_t a, uint64_t b)
{
    U8U64 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f32x1(F32x1 v, float s)
{
    return (double)v.a * 2.0 + (double)s;
}

F32x1 wf_make_f32x1(float a)
{
    F32x1 out;
    out.a = a;
    return out;
}

double wf_take_f32x2(F32x2 v, float s)
{
    return (double)v.a * 3.0 + (double)v.b * 5.0 + (double)s;
}

F32x2 wf_make_f32x2(float a, float b)
{
    F32x2 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f32x3(F32x3 v, double s)
{
    return (double)v.a + (double)v.b * 2.0 + (double)v.c * 4.0 + s;
}

F32x3 wf_make_f32x3(float a, float b, float c)
{
    F32x3 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

double wf_take_f64x2(F64x2 v, double s)
{
    return v.a * 7.0 + v.b * 11.0 + s;
}

F64x2 wf_make_f64x2(double a, double b)
{
    F64x2 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_i64f64(I64F64 v, int64_t k, double s)
{
    return (double)(v.a + k) + v.b * 3.0 + s;
}

I64F64 wf_make_i64f64(int64_t a, double b)
{
    I64F64 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f64i64(F64I64 v, double s, int64_t k)
{
    return v.a * 5.0 + s + (double)(v.b - k);
}

F64I64 wf_make_f64i64(double a, int64_t b)
{
    F64I64 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f32i32(F32I32 v, int32_t k)
{
    return (double)v.a * 4.0 + (double)(v.b + k);
}

F32I32 wf_make_f32i32(float a, int32_t b)
{
    F32I32 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f32i32f32x2(F32I32F32x2 v)
{
    return (double)v.a + (double)v.b * 2.0 + (double)v.c * 4.0 + (double)v.d * 8.0;
}

F32I32F32x2 wf_make_f32i32f32x2(float a, int32_t b, float c, float d)
{
    F32I32F32x2 out;
    out.a = a;
    out.b = b;
    out.c = c;
    out.d = d;
    return out;
}

double wf_take_i64f32(I64F32 v, int64_t k, float s)
{
    return (double)(v.a + k) + (double)v.b * 2.0 + (double)s;
}

I64F32 wf_make_i64f32(int64_t a, float b)
{
    I64F32 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_f32x2i32(F32x2I32 v, int32_t k)
{
    return (double)v.a + (double)v.b * 3.0 + (double)(v.c + k);
}

F32x2I32 wf_make_f32x2i32(float a, float b, int32_t c)
{
    F32x2I32 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

uint64_t wf_take_packed9(Packed9 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(257) + v.b + k;
}

Packed9 wf_make_packed9(uint8_t a, uint64_t b)
{
    Packed9 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t wf_take_packed5(Packed5 v, uint32_t k)
{
    return ((uint64_t)v.a << 32) | (uint64_t)(v.b + k);
}

Packed5 wf_make_packed5(uint8_t a, uint32_t b)
{
    Packed5 out;
    out.a = a;
    out.b = b;
    return out;
}

double wf_take_packed_u16f32(PackedU16F32 v)
{
    return (double)v.a + (double)v.b * 4.0;
}

PackedU16F32 wf_make_packed_u16f32(uint16_t a, float b)
{
    PackedU16F32 out;
    out.a = a;
    out.b = b;
    return out;
}

uint32_t wf_take_packed3(Packed3 v, uint32_t k)
{
    return (uint32_t)v.a + ((uint32_t)v.b << 8) + ((uint32_t)v.c << 16) + k;
}

Packed3 wf_make_packed3(uint8_t a, uint8_t b, uint8_t c)
{
    Packed3 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

double wf_take_packed_af32(PackedAlignedF32 v)
{
    return (double)v.a + (double)v.b * 8.0;
}

PackedAlignedF32 wf_make_packed_af32(uint32_t a, float b)
{
    PackedAlignedF32 out;
    out.a = a;
    out.b = b;
    return out;
}

int64_t wf_take_bf4(Bf4 v, int32_t k)
{
    return (int64_t)v.a * 1000 + (int64_t)v.b * 10 + (int64_t)v.c + (int64_t)k;
}

Bf4 wf_make_bf4(int32_t a, uint32_t b, int32_t c)
{
    Bf4 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

uint64_t wf_take_bfspan16(BfSpan16 v, uint64_t k)
{
    return v.a * UINT64_C(3) + v.b * UINT64_C(5) + k;
}

BfSpan16 wf_make_bfspan16(uint64_t a, uint64_t b)
{
    BfSpan16 out;
    out.a = a;
    out.b = b;
    return out;
}

uint64_t wf_take_bfpack5(BfPack5 v, uint64_t k)
{
    return (uint64_t)v.a * UINT64_C(17) + v.b + k;
}

BfPack5 wf_make_bfpack5(uint8_t a, uint64_t b)
{
    BfPack5 out;
    out.a = a;
    out.b = b;
    return out;
}

int64_t wf_take_align16(Align16One v, int64_t y)
{
    return v.a * 3 + y;
}

Align16One wf_make_align16(int64_t a)
{
    Align16One out;
    out.a = a;
    return out;
}

int32_t wf_take_pad_int(PadEb0Int v, int32_t y)
{
    return v.x * 5 + y;
}

PadEb0Int wf_make_pad_int(int32_t x)
{
    PadEb0Int out;
    out.x = x;
    return out;
}

double wf_take_pad_sse(PadEb0Sse v, double y)
{
    return v.d * 3.0 + y;
}

PadEb0Sse wf_make_pad_sse(double d)
{
    PadEb0Sse out;
    out.d = d;
    return out;
}

int32_t wf_take_empty(Empty e, int32_t x, Empty e2, double y)
{
    (void)e;
    (void)e2;
    return x * 11 + (int32_t)y;
}

Empty wf_make_empty(int32_t* counter)
{
    *counter += 1;
    Empty out;
    return out;
}

int64_t wf_take_big24(Big24 v, int64_t k)
{
    return v.a + v.b * 2 + v.c * 3 + k;
}

Big24 wf_make_big24(int64_t a, int64_t b, int64_t c)
{
    Big24 out;
    out.a = a;
    out.b = b;
    out.c = c;
    return out;
}

int64_t wf_sat_6gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f)
{
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11;
}

uint64_t wf_sat_3s8(String8 a, String8 b, String8 c)
{
    return wf_hash_s8(a) + wf_hash_s8(b) * UINT64_C(3) + wf_hash_s8(c) * UINT64_C(7);
}

double wf_sat_8xmm(double a, double b, double c, double d, double e, double f, double g, double h)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + h * 8.0;
}

double wf_sat_4f64x2(F64x2 a, F64x2 b, F64x2 c, F64x2 d)
{
    return a.a + a.b * 2.0 + b.a * 3.0 + b.b * 4.0 + c.a * 5.0 + c.b * 6.0 + d.a * 7.0 + d.b * 8.0;
}

double wf_sat_6gp_8xmm(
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
    return (double)(wf_hash_s8(s) & UINT64_C(0xffff)) +
           (double)(m1.a + m2.b + g4 * 2 + g5 * 3) +
           m1.b + m2.a * 2.0 + (double)f3.a + (double)f3.b * 2.0 + (double)f3.c * 3.0 +
           d4 * 4.0 + (double)f5 * 5.0 + d6 * 6.0 + (double)f7 * 7.0;
}

double wf_sat_6gp_then_sse_agg(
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

int64_t wf_overflow_7gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g)
{
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11 + g * 13;
}

double wf_overflow_9xmm(double a, double b, double c, double d, double e, double f, double g, double h, double i)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + h * 8.0 + i * 9.0;
}

uint64_t wf_nonsplit_gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, String8 s, int64_t r9_val)
{
    return (uint64_t)(a + b * 2 + c * 3 + d * 4 + e * 5 + r9_val * 17) + wf_hash_s8(s);
}

double wf_nonsplit_xmm(double a, double b, double c, double d, double e, double f, double g, F64x2 p, double xmm7_val)
{
    return a + b * 2.0 + c * 3.0 + d * 4.0 + e * 5.0 + f * 6.0 + g * 7.0 + p.a * 11.0 + p.b * 13.0 + xmm7_val * 19.0;
}

bool wf_bool_fn(bool a, bool b, int32_t x)
{
    return (a != b) || (x > 10);
}

static int64_t wf_calc_g(int32_t c)
{
    return (int64_t)c * 31 + 7;
}

uint64_t wf_drive_structs_to_clang(uint8_t* buf, int32_t seed)
{
    String8 s = wf_make_s8(buf, 5u);
    U32x2 u32 = cl_make_u32x2((uint32_t)(seed + 10), (uint32_t)(seed + 20));
    U8U64 u8 = cl_make_u8u64((uint8_t)(seed & 0xff), UINT64_C(0x100000000) + (uint64_t)(uint32_t)seed);
    Align16One a16 = cl_make_align16((int64_t)seed * 9);
    PadEb0Int pi = cl_make_pad_int(seed * 3);
    uint64_t acc = 0u;
    acc += cl_take_s8(s, (int64_t)seed + 1);
    acc += cl_take_s8(cl_make_s8(buf + 1, 4u), wf_calc_g(seed));
    acc += cl_take_u32x2(u32, seed + 2);
    acc += cl_take_u32x2(wf_make_u32x2((uint32_t)seed + 3u, (uint32_t)seed + 4u), seed - 1);
    acc += cl_take_u8u64(u8, UINT64_C(99));
    acc += cl_take_u8u64(wf_make_u8u64((uint8_t)7u, UINT64_C(0x200000005)), (uint64_t)(uint32_t)seed);
    acc += (uint64_t)cl_take_align16(a16, (int64_t)seed * 4);
    acc += (uint64_t)cl_take_align16(wf_make_align16((int64_t)seed + 17), (int64_t)seed * 2);
    acc += (uint64_t)(uint32_t)cl_take_pad_int(pi, seed + 5);
    acc += (uint64_t)(uint32_t)cl_take_pad_int(wf_make_pad_int(seed + 11), seed - 3);
    int32_t side = 0;
    acc += (uint64_t)(uint32_t)cl_take_empty(cl_make_empty(&side), seed + 1, wf_make_empty(&side), 3.0);
    acc += (uint64_t)(uint32_t)wf_take_empty(wf_make_empty(&side), seed + 2, cl_make_empty(&side), 4.0);
    acc += (uint64_t)(uint32_t)(side * 1000);
    return acc;
}

uint64_t wf_drive_nested_calls(uint8_t* buf, int32_t seed)
{
    uint64_t acc = 0u;
    acc += cl_take_s8_pair(wf_make_s8(buf, 4u), cl_make_s8(buf + 2, 5u), wf_calc_g(seed));
    acc += wf_take_s8_pair(cl_make_s8(buf + 1, 6u), wf_make_s8(buf + 3, 3u), wf_calc_g(seed + 4));
    String8 arr[2];
    arr[0] = wf_make_s8(buf, 3u);
    arr[1] = cl_make_s8(buf + 4, 4u);
    acc += cl_take_s8_pair(arr[seed & 1], (seed > 0) ? arr[1] : arr[0], (int64_t)seed * 13);
    acc += wf_take_s8_pair(
        (String8){ .str = buf + 1, .size = 3u },
        (String8){ .str = buf + 2, .size = 4u },
        wf_calc_g(seed - 2));
    return acc;
}

double wf_drive_sse_and_mixed(int32_t seed)
{
    double sum = 0.0;
    const float fs = (float)seed * 0.25f;
    const double ds = (double)seed * 0.5;
    sum += cl_take_f32x1(cl_make_f32x1(fs + 1.0f), 0.5f);
    sum += wf_take_f32x1(cl_make_f32x1(fs + 2.0f), fs);
    sum += cl_take_f32x2(wf_make_f32x2(fs, fs + 1.5f), 2.0f);
    sum += wf_take_f32x2(cl_make_f32x2(fs + 0.5f, fs + 2.5f), 1.5f);
    sum += cl_take_f32x3(wf_make_f32x3(1.0f, 2.0f, fs), ds + 1.0);
    sum += wf_take_f32x3(cl_make_f32x3(fs, 3.0f, 4.0f), 2.5);
    sum += cl_take_f64x2(wf_make_f64x2(ds, ds + 1.25), ds * 2.0);
    sum += wf_take_f64x2(cl_make_f64x2(ds - 0.5, ds + 2.75), 3.25);
    sum += cl_take_i64f64(wf_make_i64f64((int64_t)seed + 3, ds + 0.5), (int64_t)seed * 2, 1.25);
    sum += wf_take_i64f64(cl_make_i64f64((int64_t)seed - 4, ds + 1.5), (int64_t)seed + 7, ds);
    sum += cl_take_f64i64(wf_make_f64i64(ds + 2.25, (int64_t)seed * 3), 0.75, (int64_t)seed);
    sum += wf_take_f64i64(cl_make_f64i64(ds + 3.25, (int64_t)seed * 5), ds, (int64_t)seed + 1);
    sum += cl_take_f32i32(wf_make_f32i32(fs + 1.0f, seed + 9), seed * 2);
    sum += wf_take_f32i32(cl_make_f32i32(fs + 3.0f, seed - 5), seed);
    sum += cl_take_f32i32f32x2(wf_make_f32i32f32x2(1.5f, seed, 2.5f, 3.5f));
    sum += wf_take_f32i32f32x2(cl_make_f32i32f32x2(fs, seed + 2, 4.5f, 5.5f));
    sum += cl_take_i64f32(wf_make_i64f32((int64_t)seed * 7, fs + 0.5f), (int64_t)seed, 1.25f);
    sum += wf_take_i64f32(cl_make_i64f32((int64_t)seed * 11, fs + 1.5f), (int64_t)seed + 3, 2.25f);
    sum += cl_take_f32x2i32(wf_make_f32x2i32(1.0f, 2.5f, seed + 6), seed - 2);
    sum += wf_take_f32x2i32(cl_make_f32x2i32(3.0f, 4.5f, seed - 4), seed + 8);
    sum += cl_take_pad_sse(wf_make_pad_sse(ds + 4.5), 1.5);
    sum += wf_take_pad_sse(cl_make_pad_sse(ds + 6.5), 2.5);
    return sum;
}

uint64_t wf_drive_packed_and_bf(int32_t seed)
{
    uint64_t acc = 0u;
    acc += cl_take_packed9(wf_make_packed9((uint8_t)(seed & 0xff), UINT64_C(0x1122334455667788) + (uint64_t)(uint32_t)seed), UINT64_C(5));
    acc += wf_take_packed9(cl_make_packed9((uint8_t)((seed + 3) & 0xff), UINT64_C(0x9988776655443322)), UINT64_C(9));
    acc += cl_take_packed5(wf_make_packed5((uint8_t)9u, 0x12345678u + (uint32_t)seed), 11u);
    acc += wf_take_packed5(cl_make_packed5((uint8_t)13u, 0x87654321u), (uint32_t)seed);
    acc += (uint64_t)(int64_t)(cl_take_packed_u16f32(wf_make_packed_u16f32((uint16_t)(seed + 100), 2.5f)) * 4.0);
    acc += (uint64_t)(int64_t)(wf_take_packed_u16f32(cl_make_packed_u16f32((uint16_t)(seed + 200), 3.25f)) * 4.0);
    acc += (uint64_t)cl_take_packed3(wf_make_packed3((uint8_t)1u, (uint8_t)2u, (uint8_t)(seed & 0xff)), 7u);
    acc += (uint64_t)wf_take_packed3(cl_make_packed3((uint8_t)3u, (uint8_t)4u, (uint8_t)5u), (uint32_t)seed);
    acc += (uint64_t)(int64_t)(cl_take_packed_af32(wf_make_packed_af32((uint32_t)(seed + 10), 1.5f)) * 4.0);
    acc += (uint64_t)(int64_t)(wf_take_packed_af32(cl_make_packed_af32((uint32_t)(seed + 20), 2.25f)) * 4.0);
    acc += (uint64_t)cl_take_bf4(wf_make_bf4(-7, 513u, -1234), seed);
    acc += (uint64_t)wf_take_bf4(cl_make_bf4(9, 1021u, 4321), seed + 2);
    acc += cl_take_bfspan16(wf_make_bfspan16(UINT64_C(0x123456789a), UINT64_C(0xfedcba987)), UINT64_C(13));
    acc += wf_take_bfspan16(cl_make_bfspan16(UINT64_C(0x1111222233), UINT64_C(0x4444555566)), UINT64_C(17));
    acc += cl_take_bfpack5(wf_make_bfpack5((uint8_t)42u, UINT64_C(0xabcdef01)), UINT64_C(19));
    acc += wf_take_bfpack5(cl_make_bfpack5((uint8_t)99u, UINT64_C(0x10203040)), UINT64_C(23));
    return acc;
}

double wf_drive_saturation_and_overflow(uint8_t* buf, int32_t seed)
{
    const int64_t s = (int64_t)seed;
    double acc = 0.0;
    acc += (double)cl_sat_6gp(s + 1, s * 2, wf_calc_g(seed), s - 4, s + 5, wf_calc_g(seed + 1));
    acc += (double)wf_sat_6gp(wf_calc_g(seed - 1), s + 2, s * 3, s - 1, wf_calc_g(seed + 2), s + 6);
    acc += (double)(cl_sat_3s8(wf_make_s8(buf, 3u), cl_make_s8(buf + 1, 4u), wf_make_s8(buf + 2, 5u)) & UINT64_C(0xffff));
    acc += (double)(wf_sat_3s8(cl_make_s8(buf, 4u), wf_make_s8(buf + 2, 3u), cl_make_s8(buf + 3, 2u)) & UINT64_C(0xffff));
    acc += cl_sat_8xmm(1.0 + s, 2.0, 3.0 + s * 0.5, 4.0, 5.0, 6.0 + s * 0.25, 7.0, 8.0);
    acc += wf_sat_8xmm(1.5, 2.5 + s, 3.5, 4.5 + s * 0.25, 5.5, 6.5, 7.5, 8.5 + s * 0.5);
    acc += cl_sat_4f64x2(
        wf_make_f64x2(1.0, 2.0),
        cl_make_f64x2(3.0, 4.0),
        wf_make_f64x2(5.0, (double)s),
        cl_make_f64x2(7.0, 8.0));
    acc += wf_sat_4f64x2(
        cl_make_f64x2(1.5, 2.5),
        wf_make_f64x2(3.5, 4.5),
        cl_make_f64x2(5.5, 6.5),
        wf_make_f64x2(7.5, (double)s + 0.5));
    acc += cl_sat_6gp_8xmm(
        wf_make_s8(buf, 4u),
        cl_make_i64f64(s + 1, 1.25),
        wf_make_f64i64(2.5, s + 2),
        cl_make_f32x3(0.5f, 1.5f, 2.5f),
        wf_calc_g(seed),
        s + 9,
        3.5,
        4.5f,
        5.5,
        6.5f);
    acc += wf_sat_6gp_8xmm(
        cl_make_s8(buf + 1, 5u),
        wf_make_i64f64(s + 3, 2.25),
        cl_make_f64i64(3.5, s + 4),
        wf_make_f32x3(1.5f, 2.5f, 3.5f),
        s + 7,
        wf_calc_g(seed + 2),
        4.5,
        5.5f,
        6.5,
        7.5f);
    // Regression (#5515): six GP args saturate GP registers (gp0 == 6) before non-leaf SSE-only/empty aggregates.
    int32_t emp_cnt = 0;
    acc += cl_sat_6gp_then_sse_agg(
        s,
        1,
        2,
        3,
        4,
        5,
        wf_make_f64x2(1.25, 2.5),
        cl_make_f32x3(0.5f, 1.5f, 2.5f),
        wf_make_pad_sse(3.75),
        cl_make_empty(&emp_cnt));
    acc += wf_sat_6gp_then_sse_agg(
        wf_calc_g(seed),
        s + 1,
        2,
        3,
        4,
        5,
        cl_make_f64x2(2.25, 3.5),
        wf_make_f32x3(1.5f, 2.5f, 3.5f),
        cl_make_pad_sse(4.75),
        wf_make_empty(&emp_cnt));
    acc += (double)emp_cnt;
    acc += (double)cl_overflow_7gp(s + 1, s + 2, s + 3, s + 4, s + 5, s + 6, wf_calc_g(seed));
    acc += (double)wf_overflow_7gp(wf_calc_g(seed), s + 2, s + 3, s + 4, s + 5, s + 6, s + 7);
    acc += cl_overflow_9xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, (double)s + 9.0);
    acc += wf_overflow_9xmm(1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5, (double)s + 9.5);
    acc += (double)(cl_nonsplit_gp(1, 2, 3, 4, 5, wf_make_s8(buf, 4u), s + 99) & UINT64_C(0xffff));
    acc += (double)(wf_nonsplit_gp(1, 2, 3, 4, 5, cl_make_s8(buf + 1, 4u), s + 88) & UINT64_C(0xffff));
    acc += cl_nonsplit_xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, wf_make_f64x2(8.5, 9.5), (double)s + 0.5);
    acc += wf_nonsplit_xmm(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, cl_make_f64x2(8.25, 9.25), (double)s + 0.75);
    return acc;
}

uint64_t wf_drive_live_and_conversions(int32_t seed)
{
    char local_buf[16];
    local_buf[0] = 'h';
    local_buf[1] = 'i';
    local_buf[2] = (char)('0' + (seed & 7));
    local_buf[3] = '\0';
    const uint32_t u32_hi = 0xffffffffu;
    const int32_t neg_i32 = -7 - seed;
    const int8_t neg_i8 = (int8_t)-3;
    const uint8_t hi_u8 = (uint8_t)250u;
    Bf4 bf = wf_make_bf4(-5, 777u, -200);
    const uint64_t t1 = ((uint64_t)(uint32_t)(seed * 3 + 1)) +
                        cl_conv_fn(u32_hi, neg_i32, (uint8_t)(seed + 0x1234), (int16_t)(seed + 0x12345), local_buf, seed + 2) +
                        ((uint64_t)(uint32_t)(seed * 5 + 2));
    const uint64_t t2 = cl_conv_fn((uint32_t)0x80000001u, neg_i8, hi_u8, (int16_t)bf.a, "lit", 2.25f) +
                        cl_conv_fn(bf.b, (int64_t)bf.a, (uint8_t)bf.b, (int16_t)bf.c, local_buf, -3.5);
    const int64_t live_outer = (int64_t)(seed * 11) +
                               (int64_t)cl_take_u32x2(wf_make_u32x2((uint32_t)seed + 1u, (uint32_t)seed + 2u), seed) +
                               (int64_t)(cl_take_f64x2(wf_make_f64x2(1.5, 2.5), 3.0) * 4.0) +
                               (int64_t)(seed * 13);
    return t1 + t2 + (uint64_t)live_outer;
}

double wf_drive_excluded_fallbacks(uint8_t* buf, int32_t seed)
{
    double acc = 0.0;
    acc += (double)cl_take_big24(wf_make_big24((int64_t)seed, (int64_t)seed + 1, (int64_t)seed + 2), 10);
    acc += (double)wf_take_big24(cl_make_big24((int64_t)seed + 3, (int64_t)seed + 4, (int64_t)seed + 5), 20);
    acc += (double)(cl_bool_fn((seed & 1) != 0, (seed & 2) != 0, seed + 5) ? 100 : 1);
    acc += (double)(wf_bool_fn((seed & 2) != 0, (seed & 4) != 0, seed + 8) ? 200 : 2);
    acc += cl_variadic_fn(3, (double)seed + 0.5, 2.25, (double)(seed * 2) + 0.75);
    uint64_t (*fn_s8)(String8, int64_t) = cl_take_s8;
    double (*fn_f64)(F64x2, double) = wf_take_f64x2;
    acc += (double)(fn_s8(wf_make_s8(buf, 5u), (int64_t)seed) & UINT64_C(0xffff));
    acc += fn_f64(cl_make_f64x2(1.25, 2.75), (double)seed);
    return acc;
}
