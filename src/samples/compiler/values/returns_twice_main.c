// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The harness of returns_twice.c: rt_mark is _setjmp under another name, which gets the caller's frame because it only jumps there.
#include <stdio.h>

extern int rt_known(int x);
extern int rt_declared(int x);
__asm__(".text\n.globl rt_mark\n.type rt_mark, @function\nrt_mark:\n\tjmp _setjmp@PLT\n.size rt_mark, .-rt_mark\n");

__attribute__((noinline)) int rt_id(int x)
{
    __asm__ volatile("" : "+r"(x));
    return x;
}

__attribute__((noinline)) int rt_use(int a, int b, int c, int d)
{
    return a + b * 3 + c * 5 + d * 7;
}

int main(void)
{
    printf("%d %d %d %d\n", rt_known(1), rt_declared(1), rt_known(-40), rt_declared(-40));
    return 0;
}
