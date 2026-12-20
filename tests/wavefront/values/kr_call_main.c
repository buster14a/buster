// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for kr_call.c (#5614).

#include <stdio.h>

void kr_report(void);
long kr_late(void);
float kr_late_half(void);

int main(void)
{
    kr_report();
    printf("late %ld %g\n", kr_late(), kr_late_half());
    return 0;
}
