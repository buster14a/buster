// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of stmt_expr_value.c and holds the functions it calls; the values suite builds this with clang.
#include <stdio.h>

typedef struct
{
    short h[7];
    double d;
} S;
typedef struct
{
    int a;
    int b;
} P;
typedef struct
{
    long a[5];
    long z;
} B;

void sv_run(void);

void sv_report(const char* text, double alone, double after_call, double beside)
{
    printf("%s = %.10g %.10g %.10g\n", text, alone, after_call, beside);
    fflush(stdout);
}

int id(int x)
{
    return x;
}

int id2(int x, int y)
{
    return x * 10 + y;
}

S fs(S s)
{
    s.d += 1;
    return s;
}

double gs(S s)
{
    return s.d + s.h[0];
}

long gb(B b)
{
    return b.a[1] * 10 + b.z;
}

long gp(P p, int z)
{
    return p.a * 100 + p.b * 10 + z;
}

double pair(double x, double y)
{
    return x * 1000 + y;
}

int main(void)
{
    sv_run();
    return 0;
}
