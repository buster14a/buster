// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared SysV AMD64 direct-call ABI types and cross-TU prototypes (#5274).

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct String8 String8;
struct String8
{
    uint8_t* str;
    uint64_t size;
};

typedef struct U32x2 U32x2;
struct U32x2
{
    uint32_t a;
    uint32_t b;
};

typedef struct U8U64 U8U64;
struct U8U64
{
    uint8_t a;
    uint64_t b;
};

typedef struct F32x1 F32x1;
struct F32x1
{
    float a;
};

typedef struct F32x2 F32x2;
struct F32x2
{
    float a;
    float b;
};

typedef struct F32x3 F32x3;
struct F32x3
{
    float a;
    float b;
    float c;
};

typedef struct F64x2 F64x2;
struct F64x2
{
    double a;
    double b;
};

typedef struct I64F64 I64F64;
struct I64F64
{
    int64_t a;
    double b;
};

typedef struct F64I64 F64I64;
struct F64I64
{
    double a;
    int64_t b;
};

typedef struct F32I32 F32I32;
struct F32I32
{
    float a;
    int32_t b;
};

typedef struct F32I32F32x2 F32I32F32x2;
struct F32I32F32x2
{
    float a;
    int32_t b;
    float c;
    float d;
};

typedef struct I64F32 I64F32;
struct I64F32
{
    int64_t a;
    float b;
};

typedef struct F32x2I32 F32x2I32;
struct F32x2I32
{
    float a;
    float b;
    int32_t c;
};

typedef struct __attribute__((packed)) Packed9 Packed9;
struct __attribute__((packed)) Packed9
{
    uint8_t a;
    uint64_t b;
};

typedef struct __attribute__((packed)) Packed5 Packed5;
struct __attribute__((packed)) Packed5
{
    uint8_t a;
    uint32_t b;
};

typedef struct __attribute__((packed)) PackedU16F32 PackedU16F32;
struct __attribute__((packed)) PackedU16F32
{
    uint16_t a;
    float b;
};

typedef struct __attribute__((packed)) Packed3 Packed3;
struct __attribute__((packed)) Packed3
{
    uint8_t a;
    uint8_t b;
    uint8_t c;
};

typedef struct __attribute__((packed)) PackedAlignedF32 PackedAlignedF32;
struct __attribute__((packed)) PackedAlignedF32
{
    uint32_t a;
    float b;
};

typedef struct Bf4 Bf4;
struct Bf4
{
    int32_t a : 5;
    uint32_t b : 11;
    int32_t c : 16;
};

typedef struct BfSpan16 BfSpan16;
struct BfSpan16
{
    uint64_t a : 40;
    uint64_t b : 40;
};

typedef struct __attribute__((packed)) BfPack5 BfPack5;
struct __attribute__((packed)) BfPack5
{
    uint8_t a;
    uint64_t b : 32;
};

typedef struct __attribute__((aligned(16))) Align16One Align16One;
struct __attribute__((aligned(16))) Align16One
{
    int64_t a;
};

typedef struct PadEb0Int PadEb0Int;
struct PadEb0Int
{
    unsigned : 32;
    unsigned : 32;
    int32_t x;
};

typedef struct PadEb0Sse PadEb0Sse;
struct PadEb0Sse
{
    unsigned : 32;
    unsigned : 32;
    double d;
};

typedef struct Empty Empty;
struct Empty
{
};

typedef struct Big24 Big24;
struct Big24
{
    int64_t a;
    int64_t b;
    int64_t c;
};

