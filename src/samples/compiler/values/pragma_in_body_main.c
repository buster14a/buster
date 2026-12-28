// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the functions of pragma_in_body.c give; the values suite builds this with clang.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

int pb_contract_default(void);
int pb_contract_on(void);
int pb_contract_off(void);
int pb_fenv(void);
double pb_bytes(void);
int pb_nested(void);
int pb_late(void);
int pb_places(int n);
int pb_fallback(void);
int pb_first(void);
int pb_opens(void);
int pb_inside(void);
int pb_own(void);
int pb_shuts(int n);
int pb_calls(void);
int pb_old_style();
int (*pb_returns_function(void))(void);
int pb_dead(void);
int pb_value(int x);
extern const int pb_after[13];

struct Pair
{
    char c;
    double d;
};

// Copies the bytes: P's own type is another structure.
double pb_read(const void* p)
{
    double d;
    memcpy(&d, (const char*)p + offsetof(struct Pair, d), sizeof(d));
    return d;
}

int main(void)
{
    printf("stdc %d %d %d %d %g\n", pb_contract_default(), pb_contract_on(), pb_contract_off(), pb_fenv(), pb_bytes());
    printf("nested %d late %d places %d fallback %d\n", pb_nested(), pb_late(), pb_places(3), pb_fallback());
    printf("first %d opens %d inside %d own %d shuts %d calls %d\n", pb_first(), pb_opens(), pb_inside(), pb_own(), pb_shuts(1), pb_calls());
    printf("old style %d returned %d dead %d value %d after", pb_old_style(1, 2L), pb_returns_function()(), pb_dead(), pb_value(3));
    for (int i = 0; i < 13; i++)
    {
        printf(" %d", pb_after[i]);
    }
    printf("\n");
    return 0;
}
