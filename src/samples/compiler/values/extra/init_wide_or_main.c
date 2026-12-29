// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>
unsigned wo_errors(void);
int main(void)
{
    printf("%u\n", wo_errors());
    return 0;
}
