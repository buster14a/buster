// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#if (2ULL << 63) == 0
#define CHOSEN 42
#else
#define CHOSEN 0
#endif

long run(long x)
{
    return x + CHOSEN;
}
