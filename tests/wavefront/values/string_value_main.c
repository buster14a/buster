// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the size and bytes of every object of string_value.c; the values suite builds this with clang.
#include <stddef.h>
#include <stdio.h>

void sv_globals(void);
void sv_statics(void);
void sv_locals(void);
void sv_run_time(int x);

void sv_report(const char* name, const void* bytes, size_t size)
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
    sv_globals();
    sv_statics();
    sv_locals();
    sv_run_time(1);
    return 0;
}
