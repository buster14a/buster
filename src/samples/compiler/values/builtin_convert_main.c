// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls builtin_convert.c's functions and prints a checksum for each builtin and type. No operand is one whose conversion or bit scan C
// leaves undefined. The units need BMI and BMI2, as the compiler itself does, and what calls ia32_kmovq or ia32_kortestzdi needs AVX-512 BW. A CPU
// without that, which the compiler's AVX2 build is for (#6270), leaves it out.
#include "builtin_convert.h"
#include <stdio.h>
#include <string.h>

extern const BcCase bc_cases[];
extern long long bc_fields(const BcFields* p);
extern int bc_expect(int i, unsigned u, double d, __int128 x, long* out);
extern long long bc_shifts(const void* v, long far, double two);
extern long long bc_deep(long a, long b, double d, const void* v);

// Writes the K-th value of a type's group into OPERAND. False past the last one.
static int put(const char* type, int group, int k, void* operand)
{
    static const long signed_values[] = { 1, 8, 65, 127, -1, -2, -128 };
    static const long unsigned_values[] = { 1, 8, 65, 127, 200, 255 };
    static const long wide_values[] = { 1, 65, -1, -2, 0x700000004, (long)0x8000000000000001u, 0x7fffffffffffffff };
    static const double floating_values[] = { 1, 8, 7.75, 63.5, 1025, 60000.25 };
    static const int counts[] = { 1, 7, 6, 7, 6 };
    const long integer = group == BC_TRUTH ? 1 : group == BC_SIGNED ? signed_values[k % 7] : group == BC_UNSIGNED ? unsigned_values[k % 6] : wide_values[k % 7];
    const double floating = floating_values[k % 6];
#define PUT(t, type_name, unused)                                                            \
    if (strcmp(type, #t) == 0)                                                               \
    {                                                                                        \
        const type_name v = group == BC_FLOATING ? (type_name)floating : (type_name)integer; \
        memcpy(operand, &v, sizeof(v));                                                      \
    }
    BC_TYPES(PUT)
    if (strcmp(type, "x") == 0 && k == 1)
    {
        const __int128 v = ((__int128)5 << 64) + 12;
        memcpy(operand, &v, sizeof(v));
    }
    return k < counts[group];
}

int main(void)
{
    const int masks = __builtin_cpu_supports("avx512bw") != 0;
    for (const BcCase* c = bc_cases; c->call != 0; c += 1)
    {
        _Alignas(32) char operand[32] = { 0 };
        unsigned long long sum = 0;
        const int runs = masks || strncmp(c->builtin, "ia32_k", 6) != 0;
        for (int k = 0; runs && put(c->type, c->group, k, operand); k += 1)
        {
            sum = sum * 1099511628211u + (unsigned long long)c->call(operand);
        }
        printf("%s %s %llx\n", c->builtin, c->type, sum);
    }
    const BcFields fields = { 5, -3, 1, -77777, 0x9000000001 };
    printf("%llx\n", masks ? (unsigned long long)bc_fields(&fields) : 0);
    static const int is[4] = { -1, 0, 2, 7 };
    for (int k = 0; k < 4; k += 1)
    {
        long out[5];
        const int n = bc_expect(is[k], (unsigned)k * 4u, 2.5 + k, (__int128)k << 64, out);
        printf("%d %lx %lx %lx %lx %lx\n", n, out[0], out[1], out[2], out[3], out[4]);
    }
    _Alignas(64) char a[64];
    for (int i = 0; i < 64; i += 1)
    {
        a[i] = (char)(i * 7 + 3);
    }
    static const long ds[3] = { 3, 77, 60000 };
    for (int k = 0; k < 3; k += 1)
    {
        printf("%llx\n", (unsigned long long)bc_shifts(a + 16 * k, (1L << 32) | (k * 20), 2.9 + k));
        printf("%llx\n", masks ? (unsigned long long)bc_deep(is[k] * 12345L, 987654321L * k + 1, (double)ds[k] + 0.5, a + 16 * k) : 0);
    }
    return 0;
}
