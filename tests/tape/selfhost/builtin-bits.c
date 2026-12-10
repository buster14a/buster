// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_clrsb, clrsbl and clrsbll (c_tape_values.c's counts of sign bits) and
// __builtin_frame_address(0) (c_tape_debug_test.c's stack bounds), each of values the path doesn't know. run's values
// are clang -O0's.
long run(long x)
{
    long long wide = (long long)((unsigned long long)x << 40);
    long narrow = -x - 1;
    int small = (int)x * 1000;
    int sign = (int)(x >> 63);
    int counts = __builtin_clrsb(small) + __builtin_clrsb(sign) * 100 + __builtin_clrsb(~sign) * 10000;
    long counts_l = __builtin_clrsbl(narrow) + (long)__builtin_clrsbll(wide) * 100;
    char local = 0;
    void* frame = __builtin_frame_address(0);
    long above = (char*)frame > &local;
    // A discarded call, which clang doesn't question (the builtin isn't const), and values whose sign bit and the bit
    // after it differ.
    __builtin_frame_address(0);
    long long top = (long long)(((unsigned long long)x << 62) ^ 0x8000000000000000ull);
    int top_narrow = (int)(((unsigned)x << 30) ^ 0x80000000u);
    long counts_top = __builtin_clrsbll(top) + __builtin_clrsb(top_narrow) * 100L;
    return counts * 1000000L + counts_l * 10 + above + counts_top * 1000000000000L;
}
