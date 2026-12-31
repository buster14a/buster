// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the size and bytes of every object of paren_str.c; the values suite builds this with clang.
#include <stddef.h>
#include <stdio.h>

void ps_globals(void);
void ps_locals(int x);
void ps_wrapped_locals(int x);
void ps_parts(void);
unsigned long ps_sum(void);

void ps_report(const char* name, const void* bytes, size_t size)
{
    const unsigned char* const b = bytes;
    printf("%s %zu", name, size);
    for (size_t i = 0; i < size; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

int main(void)
{
    ps_globals();
    ps_locals(1);
    ps_wrapped_locals(1);
    ps_parts();
    printf("sum %lu\n", ps_sum());
    return 0;
}
