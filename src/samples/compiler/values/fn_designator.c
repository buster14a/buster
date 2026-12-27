// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Plain and lazy function designators keep their declared parameter lists (#5586/#5659): _Generic matches their
// function pointer types, and pointer assignment and calls keep the declared parameters, including a ten-parameter
// plain function.
#include <stddef.h>

typedef int (*FdFn)(int, char*);
typedef int (*FdMany)(int, int, int, int, int, int, int, int, int, int);

int fd_lazy(int x, char* s);

static int fd_plain(int x, char* s)
{
    return x + (s != NULL);
}

static int fd_many(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9)
{
    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9;
}

int fd_designator_checks(long* out)
{
    int n = 0;
    const FdFn plain = fd_plain;
    const FdFn lazy = fd_lazy;
    const FdMany many = fd_many;
    out[n++] = _Generic(fd_plain, FdFn: 11, default: 99);
    out[n++] = _Generic(&fd_plain, int (*)(int, char*): 12, default: 99);
    out[n++] = _Generic(fd_lazy, FdFn: 13, default: 99);
    out[n++] = _Generic(&fd_lazy, int (*)(int, char*): 14, default: 99);
    out[n++] = _Generic(fd_many, FdMany: 15, default: 99);
    out[n++] = plain(40, NULL);
    out[n++] = lazy(50, (char*)1);
    out[n++] = many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    return n;
}

int fd_lazy(int x, char* s)
{
    return x + (s != NULL) * 2;
}
