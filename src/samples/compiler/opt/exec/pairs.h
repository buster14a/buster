// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// For samples whose functions are there twice: buster-opt compiles the file, and clang with -DCALLER does too, with other names and a main that calls both of
// each pair on the same numbers and compares what they return and what they leave in memory. All have one type. A line `// CODE name what<=n ...`
// says what buster-opt's function may have in its code (wf_opt_code in src/tests/compiler/gates_opt.c).
#pragma once

#ifdef CALLER
#define F(name) clang_##name
#define EACH(name) long name(int* p, int* q, long n, long k);
#else
#define F(name) name
#define EACH(name)
#endif

// What a compiler can't look into.
#ifdef CALLER
long outside_calls;
long outside(long x)
{
    outside_calls += 1;
    return x * 3 - outside_calls;
}
#else
long outside(long x);
#endif

#ifdef CALLER
#include <stdio.h>
#include <string.h>

typedef struct Pair Pair;
struct Pair
{
    const char* name;
    long (*ours)(int* p, int* q, long n, long k);
    long (*theirs)(int* p, int* q, long n, long k);
    int null; // whether Q may be null if there is no turn, and for 2 always
};

static unsigned long pairs_random = 1;

static long pairs_next(void)
{
    pairs_random = pairs_random * 6364136223846793005ul + 1442695040888963407ul;
    return (long)(pairs_random >> 33);
}

// Runs both of PAIR on copies of the same 64 numbers. Q is AT behind P, or null.
static int pairs_differ(const Pair* pair, const int* start, long at, int null, long n, long k)
{
    int a[64];
    int b[64];
    memcpy(a, start, sizeof(a));
    memcpy(b, start, sizeof(b));
    const long calls = outside_calls;
    const long x = pair->ours(a + 8, null ? 0 : a + 8 + at, n, k);
    const long ours = outside_calls - calls;
    outside_calls = calls;
    const long y = pair->theirs(b + 8, null ? 0 : b + 8 + at, n, k);
    const int wrong = x != y || ours != outside_calls - calls || memcmp(a, b, sizeof(a)) != 0;
    if (wrong)
    {
        printf("%s(at %ld%s, n %ld, k %ld) is %ld for %ld, or leaves other numbers\n", pair->name, at, null ? ", null" : "", n, k, x, y);
    }
    return wrong;
}

static int pairs_run(const Pair* pairs, int count)
{
    static const long apart[] = { 0, 1, 2, 3, 20, -4 };
    static const long steps[] = { 0, 1, 2, 3, 7, 16, 17 };
    static const long keys[] = { 0, 1, 2, 3, 5, -1, -7, 9, 1000, 65537, 2147483647, -2147483647 - 1 };
    int wrong = 0;
    for (int i = 0; i < count; i += 1)
    {
        for (int round = 0; round < 40 && wrong < 20; round += 1)
        {
            int start[64];
            for (int j = 0; j < 64; j += 1)
            {
                // Small numbers, which are equal often, and large ones, of which two can be added.
                const long r = pairs_next();
                start[j] = round % 4 == 0 ? (int)r >> 2 : (int)(r % 7) - 2;
            }
            for (int j = 0; j < 7 * 12; j += 1)
            {
                wrong += pairs_differ(&pairs[i], start, apart[(round + j) % 6], 0, steps[j % 7], keys[j / 7]);
            }
            for (int j = 0; j < 12 && pairs[i].null != 0; j += 1)
            {
                wrong += pairs_differ(&pairs[i], start, 0, 1, pairs[i].null == 2 ? steps[j % 7] : 0, pairs[i].null == 2 ? 0 : keys[j]);
            }
        }
    }
    printf("%d pairs, %d differences\n", count, wrong);
    return wrong != 0;
}
#endif
