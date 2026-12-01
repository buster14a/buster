// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define WIDE __attribute__((target("avx512f,avx512bw,avx512vl")))

static unsigned baseline_sum(const unsigned* p, unsigned long n);
static WIDE unsigned wide_sum(const unsigned* p, unsigned long n);

WIDE unsigned wide_caller(const unsigned* p, unsigned long n)
{
    return baseline_sum(p, n);
}

unsigned baseline_caller(const unsigned* p, unsigned long n)
{
    return wide_sum(p, n);
}

// Keep both bodies in the object even if the calls are inlined.
unsigned (*keep_baseline)(const unsigned*, unsigned long) = baseline_sum;
unsigned (*keep_wide)(const unsigned*, unsigned long) = wide_sum;

static unsigned baseline_sum(const unsigned* p, unsigned long n)
{
    unsigned sum = 0;
    for (unsigned long i = 0; i < n; i += 1)
    {
        sum += p[i];
    }
    return sum;
}

static WIDE unsigned wide_sum(const unsigned* p, unsigned long n)
{
    unsigned sum = 0;
    for (unsigned long i = 0; i < n; i += 1)
    {
        sum += p[i];
    }
    return sum;
}
