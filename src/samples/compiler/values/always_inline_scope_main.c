// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what always_inline_scope.c computes; the values suite builds this with clang.
int printf(const char* format, ...);
int sc_nested(int n);
int sc_loop(int n);
long sc_calls(int n);
int sc_released(void);
int sc_tags(int n);

int main(void)
{
    printf("%d\n", sc_nested(5));
    printf("%d\n", sc_nested(0));
    printf("%d\n", sc_loop(9));
    printf("%ld\n", sc_calls(9));
    printf("released %d\n", sc_released());
    printf("%d\n", sc_tags(2));
    return 0;
}
