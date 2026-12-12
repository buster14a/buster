// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Left products whose first operand is computed and that the sum's other operand's code followed (#4252:
// tier1_pipeline_benchmark.c's `(double)time.tv_sec * 1e9 + (double)time.tv_nsec`): unmade where they are, a nop of
// their length (a static factor's relocation in its displacement), and fused, as clang's are, where the target has
// FMA. Each sum differs fused and unfused for run(5).
struct ts
{
    long tv_sec;
    long tv_nsec;
};

static double scale = 1.0 + 0x1p-30;
static float fscale = 1.0f + 0x1p-12f;

long run(long x)
{
    struct ts time = { x + 0x40000001, -0x40000000 };
    struct ts small = { x + 0x801, -0x800 };
    const double k = 1.0 + 0x1p-30;
    union { double d; long l; } u[6] = {
        { (double)time.tv_sec * (1.0 + 0x1p-30) + (double)time.tv_nsec },
        { (double)time.tv_sec * scale + (double)time.tv_nsec },
        { ((double)time.tv_sec + 0.0) * k - (double)-time.tv_nsec },
        { (double)((float)small.tv_sec * fscale + (float)small.tv_nsec) },
        { (double)time.tv_sec * 1e9 + (double)time.tv_nsec },
        { (double)time.tv_sec * (1.0 + 0x1p-30) + -(double)time.tv_nsec },
    };
    long h = 0;
    for (int i = 0; i < 6; i += 1)
    {
        h = h * 31 + u[i].l;
    }
    return h;
}
