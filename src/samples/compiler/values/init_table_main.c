// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

unsigned long long bt_check(void);

int main(void)
{
    printf("%llu\n", bt_check());
    return 0;
}