// Clang-compiled callees (defined in call_abi_main.c, called from Wavefront-compiled call_abi.c).
uint64_t cl_take_s8(String8 s, int64_t k);
String8 cl_make_s8(uint8_t* p, uint64_t n);
uint64_t cl_take_s8_pair(String8 a, String8 b, int64_t g);
uint64_t cl_take_u32x2(U32x2 v, int32_t k);
U32x2 cl_make_u32x2(uint32_t a, uint32_t b);
uint64_t cl_take_u8u64(U8U64 v, uint64_t k);
U8U64 cl_make_u8u64(uint8_t a, uint64_t b);
double cl_take_f32x1(F32x1 v, float s);
F32x1 cl_make_f32x1(float a);
double cl_take_f32x2(F32x2 v, float s);
F32x2 cl_make_f32x2(float a, float b);
double cl_take_f32x3(F32x3 v, double s);
F32x3 cl_make_f32x3(float a, float b, float c);
double cl_take_f64x2(F64x2 v, double s);
F64x2 cl_make_f64x2(double a, double b);
double cl_take_i64f64(I64F64 v, int64_t k, double s);
I64F64 cl_make_i64f64(int64_t a, double b);
double cl_take_f64i64(F64I64 v, double s, int64_t k);
F64I64 cl_make_f64i64(double a, int64_t b);
double cl_take_f32i32(F32I32 v, int32_t k);
F32I32 cl_make_f32i32(float a, int32_t b);
double cl_take_f32i32f32x2(F32I32F32x2 v);
F32I32F32x2 cl_make_f32i32f32x2(float a, int32_t b, float c, float d);
double cl_take_i64f32(I64F32 v, int64_t k, float s);
I64F32 cl_make_i64f32(int64_t a, float b);
double cl_take_f32x2i32(F32x2I32 v, int32_t k);
F32x2I32 cl_make_f32x2i32(float a, float b, int32_t c);
uint64_t cl_take_packed9(Packed9 v, uint64_t k);
Packed9 cl_make_packed9(uint8_t a, uint64_t b);
uint64_t cl_take_packed5(Packed5 v, uint32_t k);
Packed5 cl_make_packed5(uint8_t a, uint32_t b);
double cl_take_packed_u16f32(PackedU16F32 v);
PackedU16F32 cl_make_packed_u16f32(uint16_t a, float b);
uint32_t cl_take_packed3(Packed3 v, uint32_t k);
Packed3 cl_make_packed3(uint8_t a, uint8_t b, uint8_t c);
double cl_take_packed_af32(PackedAlignedF32 v);
PackedAlignedF32 cl_make_packed_af32(uint32_t a, float b);
int64_t cl_take_bf4(Bf4 v, int32_t k);
Bf4 cl_make_bf4(int32_t a, uint32_t b, int32_t c);
uint64_t cl_take_bfspan16(BfSpan16 v, uint64_t k);
BfSpan16 cl_make_bfspan16(uint64_t a, uint64_t b);
uint64_t cl_take_bfpack5(BfPack5 v, uint64_t k);
BfPack5 cl_make_bfpack5(uint8_t a, uint64_t b);
int64_t cl_take_align16(Align16One v, int64_t y);
Align16One cl_make_align16(int64_t a);
int32_t cl_take_pad_int(PadEb0Int v, int32_t y);
PadEb0Int cl_make_pad_int(int32_t x);
double cl_take_pad_sse(PadEb0Sse v, double y);
PadEb0Sse cl_make_pad_sse(double d);
int32_t cl_take_empty(Empty e, int32_t x, Empty e2, double y);
Empty cl_make_empty(int32_t* counter);
int64_t cl_take_big24(Big24 v, int64_t k);
Big24 cl_make_big24(int64_t a, int64_t b, int64_t c);
int64_t cl_sat_6gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f);
uint64_t cl_sat_3s8(String8 a, String8 b, String8 c);
double cl_sat_8xmm(double a, double b, double c, double d, double e, double f, double g, double h);
double cl_sat_4f64x2(F64x2 a, F64x2 b, F64x2 c, F64x2 d);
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
    float f7);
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
    Empty emp);
int64_t cl_overflow_7gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g);
double cl_overflow_9xmm(double a, double b, double c, double d, double e, double f, double g, double h, double i);
uint64_t cl_nonsplit_gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, String8 s, int64_t r9_val);
double cl_nonsplit_xmm(double a, double b, double c, double d, double e, double f, double g, F64x2 p, double xmm7_val);
bool cl_bool_fn(bool a, bool b, int32_t x);
double cl_variadic_fn(int32_t n, ...);
uint64_t cl_conv_fn(uint64_t u64, int64_t i64, uint8_t u8, int16_t i16, const char* s, double d);

