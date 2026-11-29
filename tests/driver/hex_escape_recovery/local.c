// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void use(void)
{
    int value __attribute__((deprecated("local\xg"))) = 0;
    value++;
    int next = missing_local;
}
