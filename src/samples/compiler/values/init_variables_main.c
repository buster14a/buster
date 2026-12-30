// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for init_variables.c (#6202): each form with several arguments, and how often the lists have called.
#include <stdio.h>

extern int iv_calls;
unsigned long iv_split(int which, int a, int b);
unsigned long iv_again(int a);
unsigned long iv_lanes(int which, int a, int b);
unsigned long iv_records(int which, int a, int b);
long iv_const_objects(int x);
long iv_answers(int which, int x);

int main(void)
{
    static const int args[4][2] = { { 0, 0 }, { 1, 2 }, { 5, -3 }, { -7, 11 } };
    for (int which = 0; which < 11; which += 1)
    {
        printf("split %d:", which);
        for (int i = 0; i < 4; i += 1)
        {
            printf(" %lx", iv_split(which, args[i][0], args[i][1]));
        }
        printf(" calls %d\n", iv_calls);
    }
    printf("again: %lx %lx calls %d\n", iv_again(1), iv_again(-4), iv_calls);
    for (int which = 0; which < 7; which += 1)
    {
        printf("lanes %d:", which);
        for (int i = 0; i < 4; i += 1)
        {
            printf(" %lx", iv_lanes(which, args[i][0], args[i][1]));
        }
        printf(" calls %d\n", iv_calls);
    }
    for (int which = 0; which < 5; which += 1)
    {
        printf("records %d: %lx %lx\n", which, iv_records(which, 1, 2), iv_records(which, -7, 11));
    }
    printf("const objects: %ld %ld\n", iv_const_objects(0), iv_const_objects(3));
    for (int which = 0; which < 6; which += 1)
    {
        printf("answers %d: %ld %ld calls %d\n", which, iv_answers(which, 0), iv_answers(which, 1), iv_calls);
    }
    return 0;
}
