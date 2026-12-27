// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for the variadic long-double argument conversion fixture (#5575). The input values
// live here so every caller build loads them at run time; the values suite links this harness with every pairing of
// variadic_long_double_callee.c and variadic_long_double_caller.c built by wavefront, clang and gcc.

#include <float.h>
#include "variadic_long_double.h"

static const struct VldIn vld_in = {
    .s64 = {
        9007199254740993LL, -9007199254740993LL, -1234567890123LL, 0LL, 1LL, -1LL,
        9223372036854775807LL, -9223372036854775808LL, 123456789LL, -987654321LL,
    },
    .u64 = {
        18446744073709551615ULL, 9007199254740993ULL, 0x8000000000000000ULL, 1ULL, 0ULL,
        0x7fffffffffffffffULL, 12345678901234567890ULL, 0x123456789abcdef0ULL, 42ULL, 99ULL,
    },
    .s32 = { 2147483647, -2147483648, 123456789, -123456789, 7, -8, 0, 1 },
    .u32 = { 4294967295u, 3000000000u, 1u, 0x80000000u, 42u, 0u, 7u, 8u },
    .f = { 0.1f, -2.5f, 16777217.0f, 1e-30f, 3.40282347e+38f, 0.0f },
    .d = { 0.1, -1.0 / 3.0, 1.5, 1e300, 5e-324, 0.0 },
    .ld = {
        1.5L,
        0.1L,
        9007199254740993.0L,
        18446744073709551615.0L,
        1e4000L,
        0x1p-16445L,
        -9007199254740993.0L,
        -9223372036854775808.0L,
        9223372036854775807.0L,
        -2147483648.0L,
        4294967295.0L,
        0.999999999999L,
        -123456789.75L,
        3000000000.5L,
        0x1p100L,
        -0x1p100L,
        LDBL_MAX,
        LDBL_MIN,
        LDBL_EPSILON,
        0.0L,
    },
    .s128 = {
        ((VldS128)1 << 100) + 12345,
        -(((VldS128)1 << 100) + 6789),
        (VldS128)1 << 126,
        -((VldS128)1 << 126),
    },
    .u128 = {
        ((VldU128)1 << 120) + 98765,
        ((VldU128)1 << 127) + 54321,
        (VldU128)1 << 100,
        0,
    },
};

int main(void)
{
    vld_report(&vld_in);
    return 0;
}
