// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Drives aligned_compound.c at every stack depth modulo 128 and reports misalignment count and value checksum.
#include <stdint.h>
#include <stdio.h>

typedef int (*AcCheck)(const void* p, unsigned long align, int value);

struct Ac64
{
    _Alignas(64) int k;
};

extern int ac_forms(AcCheck chk, int n);
extern int ac_places(AcCheck chk, int n);
extern int ac_variadic(AcCheck chk, int n, ...);
extern int ac_big_args(AcCheck chk, long a1, long a2, long a3, long a4, long a5,
                       long s1, long s2, long s3, long s4, long s5, long s6, long s7,
                       long s8, long s9, long s10, long s11, long s12, long s13, long s14);
extern int ac_realigned(AcCheck chk, int n);
extern int ac_aligned_param(AcCheck chk, int n);
extern int ac_goto_reentry(AcCheck chk, int n);
extern int ac_vla_rec(AcCheck chk, int depth, int n);
extern int ac_file_scope(AcCheck chk);

static unsigned long ac_misaligned = 0;
static unsigned long ac_count = 0;

static int ac_check(const void* p, unsigned long align, int value)
{
    ac_count += 1;
    unsigned long mod = (unsigned long)((uintptr_t)p % align);
    if (mod != 0)
    {
        ac_misaligned += 1;
    }
    return value + (int)mod;
}

__attribute__((noinline)) static long ac_at_depth(int d)
{
    volatile char below[d * 16 + 16];
    below[0] = (char)d;
    long sum = 0;
    sum = sum * 3 + ac_forms(ac_check, d + 1);
    sum = sum * 3 + ac_places(ac_check, d + 2);
    sum = sum * 3 + ac_variadic(ac_check, d + 3, d + 7);
    sum = sum * 3 + ac_big_args(ac_check, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 + d);
    sum = sum * 3 + ac_realigned(ac_check, d + 4);
    sum = sum * 3 + ac_aligned_param(ac_check, d + 5);
    sum = sum * 3 + ac_goto_reentry(ac_check, d + 6);
    sum = sum * 3 + ac_vla_rec(ac_check, 3, d + 7);
    return sum + below[0];
}

int main(void)
{
    long total = ac_file_scope(ac_check);
    for (int d = 0; d < 8; d += 1)
    {
        total = total * 5 + ac_at_depth(d);
    }
    printf("%lu %lu %ld\n", ac_count, ac_misaligned, total);
    return ac_misaligned != 0 ? 1 : 0;
}
