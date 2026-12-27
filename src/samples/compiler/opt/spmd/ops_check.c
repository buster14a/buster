// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// clang's serial oracle runs first with UBSan. Every negative index and every
// division by zero here must be inactive, including in the last partial group.
#include <fenv.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BUSTER_DECL(prefix) \
    unsigned prefix##repeat(const int*, unsigned, unsigned, unsigned); \
    unsigned prefix##repacked(const int*, unsigned, unsigned, unsigned); \
    void prefix##clamp_update(int*, int*, int, int); \
    void prefix##divide(uint64_t*, int64_t*, const uint64_t*, const uint64_t*, unsigned); \
    void prefix##div32(int*, unsigned*, const int*, const int*, unsigned); \
    void prefix##indexed(int*, const int*, const int*, unsigned); \
    void prefix##shared(int*, const int*, const int*, unsigned, int); \
    void prefix##extended(uint64_t*, unsigned); \
    int prefix##descend(int*, const int*, int)
BUSTER_DECL(serial_);
BUSTER_DECL();
void environment(int*, const int*, const int*, unsigned);
typedef float Float8 __attribute__((vector_size(32)));
void explicit_vectors(Float8*, const Float8*, const Float8*);

#define BUSTER_N 131
typedef struct Answers Answers;
struct Answers
{
    uint64_t q[BUSTER_N];
    uint64_t wide[BUSTER_N];
    int64_t r[BUSTER_N];
    int q32[BUSTER_N];
    unsigned r32[BUSTER_N];
    int scatter[BUSTER_N];
    int down[BUSTER_N];
    int input[BUSTER_N];
    int clamp[BUSTER_N];
    unsigned folded;
    unsigned promoted;
    int broadcast[BUSTER_N + 1];
    int index;
};

#pragma STDC FENV_ACCESS ON
int main(void)
{
    uint64_t x[BUSTER_N], y[BUSTER_N];
    int a[BUSTER_N], b[BUSTER_N], indices[BUSTER_N], got[BUSTER_N];
    int bad = 0;
    for (unsigned i = 0; i < BUSTER_N; ++i)
    {
        x[i] = UINT64_MAX - i * UINT64_C(0xb24b7a3168b81);
        y[i] = i % 7 == 0 ? 0 : i % 3 == 0 ? UINT64_MAX - i : i * 19u;
        a[i] = (int)(x[i] >> 33) - 100;
        b[i] = i % 5 == 0 ? 0 : 1 - 2 * (int)i;
        indices[i] = i % 4 == 0 ? INT32_MIN : (int)(i * 11 % BUSTER_N);
    }
    for (unsigned n = 0; n <= BUSTER_N && !bad; ++n)
    {
        Answers ref, actual;
        memset(&ref, 0x5a, sizeof(ref));
        memset(&actual, 0x5a, sizeof(actual));
        for (unsigned i = 0; i < BUSTER_N; ++i)
        {
            ref.input[i] = actual.input[i] = (int)(i % 47u) - 16;
        }
        serial_clamp_update(ref.clamp, ref.input, 7, (int)n);
        ref.folded = serial_repeat(a, n, n % 5, 23);
        ref.promoted = serial_repacked(a, n, 53u, n % 6u);
        serial_divide(ref.q, ref.r, x, y, n);
        serial_extended(ref.wide, n);
        serial_div32(ref.q32, ref.r32, a, b, n);
        serial_indexed(ref.scatter, a, indices, n);
        ref.index = serial_descend(ref.down, a, (int)n);
        serial_shared(ref.broadcast, a, n & 1 ? b : NULL, n, n & 1);
        clamp_update(actual.clamp, actual.input, 7, (int)n);
        actual.folded = repeat(a, n, n % 5, 23);
        actual.promoted = repacked(a, n, 53u, n % 6u);
        divide(actual.q, actual.r, x, y, n);
        extended(actual.wide, n);
        div32(actual.q32, actual.r32, a, b, n);
        indexed(actual.scatter, a, indices, n);
        actual.index = descend(actual.down, a, (int)n);
        shared(actual.broadcast, a, n & 1 ? b : NULL, n, n & 1);
        bad = memcmp(&ref, &actual, sizeof(ref)) != 0;
        if (bad)
        {
            fprintf(stderr, "SPMD arithmetic or memory mismatch at n=%u\n", n);
        }
    }
    for (unsigned i = 0; i < BUSTER_N; ++i)
    {
        b[i] = (int)i + 3;
    }
    // Only the two ordinary FENV_ACCESS functions run outside the default mode.
    // The integer loop must preserve both clear and already raised flags.
    const int modes[] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    fenv_t saved;
    if (fegetenv(&saved) != 0)
    {
        bad = 1;
    }
    else
    {
        for (unsigned j = 0; j < sizeof(modes) / sizeof(modes[0]) && !bad; ++j)
        {
            bad |= fesetround(modes[j]) != 0 || fegetround() != modes[j];
            for (unsigned n = 0; n <= BUSTER_N; ++n)
            {
                bad |= feclearexcept(FE_ALL_EXCEPT) != 0;
                if ((n & 1u) != 0u)
                {
                    bad |= feraiseexcept(FE_UNDERFLOW | FE_INVALID) != 0;
                }
                const int flags = fetestexcept(FE_ALL_EXCEPT);
                environment(got, a, b, n);
                bad |= fetestexcept(FE_ALL_EXCEPT) != flags || fegetround() != modes[j];
                for (unsigned i = 0; i < n; ++i)
                {
                    bad |= got[i] != a[i] / b[i];
                }
            }
            Float8 left[2], right[2], result[2];
            for (unsigned i = 0; i < 8; ++i)
            {
                left[0][i] = (i & 1u) != 0u ? -1.0f : 1.0f;
                right[0][i] = i == 7 ? 0.0f : 3.0f;
                left[1][i] = left[0][i];
                right[1][i] = left[0][i] * 0x1.8p-24f;
            }
            bad |= feclearexcept(FE_ALL_EXCEPT) != 0;
            explicit_vectors(result, left, right);
            bad |= fetestexcept(FE_ALL_EXCEPT) != (FE_DIVBYZERO | FE_INEXACT) || fegetround() != modes[j];
            bad |= !isinf(result[0][7]) || !signbit(result[0][7]);
            for (unsigned i = 0; i < 8; ++i)
            {
                const int away = modes[j] == FE_TONEAREST || modes[j] == ((i & 1u) != 0u ? FE_DOWNWARD : FE_UPWARD);
                const float exact = away ? 0x1.000002p0f : 1.0f;
                bad |= result[1][i] != ((i & 1u) != 0u ? -exact : exact);
                bad |= i != 7 && result[0][i] != left[0][i] / right[0][i];
            }
            if (bad)
            {
                fprintf(stderr, "SPMD environment mismatch in mode %d\n", modes[j]);
            }
        }
        bad |= fesetenv(&saved) != 0;
    }
    return bad;
}
