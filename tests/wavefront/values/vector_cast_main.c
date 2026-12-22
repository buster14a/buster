// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of vector_cast.c; the values suite builds this with clang.
#include <stdio.h>

void vc_run(void);

void vc_report(const char* text, const void* value, int size)
{
    printf("%s:", text);
    for (int i = 0; i < size; i += 1)
    {
        printf("%s%02x", i % 8 == 0 ? " " : "", ((const unsigned char*)value)[i]);
    }
    printf("\n");
}

int main(void)
{
    vc_run();
    return 0;
}
