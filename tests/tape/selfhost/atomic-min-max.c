// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: clang's atomic min and max (__atomic_fetch_min and _max, __atomic_min_fetch and _max_fetch), as
// foreign_link.c and foreign_debug_strings.c use them: the smaller or the larger of the object and the operand, in the
// object's width and signedness, the old value or the new. The orders are __ATOMIC_RELAXED's 0, __ATOMIC_ACQ_REL's 4
// and __ATOMIC_SEQ_CST's 5 (the in-process test has no predefined macros). run's values are clang -O0's.
static int small_signed = 5;
static unsigned int small_unsigned = 5u;
static long wide_signed = -7;
static unsigned long wide_unsigned = 0x8000000000000000ul;
long run(long x)
{
    const int i = (int)x;
    long result = __atomic_fetch_min(&small_signed, i, 0);
    result = result * 7 + __atomic_fetch_max(&small_unsigned, (unsigned int)i, 5);
    result = result * 7 + __atomic_min_fetch(&wide_signed, x * 3, 4);
    result = result * 7 + (long)(__atomic_max_fetch(&wide_unsigned, (unsigned long)x, 0) >> 32);
    (void)__atomic_fetch_max(&small_signed, 3, 0);
    __atomic_fetch_min(&wide_unsigned, 12ul, 0);
    result = result * 7 + small_signed + (long)small_unsigned + wide_signed + (long)wide_unsigned;
    small_signed = 5;
    small_unsigned = 5u;
    wide_signed = -7;
    wide_unsigned = 0x8000000000000000ul;
    return result;
}
