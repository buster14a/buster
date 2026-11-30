// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: __auto_type's restrict of values that are no pointers (clang's `restrict int`, `restrict
// unsigned int`, `restrict long`, a restrict structure and a restrict atomic), at file scope, static and in a block,
// through a pointer declarator and an array's decay, and typeof and a typedef of such a type with a vector's attribute:
// their values, their stores and their updates.
struct S
{
    int a;
    long b;
};
int arr[3] = { 1, 2, 3 };
__auto_type restrict file_value = 40;
static __auto_type restrict file_static = 2u;

static int sum(const int* p, int n)
{
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i];
    }
    return s;
}

int tested(int n)
{
    __auto_type restrict c = n;
    const __auto_type restrict cc = 2;
    volatile restrict __auto_type vc = 3L;
    __auto_type restrict a = n + 1, b = n * 2;
    __auto_type restrict *p = &arr[1];
    __auto_type restrict s = (struct S){ n, 4 };
    __auto_type restrict at = (_Atomic int)n;
    __auto_type restrict q = arr;
    static __auto_type restrict counter = 7L;
    typedef __typeof__(c) T;
    T d = c * 3;
    T __attribute__((vector_size(16))) v = { n, 1, 2, 3 };
    __typeof__(vc) e = vc + 1;
    c += 5;
    vc += c;
    at += 2;
    s.b += n;
    *p += 1;
    counter += n;
    file_value += n;
    return c + cc + (int)vc + a + b + *p + s.a + (int)s.b + at + sum(q, 3) + d + v[0] + v[3] + (int)e + (int)counter + file_value +
           (int)file_static;
}
