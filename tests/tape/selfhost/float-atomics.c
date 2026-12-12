// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: c_builtin_atomic_rmw_helpers_test.c's atomic builtins of floating objects (main_unit_backend.c):
// __atomic_fetch_fmaximum, _fmaximum_num, _fminimum and _fminimum_num of floats, doubles and _Float16s (F16C's
// conversions, x86-64-v4 having no AVX512-FP16), and float and double exchanges, at every pair of the oracle's values
// (zeros, ones, infinities, quiet and signaling NaNs of both signs and payloads, subnormals), each order in turn. clang's
// results are one operand's bits, its sign perhaps changed: run's value is clang -O0's.

typedef unsigned long u64;
typedef union F32 { unsigned bits; float value; } F32;
typedef union F64 { u64 bits; double value; } F64;
typedef union H16 { unsigned short bits; _Float16 value; } H16;

static u64 f32(int id, unsigned a, unsigned b, int order)
{
    volatile float object;
    F32 old = { .bits = a };
    F32 desired = { .bits = b };
    F32 previous;
    object = old.value;
    switch (id)
    {
        case 0: previous.value = __atomic_fetch_fmaximum(&object, desired.value, order); break;
        case 1: previous.value = __atomic_fetch_fmaximum_num(&object, desired.value, order); break;
        case 2: previous.value = __atomic_fetch_fminimum(&object, desired.value, order); break;
        case 3: previous.value = __atomic_fetch_fminimum_num(&object, desired.value, order); break;
        default: previous.value = __atomic_exchange_n(&object, desired.value, order); break;
    }
    F32 now;
    now.value = object;
    return (u64)previous.bits * 0x100000001ul + now.bits;
}

static u64 f64(int id, u64 a, u64 b, int order)
{
    volatile double object;
    F64 old = { .bits = a };
    F64 desired = { .bits = b };
    F64 previous;
    object = old.value;
    switch (id)
    {
        case 0: previous.value = __atomic_fetch_fmaximum(&object, desired.value, order); break;
        case 1: previous.value = __atomic_fetch_fmaximum_num(&object, desired.value, order); break;
        case 2: previous.value = __atomic_fetch_fminimum(&object, desired.value, order); break;
        case 3: previous.value = __atomic_fetch_fminimum_num(&object, desired.value, order); break;
        default: previous.value = __atomic_exchange_n(&object, desired.value, order); break;
    }
    F64 now;
    now.value = object;
    return previous.bits * 31 + now.bits;
}

static u64 f16(int id, unsigned short a, unsigned short b, int order)
{
    H16 cell = { .bits = a };
    volatile _Float16* object = &cell.value;
    H16 desired = { .bits = b };
    H16 previous;
    switch (id)
    {
        case 0: previous.value = __atomic_fetch_fmaximum(object, desired.value, order); break;
        case 1: previous.value = __atomic_fetch_fmaximum_num(object, desired.value, order); break;
        case 2: previous.value = __atomic_fetch_fminimum(object, desired.value, order); break;
        default: previous.value = __atomic_fetch_fminimum_num(object, desired.value, order); break;
    }
    return (u64)previous.bits * 65536u + cell.bits;
}

long run(long x)
{
    static const unsigned ieee32[] = { 0, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc00123u, 0x7f800001u, 0xff80abcdu,
                                       1, 0x80000001u, 0x40200000u, 0xc0200000u };
    static const u64 ieee64[] = { 0, 0x8000000000000000ul, 0x3ff0000000000000ul, 0xbff0000000000000ul, 0x7ff0000000000000ul, 0xfff0000000000000ul,
                                  0x7ff8000000000000ul, 0xfff8000000000123ul, 0x7ff0000000000001ul, 0xfff00000abcd0000ul, 1, 0x8000000000000001ul,
                                  0x4004000000000000ul, 0xc004000000000000ul };
    static const unsigned short ieee16[] = { 0, 0x8000, 0x3c00, 0xbc00, 0x7c00, 0xfc00, 0x7e00, 0xfe23, 0x7c01, 0xfd0b, 1, 0x8001, 0x4100, 0xc100 };
    u64 h = (u64)x;
    for (int a = 0; a < 14; a += 1)
    {
        for (int b = 0; b < 14; b += 1)
        {
            const int order = (int)((a + b + x) % 6);
            for (int id = 0; id < 5; id += 1)
            {
                h = h * 1000003 + f32(id, ieee32[a], ieee32[b], order) + f64(id, ieee64[a], ieee64[b], order) * 3;
            }
            for (int id = 0; id < 4; id += 1)
            {
                h = h * 31 + f16(id, ieee16[a], ieee16[b], order);
            }
        }
    }
    return (long)h;
}
