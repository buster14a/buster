// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
enum { A = 2 };
typedef int T;
typedef int T;
int v;
int v;
extern int v;
int f(void);
int f(void);
long run(long x)
{
    int A = 3;
    T T = 4;
    return x + A + T + v + __builtin_expect(x, 1);
}
