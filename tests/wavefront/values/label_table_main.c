// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of label_table.c; the values suite builds this with clang.

#include <stdio.h>

struct Named
{
    int jumps;
};

int lt_early(int i);
int lt_gap(int i);
int lt_scalar(int change);
int lt_changed(int i, int change);
int lt_threaded(void);
int lt_address(void);
int lt_address_in_parentheses(int i);
int lt_read_twice(int i);
int lt_constant(int i, struct Named* named);
int lt_jumps_alone(const unsigned char* code);
void lt_fill(void);
int lt_short(int i);
int lt_volatile(int i);

int main(void)
{
    const int initial = lt_scalar(0);
    const int changed = lt_scalar(1);
    printf("scalar %d %d %d\n", initial, changed, lt_scalar(0));
    printf("gap %d %d %d\n", lt_gap(0), lt_gap(1), lt_gap(2));
    printf("early scalar %d\n", lt_early(4));
    for (int i = 0; i < 5; i += 1)
    {
        printf("early %d %d\n", i, lt_early(i));
    }
    const int first = lt_changed(0, 0);
    const int second = lt_changed(0, 1);
    printf("changed %d %d %d\n", first, second, lt_changed(0, 0));
    printf("leaves %d\n", lt_threaded());
    const int one = lt_address();
    printf("address %d %d\n", one, lt_address());
    printf("parentheses %d %d\n", lt_address_in_parentheses(0), lt_address_in_parentheses(1));
    printf("read %d %d\n", lt_read_twice(0), lt_read_twice(1));
    struct Named named = { 0 };
    const int a = lt_constant(0, &named);
    const int c = lt_constant(2, &named);
    printf("constant %d %d %d\n", a, c, lt_constant(1, &named));
    printf("jumps %d\n", lt_jumps_alone((const unsigned char[]){ 1, 2, 1, 2, 0 }));
    lt_fill();
    const int third = lt_short(2);
    lt_fill();
    printf("short %d %d %d %d\n", lt_short(3), third, lt_short(0), lt_short(1));
    printf("volatile %d %d\n", lt_volatile(0), lt_volatile(1));
    return 0;
}
