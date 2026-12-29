// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

int un_check_chain(int x);
int un_check_parity(unsigned n);
int un_check_counter(void);
int un_check_table(int a, int b);
int un_check_pick(int x);
double un_check_vec(double x);
long un_check_va(void);
unsigned un_check_pack(void);
unsigned un_check_body_pragmas(void);
unsigned un_check_sizeof(void);
uint64_t un_check_packed_payloads(int x);
double un_check_kr(float x);
uint64_t un_check_inline(int x);

int main(void)
{
    printf("%d %d %d %d %d\n", un_check_chain(3), un_check_chain(-8), un_check_parity(10u), un_check_parity(7u), un_check_counter());
    printf("%d %d %d %d\n", un_check_table(6, 7), un_check_table(-2, 9), un_check_pick(5), un_check_pick(-11));
    printf("%.6f %.6f %ld %u %u\n", un_check_vec(1.25), un_check_vec(-7.5), un_check_va(), un_check_pack(), un_check_sizeof());
    printf("%llu %llu\n", (unsigned long long)un_check_packed_payloads(5), (unsigned long long)un_check_packed_payloads(-13));
    printf("%g %g\n", un_check_kr(3.0f), un_check_kr(-1.25f));
    printf("%u\n", un_check_body_pragmas());
    printf("%llu %llu\n", (unsigned long long)un_check_inline(3), (unsigned long long)un_check_inline(11));
    return 0;
}
