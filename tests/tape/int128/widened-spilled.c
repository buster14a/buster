// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A value of at most 64 bits converted to __int128 or unsigned __int128, then spilled before its use by a call, a
// conditional or a || in the right operand, or by a call in a later argument (#4679). The path kept it as its low 64
// bits in a register, spilled 8 bytes and read 16 back: its high half was the frame's garbage. run's result is clang
// 23.1's at -O0 and -O2.
typedef unsigned __int128 u128;
typedef __int128 i128;

static int id(int x)
{
    return x;
}

static unsigned long mix(u128 v)
{
    return (unsigned long)v * 3u + (unsigned long)(v >> 64) * 7u;
}

static unsigned long take(i128 v, int k)
{
    return mix((u128)v) + (unsigned long)k;
}

static unsigned long take_unsigned(int k, u128 v, int j)
{
    return mix(v) * 5u + (unsigned long)(k + j);
}

long run(long x)
{
    unsigned u = (unsigned)x;
    long negative = -x - 2;
    int vz = x == 0;
    unsigned long q[2] = { (unsigned long)x, (unsigned long)x * 9 };
    unsigned long total = 0;
    total += mix((u128)u + id(3));
    total += mix((u128)u - id(7));
    total += mix((u128)u << id(70));
    total += mix((u128)negative << id(3));
    total += mix((i128)negative * id(3));
    total += mix((u128)q[1] | (u128)id(16));
    total += (u128)u < id(9);
    total += (i128)negative < id(-1000);
    total += mix((u128)u + (vz ? 1 : 3));
    total += mix((i128)negative + (vz || u));
    total += take((i128)negative, id(1));
    total += take((i128)u, id(2));
    total += take_unsigned(id(4), (u128)negative, id(5));
    return (long)(total % 1000000007u);
}
