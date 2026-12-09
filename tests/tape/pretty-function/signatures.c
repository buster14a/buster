// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __PRETTY_FUNCTION__ on the tape path (#4345): a -c of this unit is the path's object, and each function prints its
// signature as clang spells it (typedef names kept, parameters adjusted, glibc's va_list a pointer to its tag, and
// clang's `()` for a definition's empty list after a prototype, #4601).
// tools/ci/correctness.tests requires the path to take the unit, runs its object and clang's, and compares the output.
#include <stdarg.h>
#include <stdio.h>

typedef int I;

struct S
{
    int x;
};

const char* pointer_return(void)
{
    puts(__PRETTY_FUNCTION__);
    return 0;
}

void takes_list(va_list list)
{
    puts(__PRETTY_FUNCTION__);
    (void)list;
}

int variadic(I n, ...)
{
    va_list list;
    va_start(list, n);
    takes_list(list);
    va_end(list);
    puts(__PRETTY_FUNCTION__);
    return n;
}

int array_parameters(int a[4], const int* const b, int c[2])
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

static long declared_first(void);
static long declared_first()
{
    puts(__PRETTY_FUNCTION__);
    return (long)sizeof __PRETTY_FUNCTION__;
}

int external_declared(void);
int external_declared()
{
    puts(__PRETTY_FUNCTION__);
    return 0;
}

int main(void)
{
    int values[4] = { 1, 2, 3, 4 };
    const int* const pointer = values;
    int first[2] = { 5, 6 };
    pointer_return();
    variadic(1, 2);
    array_parameters(values, pointer, first);
    takes_callback(0);
    returns_callback(3);
    qualified(4, (struct S){ 5 });
    printf("%ld\n", declared_first());
    external_declared();
    return 0;
}
