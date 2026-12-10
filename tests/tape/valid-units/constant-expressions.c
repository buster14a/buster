// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Beside the refusals of #4714 under tests/tape/invalid-units/: address constants and null pointers in static
// initializers, sizeof of a pointer cast in an array's size, integer casts in enumerators, a case's value, a static
// assertion, and assignments in a function's own expressions.
int y;
int* p = &y;
int* q = (int*)0;
int a[sizeof((char*)0)];
enum E
{
    A = sizeof(char*),
    B = (int)2L,
};
_Static_assert(sizeof(int[3]) == 12, "x");
long run(long x)
{
    static int s = 4;
    int r = (y = (int)x) + s;
    switch (x)
    {
        case (int)sizeof(int*):
            r += 100;
            break;
        default:
            r += A + B + (int)sizeof(a) + (p == &y) + (q == 0);
            break;
    }
    return r;
}
