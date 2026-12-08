// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef int wide __attribute__((mode(TI)));
typedef float single __attribute__((mode(SF)));
typedef int word_t __attribute__((mode(word)));
long run(long x)
{
    return x + (long)sizeof(word_t);
}
