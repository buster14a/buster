// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Mixed file-scope declarator lists (#5609): every declarator in a comma-separated list keeps its own function or
// object type and initializer, including function pointers, arrays of function pointers and pointers to arrays.

#include <stddef.h>

static int dl_twice(int a) { return a * 2; }
static int dl_triple(int a) { return a * 3; }
static int dl_arr[4] = { 1, 2, 3, 4 };

int dl_f1(void), dl_gx = 3;
static int dl_x = 5, dl_f2(void), dl_y = 6;
static int dl_f3(void), (*dl_pg)(int) = dl_twice;
static int (*dl_pg2)(int) = dl_twice, *(*dl_ph[2])(int);
static int dl_sb, (*dl_pc)[4];
static int dl_a = 7, dl_f4(void), dl_b = 8, *dl_pa = &dl_a, dl_arr2[3] = { 9, 10, 11 };
static int* dl_pf(int a) { static int s; s = a; return &s; }
static int dl_f5(void), dl_f6(void);
static const char dl_msg[] = { "dl" }, *dl_pmsg = dl_msg;
static int (*dl_parr[2])(int) = { dl_twice, dl_triple }, dl_after = 12;

int dl_f1(void) { return 1; }
static int dl_f2(void) { return 2; }
static int dl_f3(void) { return 3; }
static int dl_f4(void) { return 4; }
static int dl_f5(void) { return 5; }
static int dl_f6(void) { return 6; }

size_t dl_sizes[6];
int dl_setup(void)
{
    dl_sizes[0] = sizeof dl_pg;
    dl_sizes[1] = sizeof dl_ph;
    dl_sizes[2] = sizeof dl_pc;
    dl_sizes[3] = sizeof dl_parr;
    dl_sizes[4] = sizeof dl_msg;
    dl_sizes[5] = sizeof dl_after;
    dl_ph[0] = dl_pf;
    dl_ph[1] = dl_pf;
    dl_pc = &dl_arr;
    return 0;
}
int dl_call(void)
{
    return dl_pg(6) + dl_pg2(4) + dl_ph[1](3)[0] + dl_parr[1](2);
}
int dl_values(void)
{
    return dl_gx * 1000000 + dl_x * 10000 + dl_y * 100 + dl_after;
}
int dl_addr(void)
{
    return (*dl_pc)[2] + *dl_pa + dl_arr2[0] + dl_arr2[2] + dl_msg[1] + dl_pmsg[0] + dl_sb;
}
int dl_funcs(void)
{
    return dl_f1() + dl_f2() + dl_f3() + dl_f4() + dl_f5() + dl_f6();
}
