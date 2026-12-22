// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function and object of char_const.c; the values suite builds this with clang.
#include <stdio.h>
long cc_expr(int);
int cc_count(void);
int cc_case(long);
int cc_types(int);
int cc_types_count(void);
unsigned cc_pp(void);
extern const long cc_init_long[17];
extern const int cc_init_int[6];
extern const short cc_init_short[4];
extern const unsigned short cc_init_ushort[3];
extern const signed char cc_init_schar[3];
extern const long cc_scalar_a;
extern const unsigned long cc_scalar_b;
extern const long cc_scalar_c;
extern const long cc_scalar_d;
extern const long cc_scalar_e;
extern const struct
{
    long x;
    unsigned short y;
    char z;
    unsigned int w;
} cc_init_struct;
extern const long cc_init_long_run[19];
extern const long cc_init_enum[2];
extern const int cc_init_enums[3];
int main(void)
{
    for (int i = 0; i < cc_count(); i += 1)
    {
        printf("expr %d %ld\n", i, cc_expr(i));
    }
    const long probes[] = { 256, 0x12345, 0xe9, 0x1F600, -1, 24930, 0x12346, 65535, -2, 255, 0 };
    for (unsigned i = 0; i < sizeof probes / sizeof probes[0]; i += 1)
    {
        printf("case %ld %d\n", probes[i], cc_case(probes[i]));
    }
    for (unsigned i = 0; i < 17; i += 1)
    {
        printf("init_long %u %ld\n", i, cc_init_long[i]);
    }
    for (unsigned i = 0; i < 6; i += 1)
    {
        printf("init_int %u %d\n", i, cc_init_int[i]);
    }
    for (unsigned i = 0; i < 4; i += 1)
    {
        printf("init_short %u %d\n", i, cc_init_short[i]);
    }
    for (unsigned i = 0; i < 3; i += 1)
    {
        printf("init_ushort %u %u init_schar %d\n", i, cc_init_ushort[i], cc_init_schar[i]);
    }
    printf("scalars %ld %lu %ld %ld %ld\n", cc_scalar_a, cc_scalar_b, cc_scalar_c, cc_scalar_d, cc_scalar_e);
    printf("struct %ld %u %d %u\n", cc_init_struct.x, cc_init_struct.y, cc_init_struct.z, cc_init_struct.w);
    for (unsigned i = 0; i < 19; i += 1)
    {
        printf("init_long_run %u %ld\n", i, cc_init_long_run[i]);
    }
    printf("enum sizes %ld %ld enums %d %d %d\n", cc_init_enum[0], cc_init_enum[1], cc_init_enums[0], cc_init_enums[1], cc_init_enums[2]);
    for (int i = 0; i < cc_types_count(); i += 1)
    {
        printf("types %d %d\n", i, cc_types(i));
    }
    printf("pp 0x%x\n", cc_pp());
    return 0;
}
