// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A unit of the #include_next batch for wf_graft_gates --batch-inputs (docs/commands/graft.md).
#include <shape.h>

int shape_edge(int w, int h)
{
    int e = 2 * (w + h) * SHAPE_SCALE;
    e = SHAPE_BIAS(e) + 7;
    return shape_round(e);
}
