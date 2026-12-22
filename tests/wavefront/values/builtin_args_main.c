// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of builtin_args.c; check.sh builds this with clang.
#include <stdio.h>

struct ba_bits
{
    unsigned low : 3;
    int high : 7;
};

int ba_va_end_postinc(int, ...);
int ba_va_end_index(int, ...);
int ba_va_end_call(int, ...);
int ba_va_end_comma(int, ...);
int ba_va_end_plain(int, ...);
int ba_expect_postinc(int);
int ba_expect_condition(int);
int ba_expect_call(int, int);
int ba_expect_deep(int, int);
int ba_expect_nested(int, int);
int ba_expect_lvalues(int*, struct ba_bits*, signed char*);
long ba_expect_wide(long, long);
int ba_expect_long(int);
int ba_expect_unevaluated(int);
int ba_expect_plain(int, int);

int main(void)
{
    int p[2] = { 3, 4 };
    struct ba_bits s = { 5, -6 };
    signed char c[4] = { 1, 2, -3, 4 };
    printf("va_end %d %d %d %d %d\n", ba_va_end_postinc(1, 4), ba_va_end_index(1, 5), ba_va_end_call(1, 6),
           ba_va_end_comma(1, 7), ba_va_end_plain(1, 8));
    printf("expect %d %d %d %d %d\n", ba_expect_postinc(10), ba_expect_postinc(1), ba_expect_condition(5),
           ba_expect_call(6, 7), ba_expect_deep(9, 2));
    printf("expect %d %d %ld %d %d %d\n", ba_expect_nested(8, 3), ba_expect_lvalues(p, &s, c),
           ba_expect_wide(1l << 33, 5), ba_expect_long(6), ba_expect_unevaluated(3), ba_expect_plain(4, 9));
    return 0;
}
