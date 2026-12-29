// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of loop_return.c and prints what they return and how many steps their loops made. A loop that a `return` doesn't leave
// ends at the alarm.
#include <stdio.h>
#include <unistd.h>

extern int lr_steps;
struct LrPair { long a, b, c; };
int lr_while(int), lr_while_tested(int), lr_for(int), lr_for_declared(int), lr_find_value(int), lr_switch(int), lr_labels(int), lr_known(int), lr_known_else(int);
int lr_inlined(int), lr_plain(int), lr_do(int), lr_braces(int), lr_block(int), lr_if(int), lr_only_switch(int);
void lr_find(int), lr_nested(int), lr_nested_while(int), lr_default(int), lr_else(int), lr_last_if(int), lr_after_loop(int);
double lr_double(int);
_Bool lr_bool(int);
struct LrPair lr_pair(int);

int main(void)
{
    static int (*const values[])(int) = {
        lr_while, lr_while_tested, lr_for, lr_for_declared, lr_find_value, lr_switch, lr_labels, lr_known, lr_known_else,
        lr_inlined, lr_plain, lr_do, lr_braces, lr_block, lr_if, lr_only_switch,
    };
    static void (*const plain[])(int) = { lr_find, lr_nested, lr_nested_while, lr_default, lr_else, lr_last_if, lr_after_loop };
    alarm(5);
    for (int x = 0; x < 8; x += 1)
    {
        for (unsigned f = 0; f < sizeof values / sizeof values[0]; f += 1)
        {
            lr_steps = 0;
            const int value = values[f](x);
            printf("%d/%d ", value, lr_steps);
        }
        for (unsigned f = 0; f < sizeof plain / sizeof plain[0]; f += 1)
        {
            lr_steps = 0;
            plain[f](x);
            printf("%d ", lr_steps);
        }
        lr_steps = 0;
        const double d = lr_double(x);
        const int b = lr_bool(x);
        const struct LrPair p = lr_pair(x);
        printf("%g %d %ld %ld %ld %d\n", d, b, p.a, p.b, p.c, lr_steps);
    }
    return 0;
}
