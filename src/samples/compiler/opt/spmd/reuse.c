// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A gather uses the base and index directly. A contraction can consume a
// product directly. Both original values still escape through other uses.
#ifdef BUSTER_ORACLE
#define _Foreach for
#define _Gang(...)
#define points points_ref
#define product product_ref
#endif
#ifndef BUSTER_WIDTH
#define BUSTER_WIDTH 16
#endif

const int* points(int* out, const int** saved, const int* x, const int* index, unsigned n)
{
    const int* last = x;
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(BUSTER_WIDTH)
    {
        const int* p = &x[index[i]];
        out[i] = *p + 3;
        saved[i] = p;
        last = p;
    }
    return last;
}

float product(float* out, const float* x, const float* y, unsigned n)
{
    float last = -3.0f;
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(BUSTER_WIDTH)
    {
        const float t = x[i] * y[i];
        last = t;
        out[i] = t + x[i];
    }
    return last;
}

#ifdef BUSTER_ORACLE
#undef points
#undef product
#include <string.h>

const int* points(int*, const int**, const int*, const int*, unsigned);
float product(float*, const float*, const float*, unsigned);

int main(void)
{
    enum { count = 131 };
    int data[count], index[count];
    float x[count], y[count];
    for (unsigned i = 0; i < count; ++i)
    {
        data[i] = (int)i + 2;
        index[i] = (int)((71u * i + 4u) % count);
        // Both the product and sum are exact with or without fusion.
        x[i] = (float)i + 1.25f;
        y[i] = (float)i - 1.25f;
    }
    int failures = 0;
    for (unsigned n = 0; n <= count; ++n)
    {
        int out[count] = { 0 }, ref[count] = { 0 };
        const int* saved[count] = { 0 };
        const int* want[count] = { 0 };
        float a[count] = { 0 }, b[count] = { 0 };
        const int* p = points_ref(ref, want, data, index, n);
        const float f = product_ref(b, x, y, n);
        if (points(out, saved, data, index, n) != p || memcmp(out, ref, sizeof(out)) || memcmp(saved, want, sizeof(saved)))
        {
            failures |= 1;
        }
        const float g = product(a, x, y, n);
        if (memcmp(&f, &g, sizeof(f)) || memcmp(a, b, sizeof(a)))
        {
            failures |= 2;
        }
    }
    return failures;
}
#endif
