// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of switch_table.c; check.sh builds this with clang.
#include <stdio.h>
int st_dense(int);
int st_nodefault(int);
int st_neg(int);
int st_mid(int);
int st_uint(unsigned);
int st_uchar(unsigned char);
int st_short(short);
int st_long(long);
int st_long_neg(long);
int st_long_small(long);
int st_ulong(unsigned long);
int st_fall(int);
int st_nested(int, int);
int st_density_in(int);
int st_density_out(int);
int st_three(int);
int st_ranges(int);
int st_max(int);
int st_over(int);
int st_enum(unsigned);

static void probes_int(const char* name, int (*fn)(int), int lo, int hi)
{
    for (int v = lo; v <= hi; v += 1)
    {
        printf("%s %d %d\n", name, v, fn(v));
    }
}

int main(void)
{
    static const int edges[] = { -2147483647 - 1, -2147483647, -65536, -1, 0, 1, 65536, 2147483646, 2147483647 };
    probes_int("dense", st_dense, 0, 12);
    probes_int("nodefault", st_nodefault, -2, 7);
    probes_int("mid", st_mid, -6, 9);
    probes_int("fall", st_fall, 8, 16);
    probes_int("density_in", st_density_in, -2, 42);
    probes_int("density_out", st_density_out, -2, 42);
    probes_int("three", st_three, -1, 5);
    probes_int("ranges", st_ranges, 98, 103);
    probes_int("ranges", st_ranges, 197, 205);
    probes_int("ranges", st_ranges, 398, 403);
    for (unsigned v = 5u; v < 15u; v += 1u)
    {
        printf("enum %u %d\n", v, st_enum(v));
    }
    for (unsigned i = 0; i < sizeof edges / sizeof edges[0]; i += 1)
    {
        printf("edges %d %d %d %d %d %d %d\n", edges[i], st_dense(edges[i]), st_mid(edges[i]), st_neg(edges[i]),
               st_ranges(edges[i]), st_max(edges[i]), st_over(edges[i]));
    }
    for (int k = 0; k < 4; k += 1)
    {
        printf("neg %d %d\n", -2147483647 - 1 + k, st_neg(-2147483647 - 1 + k));
        printf("neg %d %d\n", -2147483644 + k, st_neg(-2147483644 + k));
    }
    for (unsigned v = 4294967288u; v != 0u; v += 1u)
    {
        printf("uint %u %d\n", v, st_uint(v));
    }
    printf("uint 0 %d\n", st_uint(0u));
    printf("uint 6 %d\n", st_uint(6u));
    for (int v = 0; v < 256; v += 1)
    {
        printf("uchar %d %d\n", v, st_uchar((unsigned char)v));
    }
    for (int v = -32768; v < -32760; v += 1)
    {
        printf("short %d %d\n", v, st_short((short)v));
    }
    printf("short 32767 %d\n", st_short(32767));
    for (long v = 4999999998L; v < 5000000009L; v += 1)
    {
        printf("long %ld %d\n", v, st_long(v));
    }
    printf("long %ld %d\n", 705032704L, st_long(705032704L));
    printf("long %ld %d\n", -5000000000L, st_long(-5000000000L));
    for (long k = 0; k < 6; k += 1)
    {
        const long v = -9223372036854775807L - 1L + k;
        printf("long_neg %ld %d\n", v, st_long_neg(v));
    }
    printf("long_neg %ld %d\n", 9223372036854775807L, st_long_neg(9223372036854775807L));
    printf("long_neg %ld %d\n", 0L, st_long_neg(0L));
    for (long v = -4; v < 6; v += 1)
    {
        printf("long_small %ld %d\n", v, st_long_small(v));
    }
    printf("long_small %ld %d\n", 4294967296L, st_long_small(4294967296L));
    printf("long_small %ld %d\n", 4294967297L, st_long_small(4294967297L));
    printf("long_small %ld %d\n", -4294967296L, st_long_small(-4294967296L));
    for (unsigned long v = 0xfffffffffffffff8UL; v != 0UL; v += 1UL)
    {
        printf("ulong %lu %d\n", v, st_ulong(v));
    }
    printf("ulong 0 %d\n", st_ulong(0UL));
    printf("ulong 4294967294 %d\n", st_ulong(4294967294UL));
    for (int a = -1; a < 6; a += 1)
    {
        for (int b = 0; b < 13; b += 1)
        {
            printf("nested %d %d %d\n", a, b, st_nested(a, b));
        }
    }
    for (int v = -11; v < 4115; v += 1)
    {
        printf("max %d %d %d\n", v, st_max(v), st_over(v));
    }
    return 0;
}
