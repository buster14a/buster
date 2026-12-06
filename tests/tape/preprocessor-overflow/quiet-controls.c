// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define MAX 9223372036854775807LL
#define MIN (-MAX - 1)
#if MAX + 0 != MAX || MIN - 0 != MIN || MAX * 1 != MAX || -MAX != MIN + 1
#error signed boundaries
#endif
#if (~0ULL + 1ULL) != 0 || (0ULL - 1ULL) != ~0ULL || (~0ULL * 2ULL) != ~1ULL
#error unsigned wrap
#endif
#if -(1ULL << 63) != (1ULL << 63) || (-1LL << 63) != MIN || (1LL << 62) != 4611686018427387904LL
#error representable shifts and unsigned negation
#endif
#if 0 && (MAX + 1)
#error dead conjunction
#endif
#if 1 || ((MIN - 1) + (MAX * 2))
#else
#error dead disjunction
#endif
#if (1 ? 17 : -MIN) != 17 || (0 ? (MAX << 1) : 19) != 19 || (1 ? 23 : (2ULL << 63)) != 23
#error dead conditional arms
#endif
#if 1
#elif MAX + 1
#error skipped elif
#endif
#if 0
#if MAX + 1
#error skipped group
#endif
#endif

long run(long x)
{
    return x + 42;
}
