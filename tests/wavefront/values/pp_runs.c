// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #5717. The function adds 100, the macro adds 1. Only a '(' that is the next preprocessing token
// invokes the macro, even when the name comes out of a rescan.
static int run_fn(int x)
{
    return x + 100;
}

#define run_fn(x) ((x) + 1)
#define ALIAS run_fn
#define CAT(a, b) a##b
#define ID(x) x
#define LPAREN (

int pp_runs(int* out)
{
    int n = 0;
    out[n++] = run_fn
#if 1
        (41);
#endif
    out[n++] = ALIAS
#if 0
        (0);
#else
        (42);
#endif
    out[n++] = CAT(run_, fn)
%:if 1
        /* still separate */ (43);
%:endif
    out[n++] = ID(run_fn)
#define MARK 44
        (MARK);
    out[n++] =
#include "pp_runs.h"
        (45);
    out[n++] = ALIAS
        /* ordinary whitespace */ (46);
    out[n++] = CAT(run_, fn)
        (47);
    out[n++] = run_fn LPAREN 48);
    // In a batch the second include replays the outer header around its child's trailing name.
#include "pp_runs_replay.h"
#include "pp_runs_replay.h"

    // The lookup inside A changes twice without any change to A.
    enum { B = 17 };
#define A B
    out[n++] = A;
#define B 18
    out[n++] = A;
#pragma push_macro("B")
#undef B
    out[n++] = A;
#pragma pop_macro("B")
    out[n++] = A;

    // A counter made by paste, then a counter whose value decides how many more to take.
#define PICK(n) CAT(V, n)
#define V0 __COUNTER__
#define V2 41
    out[n++] = PICK(CAT(__COUN, TER__));
    out[n++] = PICK(__COUNTER__);
#if CAT(__COUN, TER__) == 3
    out[n++] = __COUNTER__;
#else
    out[n++] = -1;
#endif
    return n;
}
