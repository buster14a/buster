// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Comparisons of integers of different signs -Wextra is quiet on (#4250): the signed operand a narrower unsigned type's
// value, a truth, a constant that isn't negative; an == with an unsigned constant the int's sign doesn't reach; a long
// beside an unsigned, whose common type is long; and an int's < 0u, clang's tautology of an unsigned zero. Written.
int sign_compare_quiet(unsigned char c, unsigned u, int i, long l, unsigned long w)
{
    return (c < u) + ((i < 3) < w) + (5 < u) + (i == 7u) + (l < u) + (i < 0u);
}
