// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of case_range.c; the values suite builds this with clang.
#include <stdio.h>
int cr_int(int);
int cr_neg(int);
int cr_const(int);
int cr_multi(int);
int cr_uint(unsigned);
int cr_long(long);
int cr_ulong(unsigned long);
int cr_uchar(unsigned char);
int cr_converted(int);
int cr_converted_long(unsigned long);
int cr_empty(int);
int cr_empty_unsigned(unsigned long);
int cr_schar(signed char);
int cr_large(int);
int cr_nested(int, int);
int cr_bitfield_u3(unsigned);
int cr_bitfield_s4(int);
int cr_bitfield_ul20(unsigned long);
int cr_bitfield_ul33(unsigned long);

static void probes_int(const char* name, int (*fn)(int), const int* values, unsigned count)
{
    for (unsigned i = 0; i < count; i += 1)
    {
        printf("%s %d %d\n", name, values[i], fn(values[i]));
    }
}

int main(void)
{
    const int iv[] = { 0, 1, 2, 4, 5, 10, 11, 12, 13, 20, 21 };
    const int nv[] = { -6, -5, -4, -2, -1, 0, 1 };
    const int cv[] = { 1, 2, 3, 7, 8, 96, 97, 98, 99, 100 };
    const int mv[] = { -1, 0, 1, 2, 3, 4, 5, 6 };
    const int lv[] = { 999, 1000, 500000, 1000000, 1000001 };
    static const unsigned uv[] = { 0u, 1u, 3u, 4u, 3999999999u, 4000000000u, 4000000005u, 4000000006u, 4294967295u };
    static const long lg[] = { 4999999999L, 5000000000L, 5000000005L, 5000000010L, 5000000011L, -5000000011L,
                               -5000000010L, -5000000000L, -4999999999L, 0xffffffffL, 0x100000000L, 0x100000002L,
                               0x100000003L };
    static const unsigned long ulg[] = { 0UL, 1UL, 0xfffffffdUL, 0xfffffffeUL, 0xffffffffUL, 0x100000000UL,
                                         0x100000005UL, 0x100000006UL, 0xfffffffffffffffdUL, 0xfffffffffffffffeUL,
                                         0xffffffffffffffffUL };
    probes_int("int", cr_int, iv, sizeof iv / sizeof iv[0]);
    probes_int("neg", cr_neg, nv, sizeof nv / sizeof nv[0]);
    probes_int("const", cr_const, cv, sizeof cv / sizeof cv[0]);
    probes_int("multi", cr_multi, mv, sizeof mv / sizeof mv[0]);
    probes_int("large", cr_large, lv, sizeof lv / sizeof lv[0]);
    for (unsigned i = 0; i < sizeof uv / sizeof uv[0]; i += 1)
    {
        printf("uint %u %d\n", uv[i], cr_uint(uv[i]));
    }
    for (unsigned i = 0; i < sizeof lg / sizeof lg[0]; i += 1)
    {
        printf("long %ld %d\n", lg[i], cr_long(lg[i]));
    }
    for (unsigned i = 0; i < sizeof ulg / sizeof ulg[0]; i += 1)
    {
        printf("ulong %lu %d\n", ulg[i], cr_ulong(ulg[i]));
    }
    const int wv[] = { -9, -8, -7, -6, -5, -3, -2, -1, 0, 1, 2, 4, 5, 6, 7, 8 };
    static const unsigned long wlv[] = { 4UL, 5UL, 7UL, 8UL, 0x7ffffffffffffffdUL, 0x7ffffffffffffffeUL, 0x8000000000000000UL, 0xfffffffffffffffeUL,
                                         0xffffffffffffffffUL };
    probes_int("converted", cr_converted, wv, sizeof wv / sizeof wv[0]);
    for (unsigned i = 0; i < sizeof wlv / sizeof wlv[0]; i += 1)
    {
        printf("converted long %lu %d\n", wlv[i], cr_converted_long(wlv[i]));
    }
    const int ev[] = { 0, 1, 2, 4, 5, 9, 10, 15, 20, 21, 22, 30, 31 };
    static const unsigned long elv[] = { 0UL, 1UL, 5UL, 6UL, 0x7fffffffffffffffUL, 0x8000000000000000UL, 0x8000000000000001UL,
                                         0x8000000000000002UL, 0xffffffffffffffffUL };
    probes_int("empty", cr_empty, ev, sizeof ev / sizeof ev[0]);
    for (unsigned i = 0; i < sizeof elv / sizeof elv[0]; i += 1)
    {
        printf("empty unsigned %lu %d\n", elv[i], cr_empty_unsigned(elv[i]));
    }
    const int chv[] = { 249, 250, 253, 254, 255 };
    for (unsigned i = 0; i < sizeof chv / sizeof chv[0]; i += 1)
    {
        printf("uchar %d %d\n", chv[i], cr_uchar((unsigned char)chv[i]));
    }
    const int schv[] = { -11, -10, -5, -4 };
    for (unsigned i = 0; i < sizeof schv / sizeof schv[0]; i += 1)
    {
        printf("schar %d %d\n", schv[i], cr_schar((signed char)schv[i]));
    }
    const int av[] = { 0, 1, 2, 3, 4, 5 };
    const int bv[] = { 9, 10, 12, 13, 20, 22, 23 };
    for (unsigned i = 0; i < sizeof av / sizeof av[0]; i += 1)
    {
        for (unsigned j = 0; j < sizeof bv / sizeof bv[0]; j += 1)
        {
            printf("nested %d %d %d\n", av[i], bv[j], cr_nested(av[i], bv[j]));
        }
    }
    const unsigned b3v[] = { 0u, 1u, 6u, 7u };
    for (unsigned i = 0; i < sizeof b3v / sizeof b3v[0]; i += 1)
    {
        printf("bitfield u3 %u %d\n", b3v[i], cr_bitfield_u3(b3v[i]));
    }
    const int b4v[] = { -8, -4, -1, 0, 3, 7 };
    for (unsigned i = 0; i < sizeof b4v / sizeof b4v[0]; i += 1)
    {
        printf("bitfield s4 %d %d\n", b4v[i], cr_bitfield_s4(b4v[i]));
    }
    static const unsigned long b20v[] = { 0UL, 1UL, 0xfffffUL };
    for (unsigned i = 0; i < sizeof b20v / sizeof b20v[0]; i += 1)
    {
        printf("bitfield ul20 %lu %d\n", b20v[i], cr_bitfield_ul20(b20v[i]));
    }
    static const unsigned long b33v[] = { 0UL, 0xffffffffUL, 0x1ffffffffUL };
    for (unsigned i = 0; i < sizeof b33v / sizeof b33v[0]; i += 1)
    {
        printf("bitfield ul33 %lu %d\n", b33v[i], cr_bitfield_ul33(b33v[i]));
    }
    return 0;
}
