// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A unity unit: its three `#include "x.c"` lines make wavefront keep each plain static function back until
// something names it, as it does a static inline one in every unit (#4961).

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Only functions that nothing names call this one. It has no definition, so emitting any of them fails the link.
int un_never_defined(int x);

// Defer these across the included definitions. From the first parameter through the closing
// brace, the three lists with repeated additions are 63, 64 and 65 tokens long (#6506).
#define UN_SEVEN +x + x + x + x + x + x + x
#define UN_TWENTY_SEVEN UN_SEVEN UN_SEVEN UN_SEVEN + x + x + x + x + x + x
static inline int un_before(int x)
{
    return +x UN_TWENTY_SEVEN;
}

static inline int un_exact(int x)
{
    return x UN_TWENTY_SEVEN + 65535;
}

// Like un_exact this has 64 tokens, but 33 carry values. The last x
// would be lost if the writer tried to keep them all in one vector.
static inline unsigned long un_many(const unsigned long x)
{
    return x UN_TWENTY_SEVEN;
}

static inline int un_after(int x)
{
    return +x UN_TWENTY_SEVEN + 2;
}

static inline int un_high(int x)
{
    return x + 65536;
}

static inline double un_mixed(double a, int b, double c)
{
    return a + c * b;
}

// _Atomic and auto share a token kind. The parameter needs its original token data.
typedef _Atomic(int) UnAtomic;

static inline int un_atomic(_Atomic(int)* a, int b)
{
    return (*a += b) + _Generic(a, UnAtomic*: 11, default: 3000);
}

static inline int un_local(int x)
{
    _Atomic int value = x;
    return _Generic(&value, UnAtomic*: 7, default: 5000) + value;
}

static inline __attribute__((always_inline)) uint64_t un_wide(uint64_t a, int b)
{
    return a + (uint64_t)b * 0x100000005ULL;
}

static inline int un_unused(int x)
{
    return un_never_defined(x);
}

#include "unity_a.c"
#include "unity_b.c"
#include "unity_c.c"

uint64_t un_check_inline(int x)
{
    int (*volatile exact)(int) = un_exact;
    double (*volatile mix)(double, int, double) = un_mixed;
    UnAtomic a = 37;
    const int low = un_before(x) + 3 * exact(x) + 7 * un_after(x) + un_high(x) + un_atomic(&a, x);
    return un_wide((uint64_t)low, x) + un_many((unsigned)x) + (unsigned)un_local(x) +
           (uint64_t)(100.0 + mix(0.5, x, 2.5) + un_mixed(4.0, x, 0.25));
}
