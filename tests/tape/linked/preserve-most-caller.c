// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: values live across each preserve_most call, more than System V's callee-saved registers hold, so that clang's
// optimized code keeps some in the registers the convention keeps; and the unwinder's walk from the callee's frames.

#include "preserve-most.h"

struct _Unwind_Context;
typedef int (*PreserveStep)(struct _Unwind_Context* context, void* data);
int _Unwind_Backtrace(PreserveStep step, void* data);

static int preserve_step(struct _Unwind_Context* context, void* data)
{
    long* const frames = (long*)data;
    (void)context;
    *frames += 1;
    return 0;
}

long preserve_walk(long seed)
{
    long frames = seed & 0;
    const int reason = _Unwind_Backtrace(preserve_step, &frames);
    return frames >= 3 ? reason : -2;
}

static long churn(long a, long b, long c)
{
    long t = a * 31 + b;
    for (long i = 0; i < (c & 7); i += 1)
    {
        t = t * 7 + i;
    }
    return t;
}

int main(int argc, char** argv)
{
    (void)argv;
    const long a = argc * 3;
    long v0 = a + 1, v1 = a * 5, v2 = a ^ 9, v3 = a - 4, v4 = a * a, v5 = a + 77, v6 = a * 13, v7 = a - 99;
    long v8 = a * 7 + 1, v9 = a ^ 1234, v10 = a + 4321, v11 = a * 3 - 7;
    long out = a;
    preserve_void(&out);
    const long first = v0 + v1 * 2 + v2 * 3 + v3 * 4 + v4 * 5 + v5 * 6 + v6 * 7 + v7 * 8 + v8 * 9 + v9 * 10 + v10 * 11 + v11 * 12;
    v0 += 3; v1 ^= 5; v2 -= 7; v3 += v0; v4 ^= v1; v5 += v2; v6 -= v3; v7 += v4; v8 ^= v5; v9 += v6; v10 -= v7; v11 += v8;
    const long got = preserve_long(a + 10, a);
    const long second = v0 + v1 * 2 + v2 * 3 + v3 * 4 + v4 * 5 + v5 * 6 + v6 * 7 + v7 * 8 + v8 * 9 + v9 * 10 + v10 * 11 + v11 * 12;
    const double d = preserve_double(0.5, a);
    const PreservePair one = { 1, 2 };
    const PreservePair p = preserve_pair(one, a);
    const char* const text = "abcdefgh";
    const char* const at = preserve_pointer(text, 3u);
    const long third = v0 * 3 + v5 * 5 + v11 * 7;
    long expected_out = churn(a, 3, 5) + 5;
    const long expected_first = (a + 1) + (a * 5) * 2 + (a ^ 9) * 3 + (a - 4) * 4 + (a * a) * 5 + (a + 77) * 6 + (a * 13) * 7 + (a - 99) * 8 + (a * 7 + 1) * 9 +
                                (a ^ 1234) * 10 + (a + 4321) * 11 + (a * 3 - 7) * 12;
    long w0 = a + 1 + 3, w1 = (a * 5) ^ 5, w2 = (a ^ 9) - 7, w3 = (a - 4) + w0, w4 = (a * a) ^ w1, w5 = (a + 77) + w2, w6 = (a * 13) - w3, w7 = (a - 99) + w4;
    long w8 = (a * 7 + 1) ^ w5, w9 = (a ^ 1234) + w6, w10 = (a + 4321) - w7, w11 = (a * 3 - 7) + w8;
    const long expected_second = w0 + w1 * 2 + w2 * 3 + w3 * 4 + w4 * 5 + w5 * 6 + w6 * 7 + w7 * 8 + w8 * 9 + w9 * 10 + w10 * 11 + w11 * 12;
    const long expected_got = 10 * 3 + churn(a + 10, a, a + 10 + a);
    const long t = churn(a, 1, 2);
    const int ok = out == expected_out && first == expected_first && second == expected_second && got == expected_got &&
                   d == 0.5 * (double)churn(a, a, a) && p[0] == 1 + t && p[1] == 2 - t && at == text + 3 && third == w0 * 3 + w5 * 5 + w11 * 7;
    return ok ? 0 : 1;
}
