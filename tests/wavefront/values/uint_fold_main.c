// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function and object of uint_fold.c; the values suite builds this with clang.
#include <stdio.h>
extern const long uf_long[48];
extern const unsigned long uf_ulong;
extern const long long uf_llong;
extern const unsigned uf_uint;
extern const int uf_int;
extern const short uf_short;
extern const char uf_size1[3];
extern const char uf_size2[15];
extern const long uf_enums[3];
int uf_case(long);
int uf_case_uint(unsigned);
int uf_case_int(int);
int main(void)
{
    for (unsigned i = 0; i < 48; i += 1)
    {
        printf("long %u %ld\n", i, uf_long[i]);
    }
    printf("scalars %lu %lld %u %d %d sizes %zu %zu\n", uf_ulong, uf_llong, uf_uint, uf_int, uf_short, sizeof uf_size1, sizeof uf_size2);
    printf("enums %ld %ld %ld\n", uf_enums[0], uf_enums[1], uf_enums[2]);
    const long probes[] = { 4294967295, 4294967199, 4294967293, -1, -97, -3, 4294967200, 0x123456789L, 7, 0 };
    for (unsigned i = 0; i < sizeof probes / sizeof probes[0]; i += 1)
    {
        printf("case %ld %d\n", probes[i], uf_case(probes[i]));
    }
    const unsigned uprobes[] = { 4294967295u, 4294967294u, 2147483647u, 0u };
    for (unsigned i = 0; i < 4; i += 1)
    {
        printf("case_uint %u %d\n", uprobes[i], uf_case_uint(uprobes[i]));
    }
    printf("case_int %d %d %d\n", uf_case_int(1), uf_case_int(-1), uf_case_int(0));
    return 0;
}
