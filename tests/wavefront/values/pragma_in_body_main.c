// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the functions of pragma_in_body.c give; the values suite builds this with clang.
#include <stdio.h>

int pb_contract_default(void);
int pb_contract_on(void);
int pb_contract_off(void);
int pb_fenv(void);
double pb_bytes(void);
int pb_nested(void);
int pb_late(void);
int pb_places(int n);
int pb_fallback(void);

struct Pair
{
    char c;
    double d;
};

double pb_read(const void* p)
{
    return ((const struct Pair*)p)->d;
}

int main(void)
{
    printf("stdc %d %d %d %d %g\n", pb_contract_default(), pb_contract_on(), pb_contract_off(), pb_fenv(), pb_bytes());
    printf("nested %d late %d places %d fallback %d\n", pb_nested(), pb_late(), pb_places(3), pb_fallback());
    return 0;
}
