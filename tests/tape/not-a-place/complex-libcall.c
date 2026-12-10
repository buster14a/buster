// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A signed long or int read through a register, converted to a complex's floating type after a complex product or
// quotient on the right, whose library call (__muldc3, __divsc3) spills it (#4676). The tape path crashed on it;
// the differential compiles it, and main prints clang 23.1's 11 at -O0 and -O2.
int printf(const char*, ...);

static double _Complex complex_product(long* p, double _Complex z)
{
    return *p + z * z;
}

static float _Complex complex_quotient(int* p, float _Complex z)
{
    return *p - (z / z);
}

int main(void)
{
    long l = 5;
    int n = 3;
    double _Complex z = complex_product(&l, 2.0);
    float _Complex w = complex_quotient(&n, 4.0f);
    printf("%d\n", (int)((double)z + (double)w));
    return 0;
}
