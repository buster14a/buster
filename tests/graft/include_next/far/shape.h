// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Reached only by #include_next: the engine keeps no reusable copy of this file, and graft once did not know it was
// an input at all, so an edit here left every object stale (buster#4991).
#ifndef GRAFT_FAR_SHAPE_H
#define GRAFT_FAR_SHAPE_H
#define SHAPE_SCALE 5
#define SHAPE_BIAS(x) ((x) + 12)
static inline int shape_round(int v)
{
    int r = v + 3;
    r -= r % 4;
    return r;
}
#endif
