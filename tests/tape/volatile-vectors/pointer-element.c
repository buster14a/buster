// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An element read through a pointer to a volatile vector (#4722): clang reads the vector whole, which the full pipeline
// refuses ("unsupported: element access through volatile vectors"), so the unit leaves the tape path.
typedef float V4 __attribute__((vector_size(16)));
int run(void)
{
    V4 local = { 1, 2, 3, 4 };
    volatile V4* p = &local;
    return (int)(*p)[2] - 3;
}
