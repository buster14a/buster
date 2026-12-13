// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A unit of the #include_next batch for wf_graft_gates --batch-inputs (docs/commands/graft.md).
#include <shape.h>

int shape_area(int w, int h)
{
    int a = w * h * SHAPE_SCALE;
    a = SHAPE_BIAS(a);
    return shape_round(a);
}
