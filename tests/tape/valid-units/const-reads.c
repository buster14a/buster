// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Const objects' reads whose conversions keep their values, or that aren't const objects' (#4584): the path writes them
// with warnings, as clang is quiet there.
static const int small = 100;
static const int table[3] = { 1, 2, 3 };
extern const int later;
const int later = 7;
static const unsigned wide = 4000000000u;
static int take(signed char c) { return c; }
long run(long x)
{
    char c = small;
    signed char d = table[2];
    unsigned char e = 0 ? 1 : table[1];
    int i = wide;
    short s = later;
    int j = small + 0;
    unsigned char f = x ? small : 1;
    const long y = x;
    return x + c + d + e + (i < 0) + s + j + f + take(small) + (char)y;
}
