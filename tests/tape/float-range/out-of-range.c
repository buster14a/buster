// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4297: a constant past a conversion's range, in a branch that is not taken, is compiled without the host's
// conversion of it, which is undefined past the bounds. Each is one ulp past its bound, or past a 64-bit range.
long run(long x)
{
    long r = x;
    if (x > 1000)
    {
        r = (long long)0x1p63;
        r += (long long)(-0x1p63 - 4096.0);
        r += (unsigned long long)0x1p64;
        r += (unsigned long long)-1.0;
        r += (unsigned long long)(0x1p64L);
        r += (long long)0x1p63L;
    }
    return r;
}
