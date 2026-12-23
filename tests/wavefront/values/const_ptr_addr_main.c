// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of const_ptr_addr.c; the values suite builds this with clang.
#include <stdio.h>

void cp_addresses(int n, long v);

void cp_report(const char* text, long value)
{
    printf("%s = %ld\n", text, value);
}

int main(void)
{
    cp_addresses(3, 6);
    return 0;
}
