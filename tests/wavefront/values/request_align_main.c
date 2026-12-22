// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of request_align.c; the values suite builds this with clang.
#include <stdio.h>

typedef void (*RaEmit)(const char* name, unsigned long value);

void ra_layout(RaEmit e);
void ra_globals(RaEmit e);
void ra_locals(RaEmit e);

static void ra_print(const char* name, unsigned long value)
{
    printf("%s %lu\n", name, value);
}

int main(void)
{
    ra_layout(ra_print);
    ra_globals(ra_print);
    ra_locals(ra_print);
    return 0;
}
