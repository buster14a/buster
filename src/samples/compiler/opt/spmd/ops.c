// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Masking, quotient corrections, scatter and descending iteration (#6126).
#include <stdint.h>

#ifdef BUSTER_ORACLE
#define _Foreach for
#define _Gang(...)
#define _Strict
#define divide serial_divide
#define indexed serial_indexed
#define descend serial_descend
#define div32 serial_div32
#define shared serial_shared
#define extended serial_extended
#define clamp_update serial_clamp_update
#define repeat serial_repeat
#define repacked serial_repacked
#endif

// The outer call can become a backedge with a phi for every parameter.
// The inner loop must still find its own index, reduction and last value.
unsigned repeat(const int* values, unsigned n, unsigned rounds, unsigned seed)
{
    unsigned sum = seed;
    unsigned last = seed ^ 7u;
    unsigned i;
    _Foreach (i = 0; i < n; ++i) _Gang(16)
    {
        sum += (unsigned)values[i];
        if (values[i] > 0)
        {
            last = i;
        }
    }
    const unsigned next = sum ^ last ^ i;
    if (rounds != 0u)
    {
        return repeat(values, n, rounds - 1u, next);
    }
    return next;
}

// With #6525 promotion appends a fourth home before the tail call
// becomes a loop. The original three must keep their numbers.
unsigned repacked(const int* values, unsigned n, unsigned seed, unsigned rounds)
{
    union Word { unsigned bits; float real; };
    union Word word;
    word.bits = seed;
    if (n > 12u)
    {
        word.bits = seed + 1u;
    }
    unsigned sum = word.bits;
    unsigned last = seed;
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(16)
    {
        sum += (unsigned)values[i];
        if (values[i] < 0)
        {
            last = i;
        }
    }
    const unsigned next = (sum + last) * word.bits;
    if (rounds != 0u)
    {
        return repacked(values, n, next, rounds - 1u);
    }
    return next;
}

// Each lane writes its own element. A load in the arm must see the
// new value even though the comparison sees the old one.
void clamp_update(int* out, int* a, int limit, int n)
{
    _Foreach (int i = 0; i < n; ++i) _Gang(32)
    {
        const int before = a[i];
        a[i] = before + 50;
        out[i] = before < limit ? a[i] : limit;
    }
}

void extended(uint64_t* out, unsigned n)
{
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(32)
    {
        out[i] = (uint64_t)(i + 0xfffffffeu);
    }
}

void shared(int* out, const int* in, const int* value, unsigned n, int enabled)
{
    int x = 1;
    _Foreach (short i = 0; i < (int)n; ++i) _Strict
    {
        const int x = in[i];
        if (enabled && x > 0)
        {
            out[i] = x ^ value[0];
        }
    }
    out[n] = x;
}

void divide(uint64_t* q, int64_t* r, const uint64_t* x, const uint64_t* y, unsigned n)
{
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(32)
    {
        if (y[i] != 0)
        {
            q[i] = x[i] / y[i];
            r[i] = (int64_t)x[i] % (int64_t)y[i];
        }
    }
}

void div32(int* q, unsigned* r, const int* x, const int* y, unsigned n)
{
    _Foreach (unsigned i = 0; i < n; ++i) _Strict
    {
        if (y[i] != 0)
        {
            q[i] = x[i] / y[i];
            r[i] = (unsigned)x[i] % (unsigned)y[i];
        }
    }
}

void indexed(int* out, const int* in, const int* index, unsigned n)
{
    _Foreach (unsigned i = 0; i < n; ++i) _Gang(16)
    {
        const int j = index[i];
        if (j >= 0)
        {
            out[j] = in[j] + 1;
        }
    }
}

int descend(int* out, const int* in, int n)
{
    int i;
    _Foreach (i = n - 1; i >= 0; i -= 2) _Gang(8)
    {
        out[i] = in[i] + i;
    }
    return i;
}

#ifndef BUSTER_ORACLE
#pragma STDC FENV_ACCESS ON
void environment(int* out, const int* a, const int* b, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
    {
        out[i] = a[i] / b[i];
    }
}
#pragma STDC FENV_ACCESS OFF

// ON in one block covers the whole function. The division is in the
// source and must still raise FE_DIVBYZERO for its last lane.
typedef float Float8 __attribute__((vector_size(32)));
void explicit_vectors(Float8* out, const Float8* a, const Float8* b)
{
    {
#pragma STDC FENV_ACCESS ON
        out[1] = a[1] + b[1];
    }
    out[0] = a[0] / b[0];
}
#endif
