// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: __auto_type's restrict of a value that is no pointer, which clang deduces as that type
// restrict-qualified without a word (`restrict int`), through declarators, in comma groups and at file scope; and the
// declarations that name such a type with no placeholder, through typeof and a typedef, with a vector's, a mode's and
// cleanup's attributes. The warnings name the deduced types.
struct S
{
    int a;
    long b;
};
int x;
int *ip;
int arr[3];
void release(int *p);
__auto_type restrict file_value = 1;
static __auto_type restrict file_static = 2u;
extern __typeof__(file_value) file_value;

int deduced(int n)
{
    __auto_type restrict c = n;
    const __auto_type restrict cc = 2;
    volatile restrict __auto_type vc = 3L;
    __auto_type restrict a = 1, b = 2;
    __auto_type restrict *p = &x;
    __auto_type restrict *pp = &ip;
    __auto_type restrict (*pa)[3] = &arr;
    __auto_type restrict s = (struct S){ 1, 2 };
    __auto_type restrict at = (_Atomic int)1;
    __auto_type restrict q = arr;
    int *pc = &c;
    const int *pcc = &cc;
    long *pvc = &vc;
    int **ppp = pp;
    int (*ppa)[3] = pa;
    struct S *ps = &s;
    typedef __typeof__(c) T;
    T __attribute__((vector_size(16))) v = { 1, 2, 3, 4 };
    T w __attribute__((mode(DI))) = 5;
    T y __attribute__((vector_size(16))) = { 5, 6, 7, 8 };
    T e __attribute__((cleanup(release))) = 2;
    T t1 = 1, t2 = 2;
    T *pt = &t1;
    int *pi = pt;
    __typeof__(file_value) *pf = &file_value;
    _Static_assert(__builtin_types_compatible_p(__typeof__(c), int), "deduced int");
    _Static_assert(__builtin_types_compatible_p(__typeof__(vc), long), "deduced long");
    _Static_assert(__builtin_types_compatible_p(__typeof__(file_static), unsigned int), "deduced unsigned int");
    _Static_assert(sizeof(v) == 16 && sizeof(w) == 8 && sizeof(y) == 16, "attributes of a restrict int");
    return c + cc + (int)vc + a + b + *p + **pp + (*pa)[1] + s.a + at + q[0] + *pc + *pcc + (int)*pvc + **ppp + (*ppa)[0] + ps->a + v[0] +
           (int)w + y[1] + e + t2 + *pi + *pf + (int)file_static;
}
