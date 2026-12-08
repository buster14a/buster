// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __PRETTY_FUNCTION__ leaves the tape path (#4345), so a -c of this unit is the full pipeline's object. Each function
// prints its signature as clang spells it, and tools/ci/correctness.tests runs the two objects and compares the output.
#include <stdarg.h>
#include <stdio.h>

typedef int I;
typedef int A[4];

struct S
{
    int x;
};

const char* pointer_return(void)
{
    puts(__PRETTY_FUNCTION__);
    return 0;
}

int variadic(I n, ...)
{
    va_list list;
    va_start(list, n);
    va_end(list);
    puts(__PRETTY_FUNCTION__);
    return n;
}

int array_parameters(A a, const int* const b, int c[2])
{
    puts(__PRETTY_FUNCTION__);
    return a[0] + b[0] + c[0];
}

void takes_callback(int (*callback)(const I))
{
    puts(__PRETTY_FUNCTION__);
    (void)callback;
}

int (*returns_callback(I x))(const I)
{
    puts(__PRETTY_FUNCTION__);
    (void)x;
    return 0;
}

static inline unsigned long long qualified(const volatile I x, struct S s)
{
    puts(__PRETTY_FUNCTION__);
    return (unsigned long long)(x + s.x);
}

int main(void)
{
    A values = { 1, 2, 3, 4 };
    const int* const pointer = values;
    int first[2] = { 5, 6 };
    pointer_return();
    variadic(1, 2);
    array_parameters(values, pointer, first);
    takes_callback(0);
    returns_callback(3);
    qualified(4, (struct S){ 5 });
    return 0;
}
