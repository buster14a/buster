// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Block-scope declarations and bodies beside #4710 and #4713's that clang takes quietly and the tape path keeps.
struct S { int a; };
typedef int T;
int g;
int h(int);
int f(int p)
{
    int r = 0;
    int g = p;
    typedef int U;
    typedef int U;
    typedef int A[3];
    typedef int A[3];
    extern int e;
    extern int e;
    struct S;
    struct S { int b; } t = { 2 };
    if (p)
    {
        T x = 1;
        r = x;
    }
    else if (p > 1)
        r = 2;
    {
        typedef long U;
        int p = 1;
        enum { E = 3 };
        {
            int E = 4;
            g += E + (int)sizeof(U) + p;
        }
    }
    switch (p)
    {
        case 1:
            r += 1;
            __attribute__((fallthrough));
        default:
            r += h(p);
    }
T:
    return r + g + t.b + ({ int y = 1; y; });
}
