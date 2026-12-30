// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Parameters that are pointers to pointers to functions and to arrays. An `int` that goes to one without a cast keeps its sign, whatever the
// function returns, also behind arguments that wait in the frame.

#include "pointer_params.h"

#pragma GCC diagnostic ignored "-Wint-conversion"

long pointer_params(int which, int n, const int* p)
{
    long result = 0;
    switch (which)
    {
        case 0: result = pp_one(n); break;
        case 1: result = pp_sum(1, n, n, n, n, n); break;
        case 2: result = pp_sum(2.5f, (void*)0, n, (void*)0, *p, 0); break;
        case 3: result = pp_sum(n, p[1], n - 1, -n, n * 2, n > 0 ? 0 : n); break;
        case 4: result = pp_mixed(n, n, *p, n, n, p[1], n); break;
        case 5: result = pp_mixed(n, pp_one(n), *p, n, 1, n, p[1]); break;
        default: break;
    }
    return result;
}
