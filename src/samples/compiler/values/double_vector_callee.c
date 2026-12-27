// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Callee side of the fixture for vectors of one double (#6048): in memory as an argument, unlike the other vectors of 8
// bytes, and so is an aggregate with one, also as a return value. double_vector_caller.c calls these; the values suite
// links every pairing of both files' builds. With DV_BARE_RETURN one function returns the vector itself: clang and
// wavefront do so in xmm0 and gcc in memory, so gcc is not paired then.

#include <stdarg.h>
#include "double_vector.h"

double dv_args(DvVec a, double b, DvVec c, long d, DvFloats e, DvLong f)
{
    return a[0] + 10 * b + 100 * c[0] + 1000 * d + 10000 * e[0] + 100000 * e[1] + 1000000 * f[0];
}

double dv_after_registers(long a, long b, long c, long d, long e, long f, long g, DvVec v, long h)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 100 * v[0] + 1000 * h;
}

// The typedef's alignment doesn't move the argument.
double dv_aligned(long a, long b, long c, long d, long e, long f, long g, DvAligned v, long h)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 100 * v[0] + 1000 * h;
}

double dv_aligned_variadic(int n, ...)
{
    va_list ap;
    double sum = n;
    va_start(ap, n);
    DvVec first = va_arg(ap, DvVec);
    DvAligned second = va_arg(ap, DvAligned);
    DvAligned third = va_arg(ap, DvAligned);
    sum += 10 * first[0] + 100 * second[0] + 1000 * third[0] + 10000 * va_arg(ap, long);
    va_end(ap);
    return sum;
}

double dv_members(DvOne a, DvThenLong b, DvAfterDouble c, DvArray d, DvNested e, DvUnion f, DvNone g, DvOthers h, double i, long j)
{
    double first = a.v[0] + 2 * b.v[0] + 3 * b.k + 4 * c.d + 5 * c.v[0] + 6 * d.v[0][0] + 7 * d.v[1][0];
    double second = 8 * e.s.v[0] + 9 * e.k + 10 * f.v[0] + 11 * g.k + 12 * h.f[0] + 13 * h.f[1] + 14 * h.l[0];
    return first + 100 * second + 10000 * i + 100000 * j;
}

double dv_variadic(int n, ...)
{
    va_list ap;
    double sum = 0;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1)
    {
        DvVec v = va_arg(ap, DvVec);
        double d = va_arg(ap, double);
        DvOne s = va_arg(ap, DvOne);
        long k = va_arg(ap, long);
        DvThenLong t = va_arg(ap, DvThenLong);
        sum = 3 * sum + v[0] + 2 * d + 3 * s.v[0] + 5 * k + 7 * t.v[0] + 11 * t.k;
    }
    va_end(ap);
    return sum;
}

DvOne dv_one(DvVec v, double d)
{
    DvOne r = { v };
    r.v[0] += d;
    return r;
}

DvThenLong dv_then_long(DvVec v, long k)
{
    DvThenLong r = { v, k };
    return r;
}

DvAfterDouble dv_after_double(double d, DvVec v)
{
    DvAfterDouble r = { d, v };
    return r;
}

DvArray dv_array(DvVec a, DvVec b)
{
    DvArray r = { { b, a } };
    return r;
}

DvNested dv_nested(DvOne s, int k)
{
    DvNested r = { s, k };
    return r;
}

DvUnion dv_union(DvVec v)
{
    DvUnion r = { v };
    return r;
}

DvNone dv_none(long k, DvVec v)
{
    DvNone r;
    r.k = k + (long)v[0];
    return r;
}

DvOthers dv_others(DvFloats f, DvLong l, DvVec v)
{
    DvOthers r = { f, l };
    r.l[0] += (long)v[0];
    return r;
}

#ifdef DV_BARE_RETURN
DvVec dv_add(DvVec a, DvVec b, long k)
{
    DvVec r = { a[0] + 2 * b[0] + 4 * k };
    return r;
}
#endif
