// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A product whose left operand's type is a qualified one or a typedef's (#4252): const and volatile locals, a typedef's.
// Each fuses with its difference where the target has FMA, as clang's does; the path once wrote them unfused without
// leaving. a * b - 1 differs fused and unfused for run(5).
typedef double real;

long run(long x)
{
    const double a = 1.0 + 0x1p-30 * (double)x;
    volatile double v = a;
    real r = a;
    const double b = 1.0 - 0x1p-30;
    union { double d; long l; } u[4] = { { a * b - 1.0 }, { 1.0 - b * a }, { v * b - 1.0 }, { r * b - 1.0 } };
    long h = 0;
    for (int i = 0; i < 4; i += 1)
    {
        h = h * 31 + u[i].l;
    }
    return h;
}
