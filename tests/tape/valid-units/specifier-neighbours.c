// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shapes beside #4706 and #4711's that clang takes quietly and the tape path keeps.
struct __attribute__((aligned(8))) A { int a; };
_Alignas(8) struct B { int b; } b;
struct A a;
_Complex _Float16 *h;
int *const volatile p = 0;
int *restrict const q;
int f(int v[const volatile 3]);
typedef struct C { int c; } C;
C c;
int g(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    int v = __builtin_va_arg(ap, int);
    __builtin_va_end(ap);
    return v + _Generic(n, int: 1, default: 2) + (int)__builtin_offsetof(struct A, a);
}
