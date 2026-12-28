// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of asm_ident.c; the values suite builds this with clang and compiles the fixture as strict C17.
#include <stdio.h>

extern int ai_use(int);
extern int ai_call(int (*)(int), int);
extern int ai_use_rename(int);
extern int ai_macro_use(void);
extern int ai_macro_body(void);
extern int ai_typeof(int (*)(int), int);

int ai_twice(int x)
{
    return x * 2;
}

int ai_real_impl(int v)
{
    return v + 23;
}

int main(void)
{
    printf("%d %d %d %d %d %d\n", ai_use(-7), ai_call(ai_twice, 9), ai_use_rename(5), ai_macro_use(), ai_macro_body(), ai_typeof(ai_twice, 9));
    return 0;
}
