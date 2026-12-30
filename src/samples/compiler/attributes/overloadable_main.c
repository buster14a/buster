// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int ov_call_static(int x);
int ov_use_mix(int a, double b, long c);

int main(void)
{
    printf("static %d mix %d\n", ov_call_static(5), ov_use_mix(4, 6.5, 3L));
    return 0;
}