// Wavefront-compiled callees (defined in call_abi.c, called from clang-compiled call_abi_main.c).
uint64_t wf_take_s8(String8 s, int64_t k);
String8 wf_make_s8(uint8_t* p, uint64_t n);
uint64_t wf_take_s8_pair(String8 a, String8 b, int64_t g);
uint64_t wf_take_u32x2(U32x2 v, int32_t k);
U32x2 wf_make_u32x2(uint32_t a, uint32_t b);
uint64_t wf_take_u8u64(U8U64 v, uint64_t k);
U8U64 wf_make_u8u64(uint8_t a, uint64_t b);
double wf_take_f32x1(F32x1 v, float s);
F32x1 wf_make_f32x1(float a);
double wf_take_f32x2(F32x2 v, float s);
F32x2 wf_make_f32x2(float a, float b);
double wf_take_f32x3(F32x3 v, double s);
F32x3 wf_make_f32x3(float a, float b, float c);
double wf_take_f64x2(F64x2 v, double s);
F64x2 wf_make_f64x2(double a, double b);
double wf_take_i64f64(I64F64 v, int64_t k, double s);
I64F64 wf_make_i64f64(int64_t a, double b);
double wf_take_f64i64(F64I64 v, double s, int64_t k);
F64I64 wf_make_f64i64(double a, int64_t b);
double wf_take_f32i32(F32I32 v, int32_t k);
F32I32 wf_make_f32i32(float a, int32_t b);
double wf_take_f32i32f32x2(F32I32F32x2 v);
F32I32F32x2 wf_make_f32i32f32x2(float a, int32_t b, float c, float d);
double wf_take_i64f32(I64F32 v, int64_t k, float s);
I64F32 wf_make_i64f32(int64_t a, float b);
double wf_take_f32x2i32(F32x2I32 v, int32_t k);
F32x2I32 wf_make_f32x2i32(float a, float b, int32_t c);
uint64_t wf_take_packed9(Packed9 v, uint64_t k);
Packed9 wf_make_packed9(uint8_t a, uint64_t b);
uint64_t wf_take_packed5(Packed5 v, uint32_t k);
Packed5 wf_make_packed5(uint8_t a, uint32_t b);
double wf_take_packed_u16f32(PackedU16F32 v);
PackedU16F32 wf_make_packed_u16f32(uint16_t a, float b);
uint32_t wf_take_packed3(Packed3 v, uint32_t k);
Packed3 wf_make_packed3(uint8_t a, uint8_t b, uint8_t c);
double wf_take_packed_af32(PackedAlignedF32 v);
PackedAlignedF32 wf_make_packed_af32(uint32_t a, float b);
int64_t wf_take_bf4(Bf4 v, int32_t k);
Bf4 wf_make_bf4(int32_t a, uint32_t b, int32_t c);
uint64_t wf_take_bfspan16(BfSpan16 v, uint64_t k);
BfSpan16 wf_make_bfspan16(uint64_t a, uint64_t b);
uint64_t wf_take_bfpack5(BfPack5 v, uint64_t k);
BfPack5 wf_make_bfpack5(uint8_t a, uint64_t b);
int64_t wf_take_align16(Align16One v, int64_t y);
Align16One wf_make_align16(int64_t a);
int32_t wf_take_pad_int(PadEb0Int v, int32_t y);
PadEb0Int wf_make_pad_int(int32_t x);
double wf_take_pad_sse(PadEb0Sse v, double y);
PadEb0Sse wf_make_pad_sse(double d);
int32_t wf_take_empty(Empty e, int32_t x, Empty e2, double y);
Empty wf_make_empty(int32_t* counter);
int64_t wf_take_big24(Big24 v, int64_t k);
Big24 wf_make_big24(int64_t a, int64_t b, int64_t c);
int64_t wf_sat_6gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f);
uint64_t wf_sat_3s8(String8 a, String8 b, String8 c);
double wf_sat_8xmm(double a, double b, double c, double d, double e, double f, double g, double h);
double wf_sat_4f64x2(F64x2 a, F64x2 b, F64x2 c, F64x2 d);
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
    float f7);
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
    Empty emp);
int64_t wf_overflow_7gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g);
double wf_overflow_9xmm(double a, double b, double c, double d, double e, double f, double g, double h, double i);
uint64_t wf_nonsplit_gp(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, String8 s, int64_t r9_val);
double wf_nonsplit_xmm(double a, double b, double c, double d, double e, double f, double g, F64x2 p, double xmm7_val);
bool wf_bool_fn(bool a, bool b, int32_t x);

// Wavefront-compiled callers exercising Wavefront->clang and Wavefront->Wavefront direct calls.
uint64_t wf_drive_structs_to_clang(uint8_t* buf, int32_t seed);
uint64_t wf_drive_nested_calls(uint8_t* buf, int32_t seed);
double wf_drive_sse_and_mixed(int32_t seed);
uint64_t wf_drive_packed_and_bf(int32_t seed);
double wf_drive_saturation_and_overflow(uint8_t* buf, int32_t seed);
uint64_t wf_drive_live_and_conversions(int32_t seed);
double wf_drive_excluded_fallbacks(uint8_t* buf, int32_t seed);
