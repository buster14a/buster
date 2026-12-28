// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of attr_place.c; the values suite builds this with clang.
#include <stdio.h>

void ap_run(void (*emit)(const char* name, int size, int align));

static void ap_print(const char* name, int size, int align)
{
    printf("%s %d %d\n", name, size, align);
}

int main(void)
{
    ap_run(ap_print);
    return 0;
}
