// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: ext_vector_type vectors (ir_simd_model_test.c's, in main_unit_backend.c): brace-initialized, written by
// subscript and combined by the integer operators, as vector_size's of as many bytes; a float one's product. run's
// value is clang -O0's.

typedef unsigned V __attribute__((ext_vector_type(16)));
typedef float F __attribute__((ext_vector_type(8)));
long run(long x)
{
    long h = x;
    for (unsigned width = 0; width < 3; width += 1)
    {
        const unsigned lanes = 4u << width;
        V a = { 0 };
        V b = { 0 };
        for (unsigned lane = 0; lane < lanes; lane += 1)
        {
            a[lane] = (unsigned)(x + lane * 17) * 0xfedcba97u;
            b[lane] = (unsigned)(x * 7 + lane + 1) * 0x81234567u;
        }
        V e[6] = { a + b, a - b, a * b, a & b, a | b, a ^ b };
        for (int k = 0; k < 6; k += 1)
        {
            for (unsigned lane = 0; lane < 16; lane += 1)
            {
                h = h * 31 + e[k][lane];
            }
        }
    }
    F f = { 1.5f, 2.5f, (float)x };
    F g = f * f;
    h = h * 31 + (long)(g[2] * 4) + (long)sizeof(V) + (long)_Alignof(F);
    return h;
}
