// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define MIN (-9223372036854775807LL - 1)
#if -MIN == MIN
#define CHOSEN 42
#else
#define CHOSEN 0
#endif

long run(long x)
{
    return x + CHOSEN;
}
