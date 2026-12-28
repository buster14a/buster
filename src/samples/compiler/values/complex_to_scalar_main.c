// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what complex_to_scalar.c converts (#5573); the values suite builds this with clang.

#include <stdio.h>

struct CsHolder
{
    int k;
    double _Complex z;
};

#define CS_TYPES(X) X(char) X(uchar) X(short) X(ushort) X(int) X(uint) X(long) X(ulong) X(bool) X(float) X(double) X(ldouble) X(int128) X(enum)
#define CS_DECLARE(NAME) double* cs_type_##NAME(double* out, double _Complex d, float _Complex f, long double _Complex l, struct CsHolder* h);
#define CS_PRINT(NAME) cs_print(#NAME, out, cs_type_##NAME(out, r + 2.0i, (float)r + 1.0fi, r + 3.0Li, &holder));

CS_TYPES(CS_DECLARE)
double* cs_bits(double* out, double _Complex d);

static void cs_print(const char* name, const double* from, const double* to)
{
    printf("%s:", name);
    for (const double* p = from; p < to; p += 1)
    {
        printf(" %g", *p);
    }
    printf("\n");
}

int main(int argc, char** argv)
{
    (void)argv;
    double out[256];
    const double values[3] = { argc + 41.0, argc + 2.75, 0.0 * argc };
    for (int i = 0; i < 3; i += 1)
    {
        const double r = values[i];
        struct CsHolder holder = { 1, r + 2.0i };
        CS_TYPES(CS_PRINT)
        cs_print("bits", out, cs_bits(out, r + 2.0i));
    }
    return 0;
}
