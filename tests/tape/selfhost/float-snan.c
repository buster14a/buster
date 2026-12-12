// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: a float's signaling NaN (__builtin_nansf, main_unit_check_builtins.c's payload table and main_unit_backend.c's
// truncation samples) kept signaling in a static and a local initializer, negated, passed, returned, in a member and a
// complex part; a conversion of one to a double, and of a double's to a float, quieted as clang's APFloat does. run's
// value is clang -O0's.

typedef unsigned int u32;
typedef unsigned long long u64;
static const float table[4] = { __builtin_nansf(""), -__builtin_nansf(""), __builtin_nanf("7"), __builtin_nansf("0x3") };
static const float converted = __builtin_nans("");
static const double widened = __builtin_nansf("");
struct S { float f; double d; };
static const struct S st = { __builtin_nansf("9"), __builtin_nansf("9") };
static u32 bits(float f) { union { float f; u32 b; } u = { f }; return u.b; }
static u64 dbits(double d) { union { double d; u64 b; } u = { d }; return u.b; }
static __attribute__((noinline)) u32 pass(float f) { return bits(f); }
static float ret(void) { return __builtin_nansf("0x2000000000000000"); }
long run(long x)
{
    const float local[5] = { __builtin_nansf(""), __builtin_nansf("5"), __builtin_nansf("0x7ffffffffffff"), __builtin_nansf("0x8000000000000"), __builtin_nansf("0x123456789abcdef0123") };
    float f = __builtin_nansf("1");
    double d = __builtin_nansf("1");
    float g = (float)__builtin_nans("1");
    _Complex float c = __builtin_nansf("4");
    u64 h = (u64)x;
    for (int i = 0; i < 4; i += 1)
    {
        h = h * 31 + bits(table[i]);
    }
    for (int i = 0; i < 5; i += 1)
    {
        h = h * 31 + bits(local[i]);
    }
    h = h * 31 + bits(converted);
    h = h * 31 + dbits(widened);
    h = h * 31 + bits(st.f) + dbits(st.d);
    h = h * 31 + pass(__builtin_nansf("2"));
    h = h * 31 + bits(ret());
    h = h * 31 + bits(f) + dbits(d) * 3 + bits(g) * 5;
    h = h * 31 + bits(__real__ c);
    return (long)h;
}
