// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Caller side of the fixture for vectors of one double (#6048); see double_vector_callee.c.

#include <stdio.h>
#include "double_vector.h"

void dv_report(void)
{
    DvVec v = { 1.5 };
    DvVec w = { 2.25 };
    DvFloats f = { 3, 4 };
    DvLong l = { 5 };
    printf("args %.17g\n", dv_args(v, 7, w, 8, f, l));
    double (*volatile indirect)(DvVec, double, DvVec, long, DvFloats, DvLong) = dv_args;
    printf("indirect %.17g\n", indirect(w, 6, v, 9, f, l));
    printf("after registers %.17g\n", dv_after_registers(1, 2, 3, 4, 5, 6, 7, w, 8));
    DvAligned x = { 3.75 };
    printf("aligned %.17g\n", dv_aligned(1, 2, 3, 4, 5, 6, 7, x, 8));
    printf("aligned variadic %.17g\n", dv_aligned_variadic(1, v, x, x, 9l));

    DvOne one = dv_one(v, 10);
    DvThenLong then_long = dv_then_long(w, 11);
    DvAfterDouble after_double = dv_after_double(12, v);
    DvArray array = dv_array(v, w);
    DvNested nested = dv_nested(one, 13);
    DvUnion both = dv_union(w);
    DvNone none = dv_none(14, w);
    DvOthers others = dv_others(f, l, w);
    printf("one %g\n", one.v[0]);
    printf("then long %g %ld\n", then_long.v[0], then_long.k);
    printf("after double %g %g\n", after_double.d, after_double.v[0]);
    printf("array %g %g\n", array.v[0][0], array.v[1][0]);
    printf("nested %g %d\n", nested.s.v[0], nested.k);
    printf("union %g\n", both.v[0]);
    printf("none %ld\n", none.k);
    printf("others %g %g %ld\n", (double)others.f[0], (double)others.f[1], (long)others.l[0]);
    printf("members %.17g\n", dv_members(one, then_long, after_double, array, nested, both, none, others, 15, 16));
    printf("variadic %.17g\n", dv_variadic(3, v, 1.0, one, 2l, then_long, w, 3.0, one, 4l, then_long, v, 5.0, one, 6l, then_long));
#ifdef DV_BARE_RETURN
    DvVec sum = dv_add(v, dv_add(w, v, 1), 2);
    printf("bare return %g\n", sum[0]);
#endif
}
