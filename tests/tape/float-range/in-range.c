// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4297: constants just inside each integer bound fold to the value a host conversion gives, and the
// fold of a value just past a bound is left to the full pipeline (out-of-range.c).
long run(long x)
{
    unsigned long r = (unsigned long)x;
    r = r * 31 + (unsigned long)(long long)(0x1p63 - 2048.0);
    r = r * 31 + (unsigned long)(long long)-0x1p63;
    r = r * 31 + (unsigned long)(long long)(-0x1p63 + 2048.0);
    r = r * 31 + (unsigned long long)(0x1p64 - 4096.0);
    r = r * 31 + (unsigned long long)-0.5;
    r = r * 31 + (unsigned long long)-0.999;
    r = r * 31 + (unsigned long long)(0x1p62);
    r = r * 31 + (unsigned long)(long long)(0x1p63L - 1.0L);
    r = r * 31 + (unsigned long)(long long)-0x1p63L;
    r = r * 31 + (unsigned long long)(0x1p64L - 1.0L);
    r = r * 31 + (unsigned long)(unsigned int)(0x1p31 + 0.75);
    return (long)r;
}
