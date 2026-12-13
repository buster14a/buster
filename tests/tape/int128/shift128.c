// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shifts by a 128-bit count (#4246): a 128-bit operand by a runtime 128-bit count and by a constant one, a narrower
// integer by a runtime or a constant 128-bit count (its promoted type is the result's, the count's low half the
// shift's), and the compound forms of both, as clang -O0 and -O2 make them. Counts stay in the defined range.
long run(long x)
{
    __int128 n = (__int128)(x & 15) + 60;
    unsigned __int128 m = (unsigned __int128)(unsigned long)(x & 7) + 65;
    __int128 a = (__int128)1 << n;
    unsigned __int128 b = (unsigned __int128)3 << m;
    __int128 c = ((__int128)-16) >> n;
    unsigned __int128 d = (unsigned __int128)-1 >> m;
    __int128 n2 = (__int128)(x & 7) + 2;
    unsigned __int128 m2 = (unsigned __int128)(unsigned long)(x & 3) + 4;
    int e = 1 << n2;
    long f = -256 >> n2;
    unsigned long g = (unsigned long)-1 >> m2;
    long h = 5L << m2;
    __int128 v = 3;
    v <<= n;
    v >>= (__int128)64;
    unsigned __int128 u = (unsigned __int128)5;
    u <<= m;
    u >>= (unsigned __int128)65;
    int i = 1;
    i <<= n2;
    long j = -512;
    j >>= n2;
    unsigned long k = (unsigned long)-1;
    k >>= m2;
    __int128 p = (__int128)x << (__int128)70;
    int q = 5 << (__int128)3;
    long r = 512L >> (__int128)4;
    unsigned __int128 s = (unsigned __int128)(unsigned long)x >> (__int128)1;
    return (long)(a >> 64) + (long)(b >> 60) + (long)c * 3 + (long)(d >> 60) + e * 100000 +
           f * 1000 + (long)(g % 10000) + h % 100 + (long)(v >> 60) + (long)(u >> 60) +
           i * 100000 + j * 10 + (long)(k % 10000) + (long)(p >> 64) + q * 100 + r + (long)(s >> 64);
}
