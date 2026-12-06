// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define MAX 9223372036854775807LL
#define ADD +
#if 0
#elif MAX ADD 1 < 0
#define CHOSEN 42
#else
#define CHOSEN 0
#endif

long run(long x)
{
    return x + CHOSEN;
}
